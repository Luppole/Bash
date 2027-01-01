#include "parser.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "alias.h"
#include "util.h"

#define MAX_DEPTH 200

typedef struct {
    char *text;
    size_t position;
    size_t alias_end; /* text before this came from an alias */
    int depth;
    ParseResult result;
    char *message;
    size_t message_size;
} Parser;

/* ---------- nodes ---------- */

static Node *new_node(NodeType type) {
    Node *node = check_memory(calloc(1, sizeof(*node)));
    node->type = type;
    node->users = 1;
    return node;
}

/* New nodes join the tree at once, so an error only has to free the root. */
static Node *add_part(Node *parent, NodeType type) {
    Node *node = new_node(type);
    parent->parts = check_memory(
        realloc(parent->parts, (size_t)(parent->part_count + 1) * sizeof(*parent->parts)));
    parent->parts[parent->part_count++] = node;
    return node;
}

static void add_word(Node *node, const char *start, size_t length) {
    node->words =
        check_memory(realloc(node->words, (size_t)(node->word_count + 1) * sizeof(*node->words)));
    node->words[node->word_count++] = copy_range(start, length);
}

void free_node(Node *node) {
    if (node == NULL || --node->users > 0) {
        return;
    }
    for (int i = 0; i < node->part_count; i++) {
        free_node(node->parts[i]);
    }
    for (int i = 0; i < node->word_count; i++) {
        free(node->words[i]);
    }
    for (int i = 0; i < node->redirect_count; i++) {
        free(node->redirects[i].path);
    }
    free(node->parts);
    free(node->words);
    free(node->redirects);
    free(node->name);
    free(node->text);
    free(node);
}

/* ---------- quotes ---------- */

const char *skip_single_quotes(const char *text) {
    const char *end = strchr(text + 1, '\'');
    return end != NULL ? end + 1 : NULL;
}

const char *skip_double_quotes(const char *text) {
    text++;
    while (text != NULL && *text != '\0') {
        if (*text == '"') {
            return text + 1;
        }
        if (*text == '\\' && text[1] != '\0') {
            text += 2;
        } else if (*text == '$') {
            text = skip_dollar(text);
        } else {
            text++;
        }
    }
    return NULL;
}

const char *skip_dollar(const char *text) {
    text++;
    if (*text != '{' && *text != '(') {
        return text;
    }
    char open = *text;
    char close = open == '{' ? '}' : ')';
    int depth = 0;
    while (text != NULL && *text != '\0') {
        if (*text == '\'') {
            text = skip_single_quotes(text);
        } else if (*text == '"') {
            text = skip_double_quotes(text);
        } else if (*text == '\\' && text[1] != '\0') {
            text += 2;
        } else {
            if (*text == open) {
                depth++;
            } else if (*text == close && --depth == 0) {
                return text + 1;
            }
            text++;
        }
    }
    return NULL;
}

/* ---------- errors ---------- */

static int stop(Parser *parser, ParseResult result, const char *message) {
    parser->result = result;
    snprintf(parser->message, parser->message_size, "syntax error: %s", message);
    return -1;
}

static const char *here(const Parser *parser) { return parser->text + parser->position; }

static int is_separator(char c) { return c == '\0' || strchr(" \t\n|&;<>()", c) != NULL; }

/* Report the operator or word at the cursor. */
static int unexpected(Parser *parser) {
    const char *text = here(parser);
    size_t length = 0;
    if (*text == '\n') {
        return stop(parser, INVALID, "the line ends too early");
    }
    while (!is_separator(text[length]) && length < 30) {
        length++;
    }
    if (length == 0) {
        length = text[0] == text[1] && *text != ';' ? 2 : 1;
    }
    parser->result = INVALID;
    snprintf(parser->message, parser->message_size, "syntax error near '%.*s'", (int)length, text);
    return -1;
}

/* ---------- words ---------- */

static void skip_space(Parser *parser) {
    for (;;) {
        const char *text = here(parser);
        if (*text == ' ' || *text == '\t') {
            parser->position++;
        } else if (*text == '\\' && text[1] == '\n' && text[2] != '\0') {
            parser->position += 2;
        } else if (*text == '#') {
            parser->position += strcspn(text, "\n");
        } else {
            return;
        }
    }
}

static void skip_lines(Parser *parser) {
    skip_space(parser);
    while (*here(parser) == '\n') {
        parser->position++;
        skip_space(parser);
    }
}

static int at_word(const Parser *parser, const char *word) {
    size_t length = strlen(word);
    return strncmp(here(parser), word, length) == 0 && is_separator(here(parser)[length]);
}

/* Words that end a list of commands. */
static int at_closing_word(const Parser *parser) {
    static const char *const words[] = {"then", "elif", "else", "fi", "do", "done", "}"};
    for (size_t i = 0; i < sizeof(words) / sizeof(*words); i++) {
        if (at_word(parser, words[i])) {
            return 1;
        }
    }
    return 0;
}

/* Move past one word, including any quotes and $(...) in it. */
static int skip_word(Parser *parser) {
    const char *text = here(parser);
    while (!is_separator(*text)) {
        const char *next = text + 1;
        const char *missing = NULL;
        if (*text == '\\') {
            if (text[1] == '\n' && text[2] == '\0') {
                return stop(parser, INCOMPLETE, "nothing after '\\'");
            }
            next = text + (text[1] != '\0' ? 2 : 1);
        } else if (*text == '\'') {
            next = skip_single_quotes(text);
            missing = "missing closing '";
        } else if (*text == '"') {
            next = skip_double_quotes(text);
            missing = "missing closing \"";
        } else if (*text == '$') {
            next = skip_dollar(text);
            missing = text[1] == '{' ? "missing closing }" : "missing closing )";
        }
        if (next == NULL) {
            return stop(parser, INCOMPLETE, missing);
        }
        text = next;
    }
    parser->position = (size_t)(text - parser->text);
    return 0;
}

/* Replace an alias at the cursor with its text, following aliases of aliases. */
static void replace_alias(Parser *parser) {
    List used = {0};
    while (parser->position >= parser->alias_end || used.count > 0) {
        size_t length = 0;
        while (!is_separator(here(parser)[length])) {
            length++;
        }
        char *name = copy_range(here(parser), length);
        const char *value = get_alias(name);
        for (int i = 0; i < used.count && value != NULL; i++) {
            if (strcmp(used.items[i], name) == 0) {
                value = NULL;
            }
        }
        if (value == NULL) {
            free(name);
            break;
        }
        list_add(&used, name);
        free(name);

        Buffer text = {0};
        char *before = copy_range(parser->text, parser->position);
        append_text(&text, before);
        append_text(&text, value);
        size_t end = text.length;
        append_text(&text, here(parser) + length);
        size_t old_end = parser->position + length;
        parser->alias_end = parser->alias_end > old_end ? parser->alias_end - old_end + end : end;
        free(before);
        free(parser->text);
        parser->text = take_text(&text);
        skip_space(parser);
    }
    list_free(&used);
}

/* ---------- commands ---------- */

static int parse_command(Parser *parser, Node *node);
static int parse_list(Parser *parser, Node *list);

static int at_redirect(const Parser *parser) {
    const char *text = here(parser);
    if (*text >= '0' && *text <= '2') {
        text++;
    }
    return *text == '<' || *text == '>';
}

/* Read <, >, >>, 2>, 2>> or a copy such as 2>&1, and the file that follows. */
static int parse_redirect(Parser *parser, Node *node) {
    node->redirects = check_memory(
        realloc(node->redirects, (size_t)(node->redirect_count + 1) * sizeof(*node->redirects)));
    Redirect *redirect = &node->redirects[node->redirect_count++];
    *redirect = (Redirect){.fd = -1, .source = -1};

    const char *text = here(parser);
    if (isdigit((unsigned char)*text)) {
        redirect->fd = *text++ - '0';
    }
    if (*text == '<') {
        text++;
        redirect->flags = O_RDONLY;
        if (redirect->fd == -1) {
            redirect->fd = STDIN_FILENO;
        }
    } else {
        int is_append = text[1] == '>';
        text += is_append ? 2 : 1;
        redirect->flags = O_WRONLY | O_CREAT | (is_append ? O_APPEND : O_TRUNC);
        if (redirect->fd == -1) {
            redirect->fd = STDOUT_FILENO;
        }
        if (*text == '&' && (text[1] == '1' || text[1] == '2') && is_separator(text[2])) {
            redirect->source = text[1] - '0';
            text += 2;
        }
    }
    parser->position = (size_t)(text - parser->text);
    if (redirect->source != -1) {
        return 0;
    }

    skip_space(parser);
    size_t start = parser->position;
    if (skip_word(parser) != 0) {
        return -1;
    }
    if (parser->position == start) {
        return stop(parser, INVALID, "expected a file name after a redirection");
    }
    redirect->path = copy_range(parser->text + start, parser->position - start);
    return 0;
}

/* Read the body of name() after its name has been read as a word. */
static int parse_function(Parser *parser, Node *node) {
    node->type = NODE_FUNCTION;
    node->name = copy_text(node->words[0]);
    if (name_length(node->name) != strlen(node->name)) {
        return stop(parser, INVALID, "not a valid function name");
    }
    parser->position++;
    skip_space(parser);
    if (*here(parser) != ')') {
        return unexpected(parser);
    }
    parser->position++;
    skip_lines(parser);
    if (*here(parser) == '\0') {
        return stop(parser, INCOMPLETE, "a function needs a body");
    }
    Node *body = add_part(node, NODE_SIMPLE);
    if (parse_command(parser, body) != 0) {
        return -1;
    }
    return body->type == NODE_SIMPLE || body->type == NODE_FUNCTION
               ? stop(parser, INVALID, "a function's body needs { }")
               : 0;
}

static int parse_simple(Parser *parser, Node *node) {
    int has_command = 0; /* past any NAME=value at the start */
    for (;;) {
        skip_space(parser);
        if (at_redirect(parser)) {
            if (parse_redirect(parser, node) != 0) {
                return -1;
            }
            continue;
        }
        if (!has_command) {
            replace_alias(parser);
        }
        size_t start = parser->position;
        if (skip_word(parser) != 0) {
            return -1;
        }
        if (parser->position == start) {
            break;
        }
        add_word(node, parser->text + start, parser->position - start);
        has_command = has_command || !is_assignment(node->words[node->word_count - 1]);
        if (node->word_count == 1 && *here(parser) == '(') {
            return parse_function(parser, node);
        }
    }
    return node->word_count == 0 && node->redirect_count == 0 ? unexpected(parser) : 0;
}

/* Read a list that ends with a word such as 'then', and the word itself. */
static int parse_body(Parser *parser, Node *node, const char *end) {
    Node *list = add_part(node, NODE_LIST);
    if (parse_list(parser, list) != 0) {
        return -1;
    }
    if (*here(parser) == '\0') {
        char message[40];
        snprintf(message, sizeof(message), "missing '%s'", end);
        return stop(parser, INCOMPLETE, message);
    }
    if (list->part_count == 0 || strncmp(here(parser), end, strlen(end)) != 0) {
        return unexpected(parser);
    }
    parser->position += strlen(end);
    return 0;
}

static int parse_if(Parser *parser, Node *node) {
    node->type = NODE_IF;
    for (;;) {
        parser->position += 2; /* the "if" of if, or what's left of elif */
        if (parse_body(parser, node, "then") != 0) {
            return -1;
        }
        Node *list = add_part(node, NODE_LIST);
        if (parse_list(parser, list) != 0) {
            return -1;
        }
        if (*here(parser) == '\0') {
            return stop(parser, INCOMPLETE, "missing 'fi'");
        }
        if (list->part_count == 0) {
            return unexpected(parser);
        }
        if (at_word(parser, "elif")) {
            parser->position += 2;
            continue;
        }
        if (at_word(parser, "else")) {
            parser->position += 4;
            return parse_body(parser, node, "fi");
        }
        if (at_word(parser, "fi")) {
            parser->position += 2;
            return 0;
        }
        return unexpected(parser);
    }
}

static int parse_loop(Parser *parser, Node *node, NodeType type) {
    node->type = type;
    parser->position += 5; /* while, until */
    if (parse_body(parser, node, "do") != 0) {
        return -1;
    }
    return parse_body(parser, node, "done");
}

static int parse_for(Parser *parser, Node *node) {
    node->type = NODE_FOR;
    parser->position += 3;
    skip_space(parser);
    size_t length = name_length(here(parser));
    if (length == 0 || !is_separator(here(parser)[length])) {
        return stop(parser, INVALID, "expected a name after 'for'");
    }
    node->name = copy_range(here(parser), length);
    parser->position += length;
    skip_lines(parser);

    if (at_word(parser, "in")) {
        parser->position += 2;
        for (;;) {
            skip_space(parser);
            size_t start = parser->position;
            if (skip_word(parser) != 0) {
                return -1;
            }
            if (parser->position == start) {
                break;
            }
            add_word(node, parser->text + start, parser->position - start);
        }
        if (*here(parser) != ';' && *here(parser) != '\n') {
            return unexpected(parser);
        }
    } else {
        add_word(node, "\"$@\"", 4); /* without a list, go over the arguments */
    }
    if (*here(parser) == ';') {
        parser->position++;
    }
    skip_lines(parser);
    if (*here(parser) == '\0') {
        return stop(parser, INCOMPLETE, "missing 'do'");
    }
    if (!at_word(parser, "do")) {
        return unexpected(parser);
    }
    parser->position += 2;
    return parse_body(parser, node, "done");
}

static int parse_command_type(Parser *parser, Node *node) {
    if (*here(parser) == '(') {
        node->type = NODE_SUBSHELL;
        parser->position++;
        return parse_body(parser, node, ")");
    }
    if (at_word(parser, "{")) {
        node->type = NODE_GROUP;
        parser->position++;
        return parse_body(parser, node, "}");
    }
    if (at_word(parser, "if")) {
        return parse_if(parser, node);
    }
    if (at_word(parser, "while")) {
        return parse_loop(parser, node, NODE_WHILE);
    }
    if (at_word(parser, "until")) {
        return parse_loop(parser, node, NODE_UNTIL);
    }
    if (at_word(parser, "for")) {
        return parse_for(parser, node);
    }
    if (at_closing_word(parser)) {
        return unexpected(parser);
    }
    return parse_simple(parser, node);
}

static int parse_command(Parser *parser, Node *node) {
    if (++parser->depth > MAX_DEPTH) {
        return stop(parser, INVALID, "commands are nested too deeply");
    }
    if (parse_command_type(parser, node) != 0) {
        return -1;
    }
    parser->depth--;
    if (node->type != NODE_SIMPLE) {
        for (skip_space(parser); at_redirect(parser); skip_space(parser)) {
            if (parse_redirect(parser, node) != 0) {
                return -1;
            }
        }
    }
    return 0;
}

/* Keep the source of a node, without the space after it. */
static void save_text(const Parser *parser, Node *node, size_t start) {
    size_t end = parser->position;
    while (end > start && isspace((unsigned char)parser->text[end - 1])) {
        end--;
    }
    node->text = copy_range(parser->text + start, end - start);
}

static int parse_pipeline(Parser *parser, Node *pipeline) {
    size_t start = parser->position;
    while (at_word(parser, "!")) {
        pipeline->negated = !pipeline->negated;
        parser->position++;
        skip_space(parser);
    }
    for (;;) {
        if (parse_command(parser, add_part(pipeline, NODE_SIMPLE)) != 0) {
            return -1;
        }
        skip_space(parser);
        if (*here(parser) != '|' || here(parser)[1] == '|') {
            save_text(parser, pipeline, start);
            return 0;
        }
        parser->position++;
        skip_lines(parser);
        if (*here(parser) == '\0') {
            return stop(parser, INCOMPLETE, "nothing after '|'");
        }
    }
}

static int parse_chain(Parser *parser, Node *chain) {
    size_t start = parser->position;
    Condition condition = ALWAYS;
    for (;;) {
        Node *pipeline = add_part(chain, NODE_PIPELINE);
        pipeline->condition = condition;
        if (parse_pipeline(parser, pipeline) != 0) {
            return -1;
        }
        const char *text = here(parser);
        if (strncmp(text, "&&", 2) == 0) {
            condition = IF_OK;
        } else if (strncmp(text, "||", 2) == 0) {
            condition = IF_FAILED;
        } else {
            save_text(parser, chain, start);
            return 0;
        }
        parser->position += 2;
        skip_lines(parser);
        if (*here(parser) == '\0') {
            return stop(parser, INCOMPLETE,
                        condition == IF_OK ? "nothing after '&&'" : "nothing after '||'");
        }
    }
}

static int parse_list(Parser *parser, Node *list) {
    for (;;) {
        skip_lines(parser);
        if (*here(parser) == '\0' || *here(parser) == ')' || at_closing_word(parser)) {
            return 0;
        }
        Node *chain = add_part(list, NODE_CHAIN);
        if (parse_chain(parser, chain) != 0) {
            return -1;
        }
        switch (*here(parser)) {
        case '&':
            chain->background = 1;
            parser->position++;
            break;
        case ';':
        case '\n': parser->position++; break;
        case '\0':
        case ')': break;
        default: return unexpected(parser);
        }
    }
}

ParseResult parse(const char *text, Node **tree, char *message, size_t message_size) {
    Parser parser = {.message = message, .message_size = message_size};
    parser.text = copy_text(text);
    *tree = new_node(NODE_LIST);
    if (parse_list(&parser, *tree) == 0 && *here(&parser) != '\0') {
        unexpected(&parser);
    }
    if (parser.result != PARSED) {
        free_node(*tree);
        *tree = NULL;
    }
    free(parser.text);
    return parser.result;
}
