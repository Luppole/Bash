#include "complete.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "alias.h"
#include "builtins.h"
#include "execute.h"
#include "variables.h"

static const char separators[] = " \t|&;<>()";

static int is_escaped(const char *line, size_t position) {
    size_t slashes = 0;
    while (slashes < position && line[position - slashes - 1] == '\\') {
        slashes++;
    }
    return slashes % 2 == 1;
}

/* Whether a command's name goes here, rather than one of its arguments. */
static int is_command_position(const char *line, size_t start) {
    while (start > 0 && strchr(" \t", line[start - 1]) != NULL) {
        start--;
    }
    return start == 0 || strchr("|&;(", line[start - 1]) != NULL;
}

static void add_match(List *matches, const char *directory, const char *name, int is_directory) {
    Buffer text = {0};
    append_text(&text, directory);
    for (; *name != '\0'; name++) {
        if (strchr(" \t|&;<>()'\"\\$*?[]#~!`", *name) != NULL) {
            append(&text, '\\');
        }
        append(&text, *name);
    }
    if (is_directory) {
        append(&text, '/');
    }
    list_add(matches, text.data);
    free(text.data);
}

static int starts_with(const char *text, const char *prefix) {
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

/* Add the entries of a directory. typed is how the line names it, such as "~/". */
static void add_files(List *matches, const char *path, const char *typed, const char *prefix,
                      int programs_only) {
    DIR *directory = opendir(path);
    if (directory == NULL) {
        return;
    }
    const struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        const char *name = entry->d_name;
        if (!starts_with(name, prefix) || (*name == '.' && *prefix != '.') ||
            strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            continue;
        }
        struct stat info;
        int is_directory = fstatat(dirfd(directory), name, &info, 0) == 0 && S_ISDIR(info.st_mode);
        if (programs_only && (is_directory || faccessat(dirfd(directory), name, X_OK, 0) != 0)) {
            continue;
        }
        add_match(matches, typed, name, is_directory);
    }
    closedir(directory);
}

static void add_commands(List *matches, const char *prefix) {
    List names = {0};
    list_builtins(&names);
    list_functions(&names);
    list_aliases(&names);
    for (int i = 0; i < names.count; i++) {
        if (starts_with(names.items[i], prefix)) {
            list_add(matches, names.items[i]);
        }
    }
    list_free(&names);

    const char *path = get_variable("PATH");
    while (path != NULL && *path != '\0') {
        size_t length = strcspn(path, ":");
        char *directory = copy_range(path, length);
        add_files(matches, directory, "", prefix, 1);
        free(directory);
        path += length + (path[length] == ':');
    }
}

void find_completions(const char *line, size_t cursor, size_t *start, List *matches) {
    *start = cursor;
    while (*start > 0 &&
           (strchr(separators, line[*start - 1]) == NULL || is_escaped(line, *start - 1))) {
        (*start)--;
    }

    /* The word without its backslashes, and where its last '/' is in the line. */
    Buffer word = {0};
    size_t name_start = 0;
    size_t typed_length = 0;
    for (size_t i = *start; i < cursor; i++) {
        if (line[i] == '\\' && i + 1 < cursor) {
            i++;
        }
        append(&word, line[i]);
        if (line[i] == '/') {
            name_start = word.length;
            typed_length = i + 1 - *start;
        }
    }
    char *text = take_text(&word);

    if (is_command_position(line, *start) && name_start == 0) {
        if (*text != '\0') {
            add_commands(matches, text);
        }
    } else {
        Buffer path = {0};
        const char *home = get_variable("HOME");
        char *directory = copy_range(text, name_start);
        int in_home = starts_with(directory, "~/") && home != NULL;
        append_text(&path, in_home ? home : "");
        append_text(&path, directory + in_home);
        char *typed = copy_range(line + *start, typed_length);
        add_files(matches, path.length > 0 ? path.data : ".", typed, text + name_start, 0);
        free(typed);
        free(directory);
        free(path.data);
    }
    free(text);
    list_sort(matches);
}
