#include "editor.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>

#include "complete.h"
#include "history.h"
#include "util.h"

#define CONTROL(key) ((key) & 0x1f)

/* Keys that the terminal sends as several bytes. */
enum {
    KEY_UP = 1000,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_DELETE,
    KEY_WORD_LEFT,
    KEY_WORD_RIGHT,
    KEY_UNKNOWN,
};

typedef struct {
    const char *prompt;
    Buffer line;
    size_t cursor;     /* a byte offset, always at the start of a character */
    int history_index; /* the count of lines means the new one */
    char *draft;       /* the new line, while looking at older ones */
} Editor;

/* ---------- terminal ---------- */

int can_edit(void) {
    const char *name = getenv("TERM");
    return isatty(STDIN_FILENO) && isatty(STDOUT_FILENO) && name != NULL &&
           strcmp(name, "dumb") != 0;
}

/* Read one byte. Returns -1 at the end of the input. */
static int read_byte(void) {
    unsigned char c;
    ssize_t size;
    while ((size = read(STDIN_FILENO, &c, 1)) < 0 && errno == EINTR) {
    }
    return size == 1 ? c : -1;
}

/* Read the rest of a key that started with an escape. */
static int read_escape(void) {
    int c = read_byte();
    if (c == 'b' || c == 'f') {
        return c == 'b' ? KEY_WORD_LEFT : KEY_WORD_RIGHT;
    }
    if (c != '[' && c != 'O') {
        return KEY_UNKNOWN;
    }
    /* Numbers separated by ';', then the letter that names the key. */
    int first = 0;
    int is_modified = 0; /* Ctrl or Alt is held */
    while ((c = read_byte()) >= 0 && ((c >= '0' && c <= '9') || c == ';')) {
        if (c == ';') {
            is_modified = 1;
        } else if (!is_modified && first < 100) {
            first = first * 10 + (c - '0');
        }
    }
    switch (c) {
    case 'A': return KEY_UP;
    case 'B': return KEY_DOWN;
    case 'C': return is_modified ? KEY_WORD_RIGHT : KEY_RIGHT;
    case 'D': return is_modified ? KEY_WORD_LEFT : KEY_LEFT;
    case 'H': return KEY_HOME;
    case 'F': return KEY_END;
    case '~':
        return first == 1 || first == 7   ? KEY_HOME
               : first == 4 || first == 8 ? KEY_END
               : first == 3               ? KEY_DELETE
                                          : KEY_UNKNOWN;
    default: return KEY_UNKNOWN;
    }
}

static int read_key(void) {
    int c = read_byte();
    return c == '\033' ? read_escape() : c;
}

static void write_text(const char *text, size_t length) {
    while (length > 0) {
        ssize_t size = write(STDOUT_FILENO, text, length);
        if (size < 0 && errno != EINTR) {
            return;
        }
        if (size > 0) {
            text += size;
            length -= (size_t)size;
        }
    }
}

/* ---------- characters ---------- */

/* The size in bytes of the character at the start of the text, and its width on screen. */
static size_t measure(const char *text, size_t length, int *width) {
    mbstate_t state = {0};
    wchar_t character;
    size_t size = mbrtowc(&character, text, length, &state);
    if (size == 0 || size > length) {
        *width = 1; /* not valid text, so go byte by byte */
        return 1;
    }
    *width = wcwidth(character);
    if (*width < 0) {
        *width = 1;
    }
    return size;
}

static size_t next_character(const Editor *editor, size_t position) {
    int width;
    size_t length = editor->line.length;
    if (position >= length) {
        return length;
    }
    position += measure(editor->line.data + position, length - position, &width);
    /* Accents and vowel points belong to the letter before them. */
    while (position < length) {
        size_t size = measure(editor->line.data + position, length - position, &width);
        if (width != 0) {
            break;
        }
        position += size;
    }
    return position;
}

static size_t previous_character(const Editor *editor, size_t position) {
    size_t previous = 0;
    while (next_character(editor, previous) < position) {
        previous = next_character(editor, previous);
    }
    return position > 0 ? previous : 0;
}

static size_t previous_word(const Editor *editor) {
    size_t position = editor->cursor;
    while (position > 0 && editor->line.data[position - 1] == ' ') {
        position--;
    }
    while (position > 0 && editor->line.data[position - 1] != ' ') {
        position--;
    }
    return position;
}

static size_t next_word(const Editor *editor) {
    size_t position = editor->cursor;
    while (position < editor->line.length && editor->line.data[position] == ' ') {
        position++;
    }
    while (position < editor->line.length && editor->line.data[position] != ' ') {
        position++;
    }
    return position;
}

/* The width of some text on screen, without its colour codes. */
static int text_width(const char *text, size_t length) {
    int total = 0;
    for (size_t i = 0; i < length;) {
        if (text[i] == '\033') {
            while (i < length && text[i] != 'm') {
                i++;
            }
            i++;
            continue;
        }
        int width;
        i += measure(text + i, length - i, &width);
        total += width;
    }
    return total;
}

/* ---------- drawing ---------- */

/* Draw the prompt and the line. A line that's too long scrolls sideways. */
static void draw(const Editor *editor) {
    struct winsize size;
    int columns = 80;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0) {
        columns = size.ws_col;
    }
    const char *prompt = editor->prompt;
    int prompt_width = text_width(prompt, strlen(prompt));
    if (prompt_width > columns / 2) {
        prompt = "$ ";
        prompt_width = 2;
    }
    int room = columns - prompt_width - 1;
    if (room < 1) {
        room = 1;
    }

    const char *line = editor->line.data != NULL ? editor->line.data : "";
    size_t start = 0;
    while (text_width(line + start, editor->cursor - start) > room) {
        start = next_character(editor, start);
    }
    size_t end = start;
    while (end < editor->line.length) {
        size_t next = next_character(editor, end);
        if (text_width(line + start, next - start) > room) {
            break;
        }
        end = next;
    }

    Buffer output = {0};
    append_text(&output, "\r");
    append_text(&output, prompt);
    for (size_t i = start; i < end; i++) {
        append(&output, (unsigned char)line[i] < ' ' ? '?' : line[i]);
    }
    append_text(&output, "\033[K\r");
    int column = prompt_width + text_width(line + start, editor->cursor - start);
    if (column > 0) {
        char move[32];
        snprintf(move, sizeof(move), "\033[%dC", column);
        append_text(&output, move);
    }
    write_text(output.data, output.length);
    free(output.data);
}

/* ---------- changing the line ---------- */

static void insert(Editor *editor, const char *text) {
    Buffer line = {0};
    for (size_t i = 0; i < editor->cursor; i++) {
        append(&line, editor->line.data[i]);
    }
    append_text(&line, text);
    size_t cursor = line.length;
    if (editor->line.data != NULL) {
        append_text(&line, editor->line.data + editor->cursor);
    }
    free(editor->line.data);
    editor->line = line;
    editor->cursor = cursor;
}

static void erase(Editor *editor, size_t start, size_t end) {
    if (start < end) {
        memmove(editor->line.data + start, editor->line.data + end, editor->line.length - end + 1);
        editor->line.length -= end - start;
        editor->cursor = start;
    }
}

static void replace_line(Editor *editor, const char *text) {
    free(editor->line.data);
    editor->line = (Buffer){0};
    append_text(&editor->line, text);
    editor->cursor = editor->line.length;
}

static void move_in_history(Editor *editor, int step) {
    int index = editor->history_index + step;
    if (index < 0 || index > history_count()) {
        return;
    }
    if (editor->history_index == history_count()) {
        free(editor->draft);
        editor->draft = copy_text(editor->line.data != NULL ? editor->line.data : "");
    }
    editor->history_index = index;
    replace_line(editor, index == history_count() ? editor->draft : history_line(index));
}

/* ---------- search ---------- */

/* Find the newest history line before index that has the text in it, or -1. */
static int find_in_history(const char *text, int index) {
    for (index--; index >= 0; index--) {
        if (strstr(history_line(index), text) != NULL) {
            return index;
        }
    }
    return -1;
}

/* Ctrl+R: search while typing. Returns the key that ended it, for the editor to handle. */
static int search_history(Editor *editor) {
    Buffer query = {0};
    int found = history_count();
    int key;
    for (;;) {
        Buffer prompt = {0};
        append_text(&prompt, "(search: ");
        append_text(&prompt, query.length > 0 ? query.data : "");
        append_text(&prompt, ") ");
        Editor view = {.prompt = prompt.data};
        if (found >= 0 && found < history_count()) {
            replace_line(&view, history_line(found));
        } else if (query.length > 0) {
            replace_line(&view, "no match");
        }
        draw(&view);
        free(view.line.data);
        free(prompt.data);

        key = read_key();
        if (key == CONTROL('r')) {
            int older = query.length > 0 ? find_in_history(query.data, found) : -1;
            found = older >= 0 ? older : found;
        } else if ((key == 127 || key == CONTROL('h')) && query.length > 0) {
            do { /* a character can be several bytes */
                query.length--;
            } while (query.length > 0 && ((unsigned char)query.data[query.length] & 0xc0) == 0x80);
            query.data[query.length] = '\0';
            found =
                query.length > 0 ? find_in_history(query.data, history_count()) : history_count();
        } else if (key >= ' ' && key < 256 && key != 127) {
            append(&query, (char)key);
            /* The match on screen may still fit. */
            found = find_in_history(query.data, found < 0                 ? 0
                                                : found < history_count() ? found + 1
                                                                          : found);
        } else {
            break;
        }
    }
    free(query.data);
    if (key == CONTROL('g') || key == CONTROL('c')) {
        return KEY_UNKNOWN; /* keep the line as it was */
    }
    if (found >= 0 && found < history_count()) {
        replace_line(editor, history_line(found));
        editor->history_index = found;
    }
    return key;
}

/* ---------- completion ---------- */

static void show_matches(const List *matches) {
    struct winsize size;
    int columns = 80;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0) {
        columns = size.ws_col;
    }
    int widest = 0;
    for (int i = 0; i < matches->count; i++) {
        int width = text_width(matches->items[i], strlen(matches->items[i]));
        widest = width > widest ? width : widest;
    }
    int per_line = columns / (widest + 2) > 0 ? columns / (widest + 2) : 1;
    int shown = matches->count < 100 ? matches->count : 100;

    Buffer output = {0};
    append_text(&output, "\r\n");
    for (int i = 0; i < shown; i++) {
        for (const char *c = matches->items[i]; *c != '\0'; c++) {
            append(&output, (unsigned char)*c < ' ' ? '?' : *c);
        }
        if (i % per_line == per_line - 1 || i == shown - 1) {
            append_text(&output, "\r\n");
        } else {
            int width = text_width(matches->items[i], strlen(matches->items[i]));
            for (int j = width; j < widest + 2; j++) {
                append(&output, ' ');
            }
        }
    }
    if (shown < matches->count) {
        char more[40];
        snprintf(more, sizeof(more), "and %d more\r\n", matches->count - shown);
        append_text(&output, more);
    }
    write_text(output.data, output.length);
    free(output.data);
}

/* Tab: add as much as all matches agree on. If that's nothing, show them. */
static void complete(Editor *editor) {
    if (editor->line.data == NULL) {
        return;
    }
    List matches = {0};
    size_t start;
    find_completions(editor->line.data, editor->cursor, &start, &matches);
    if (matches.count == 0) {
        write_text("\a", 1);
        return;
    }

    const char *first = matches.items[0];
    size_t shared = strlen(first);
    for (int i = 1; i < matches.count; i++) {
        size_t length = 0;
        while (length < shared && matches.items[i][length] == first[length]) {
            length++;
        }
        shared = length;
    }
    while (shared > 0 && ((unsigned char)first[shared] & 0xc0) == 0x80) {
        shared--; /* don't cut a character in half */
    }

    if (matches.count == 1 || shared > editor->cursor - start) {
        Buffer text = {0};
        char *common = copy_range(first, shared);
        append_text(&text, common);
        if (matches.count == 1 && first[shared - 1] != '/') {
            append(&text, ' ');
        }
        erase(editor, start, editor->cursor);
        insert(editor, text.data);
        free(common);
        free(text.data);
    } else {
        show_matches(&matches);
    }
    list_free(&matches);
}

/* ---------- editing ---------- */

static void insert_key(Editor *editor, int key) {
    char text[5] = {(char)key};
    /* The first byte of a character says how many follow. */
    int more = key >= 0xf0 ? 3 : key >= 0xe0 ? 2 : key >= 0xc0 ? 1 : 0;
    for (int i = 1; i <= more; i++) {
        int c = read_byte();
        if (c < 0) {
            break;
        }
        text[i] = (char)c;
    }
    insert(editor, text);
}

/* Handle a key. Returns 0 once the line is finished, with errno set if there's none. */
static int handle_key(Editor *editor, int key, int *has_line) {
    size_t length = editor->line.length;
    *has_line = 0;
    errno = 0;
    switch (key) {
    case '\r':
    case '\n': *has_line = 1; return 0;
    case -1: return 0;
    case CONTROL('c'):
        write_text("^C", 2);
        errno = EINTR;
        return 0;
    case CONTROL('d'):
        if (length == 0) {
            return 0;
        }
        erase(editor, editor->cursor, next_character(editor, editor->cursor));
        break;
    case KEY_DELETE: erase(editor, editor->cursor, next_character(editor, editor->cursor)); break;
    case 127:
    case CONTROL('h'):
        erase(editor, previous_character(editor, editor->cursor), editor->cursor);
        break;
    case CONTROL('w'): erase(editor, previous_word(editor), editor->cursor); break;
    case CONTROL('u'): erase(editor, 0, editor->cursor); break;
    case CONTROL('k'): erase(editor, editor->cursor, length); break;
    case CONTROL('a'):
    case KEY_HOME: editor->cursor = 0; break;
    case CONTROL('e'):
    case KEY_END: editor->cursor = length; break;
    case CONTROL('b'):
    case KEY_LEFT: editor->cursor = previous_character(editor, editor->cursor); break;
    case CONTROL('f'):
    case KEY_RIGHT: editor->cursor = next_character(editor, editor->cursor); break;
    case KEY_WORD_LEFT: editor->cursor = previous_word(editor); break;
    case KEY_WORD_RIGHT: editor->cursor = next_word(editor); break;
    case CONTROL('p'):
    case KEY_UP: move_in_history(editor, -1); break;
    case CONTROL('n'):
    case KEY_DOWN: move_in_history(editor, 1); break;
    case CONTROL('l'): write_text("\033[H\033[2J", 7); break;
    case CONTROL('r'): return handle_key(editor, search_history(editor), has_line);
    case '\t': complete(editor); break;
    default:
        if (key >= ' ' && key < 256) {
            insert_key(editor, key);
        }
    }
    return 1;
}

char *edit_line(const char *prompt) {
    struct termios normal;
    if (tcgetattr(STDIN_FILENO, &normal) != 0) {
        return NULL;
    }
    struct termios raw = normal;
    raw.c_iflag &= ~(tcflag_t)(ICRNL | IXON);
    raw.c_lflag &= ~(tcflag_t)(ECHO | ICANON | ISIG | IEXTEN);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSADRAIN, &raw);

    Editor editor = {.prompt = prompt, .history_index = history_count()};
    int has_line;
    do {
        draw(&editor);
    } while (handle_key(&editor, read_key(), &has_line));
    int reason = errno;

    write_text("\r\n", 2);
    tcsetattr(STDIN_FILENO, TCSADRAIN, &normal);
    free(editor.draft);
    if (!has_line) {
        free(editor.line.data);
        errno = reason;
        return NULL;
    }
    return take_text(&editor.line);
}
