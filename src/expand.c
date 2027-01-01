#include "expand.h"

#include <ctype.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "jobs.h"
#include "parser.h"
#include "shell.h"
#include "variables.h"

/*
 * The argument being built. Wildcards only count outside quotes, so pattern
 * holds the same text with every literal wildcard escaped for glob().
 */
typedef struct {
    Buffer text;
    Buffer pattern;
    int is_quoted; /* an empty argument only counts if it has quotes */
    int has_wildcard;
    List *result; /* NULL to build a single value */
} Expansion;

static void add_literal(Expansion *expansion, char c) {
    append(&expansion->text, c);
    if (strchr("*?[]\\", c) != NULL) {
        append(&expansion->pattern, '\\');
    }
    append(&expansion->pattern, c);
}

/* Add a character from outside quotes, where wildcards are special. */
static void add_unquoted(Expansion *expansion, char c) {
    if (strchr("*?[]", c) == NULL) {
        add_literal(expansion, c);
        return;
    }
    expansion->has_wildcard = 1;
    append(&expansion->text, c);
    append(&expansion->pattern, c);
}

static void clear_expansion(Expansion *expansion) {
    free(expansion->text.data);
    free(expansion->pattern.data);
    *expansion = (Expansion){.result = expansion->result};
}

/* End the argument: the files it matches, or else its own text. */
static void finish_argument(Expansion *expansion) {
    glob_t matches;
    if (expansion->has_wildcard && glob(expansion->pattern.data, 0, NULL, &matches) == 0) {
        for (size_t i = 0; i < matches.gl_pathc; i++) {
            list_add(expansion->result, matches.gl_pathv[i]);
        }
        globfree(&matches);
    } else if (expansion->text.length > 0 || expansion->is_quoted) {
        list_add(expansion->result, expansion->text.length > 0 ? expansion->text.data : "");
    }
    clear_expansion(expansion);
}

static void add_value(Expansion *expansion, const char *value, int in_quotes) {
    for (; value != NULL && *value != '\0'; value++) {
        if (in_quotes || expansion->result == NULL) {
            add_literal(expansion, *value);
        } else if (*value == ' ' || *value == '\t' || *value == '\n') {
            finish_argument(expansion);
        } else {
            add_unquoted(expansion, *value);
        }
    }
}

static void add_number(Expansion *expansion, long long number) {
    char text[32];
    snprintf(text, sizeof(text), "%lld", number);
    add_value(expansion, text, 1);
}

/* "$@" keeps every argument separate. $* and the rest join them with spaces. */
static void add_arguments(Expansion *expansion, int keep_separate, int in_quotes) {
    for (int i = 0; i < arguments.count; i++) {
        if (i > 0 && keep_separate && expansion->result != NULL) {
            finish_argument(expansion);
            expansion->is_quoted = in_quotes;
        } else if (i > 0) {
            add_value(expansion, " ", in_quotes);
        }
        add_value(expansion, arguments.items[i], in_quotes);
    }
}

/* The length of a name such as HOME, 1 or ?, without the '$'. */
static size_t parameter_length(const char *text) {
    if (*text != '\0' && strchr("?$#@*!", *text) != NULL) {
        return 1;
    }
    if (isdigit((unsigned char)*text)) {
        return strspn(text, "0123456789");
    }
    return name_length(text);
}

static void add_parameter(Expansion *expansion, const char *name, int in_quotes) {
    if (strcmp(name, "?") == 0) {
        add_number(expansion, last_status);
    } else if (strcmp(name, "$") == 0) {
        add_number(expansion, shell_pid);
    } else if (strcmp(name, "!") == 0) {
        if (last_background_pid != 0) {
            add_number(expansion, last_background_pid);
        }
    } else if (strcmp(name, "#") == 0) {
        add_number(expansion, arguments.count);
    } else if (strcmp(name, "@") == 0 || strcmp(name, "*") == 0) {
        add_arguments(expansion, *name == '@', in_quotes);
    } else if (strcmp(name, "0") == 0) {
        add_value(expansion, script_name, in_quotes);
    } else if (isdigit((unsigned char)*name)) {
        long index = strtol(name, NULL, 10);
        if (index <= arguments.count) {
            add_value(expansion, arguments.items[index - 1], in_quotes);
        }
    } else {
        add_value(expansion, get_variable(name), in_quotes);
    }
}

/* Expand ${NAME}, ${#NAME} or ${NAME:-default}, given the text in the braces. */
static int expand_braces(Expansion *expansion, const char *text, int in_quotes) {
    int wants_length = *text == '#' && text[1] != '\0';
    text += wants_length;
    size_t length = parameter_length(text);
    const char *rest = text + length;
    if (length == 0 || (*rest != '\0' && (wants_length || strncmp(rest, ":-", 2) != 0))) {
        fprintf(stderr, "shell: bad variable: expected ${NAME}\n");
        return -1;
    }
    char *name = copy_range(text, length);

    Expansion value = {0};
    add_parameter(&value, name, 1);
    int status = 0;
    if (wants_length) {
        add_number(expansion, (long long)value.text.length);
    } else if (*rest != '\0' && value.text.length == 0) {
        char *fallback = expand_value(rest + 2);
        if (fallback == NULL) {
            status = -1;
        } else {
            add_value(expansion, fallback, in_quotes);
            free(fallback);
        }
    } else {
        add_parameter(expansion, name, in_quotes);
    }
    clear_expansion(&value);
    free(name);
    return status;
}

/* Replace what starts with the '$' at *cursor. Any other '$' is an ordinary one. */
static int expand_dollar(const char **cursor, Expansion *expansion, int in_quotes) {
    const char *text = *cursor + 1;
    if (*text == '{' || *text == '(') {
        const char *end = skip_dollar(*cursor);
        if (end == NULL) {
            fprintf(stderr, "shell: missing closing %c\n", *text == '{' ? '}' : ')');
            return -1;
        }
        *cursor = end;
        int status = 0;
        if (*text == '{') {
            char *inside = copy_range(text + 1, (size_t)(end - text) - 2);
            status = expand_braces(expansion, inside, in_quotes);
            free(inside);
        } else if (text[1] == '(' && end[-2] == ')' && end - text >= 4) {
            char *inside = copy_range(text + 2, (size_t)(end - text) - 4);
            char *formula = expand_value(inside);
            long long number = 0;
            status = formula == NULL ? -1 : calculate(formula, &number);
            if (status == 0) {
                add_number(expansion, number);
            }
            free(formula);
            free(inside);
        } else {
            char *inside = copy_range(text + 1, (size_t)(end - text) - 2);
            char *output = capture_output(inside);
            add_value(expansion, output, in_quotes);
            free(output);
            free(inside);
        }
        return status;
    }

    size_t length = isdigit((unsigned char)*text) ? 1 : parameter_length(text);
    if (length == 0) {
        add_literal(expansion, '$');
    } else {
        char *name = copy_range(text, length);
        add_parameter(expansion, name, in_quotes);
        free(name);
    }
    *cursor = text + length;
    return 0;
}

static int expand(const char *word, Expansion *expansion) {
    const char *home = get_variable("HOME");
    if (*word == '~' && home != NULL && (word[1] == '/' || word[1] == '\0')) {
        add_value(expansion, home, 1);
        word++;
    }

    int in_quotes = 0; /* double ones: single ones are handled in one go */
    while (*word != '\0') {
        if (*word == '\\' && word[1] == '\n') {
            word += 2; /* the command goes on in the next line */
        } else if (*word == '\\' && word[1] != '\0') {
            word++;
            /* Inside double quotes, only these characters can be escaped. */
            if (in_quotes && strchr("\"\\$`", *word) == NULL) {
                add_literal(expansion, '\\');
            }
            add_literal(expansion, *word++);
            expansion->is_quoted = 1;
        } else if (*word == '\'' && !in_quotes && strchr(word + 1, '\'') != NULL) {
            for (word++; *word != '\''; word++) {
                add_literal(expansion, *word);
            }
            word++;
            expansion->is_quoted = 1;
        } else if (!in_quotes && arguments.count == 0 && strncmp(word, "\"$@\"", 4) == 0) {
            word += 4; /* no arguments, not even an empty one */
        } else if (*word == '"') {
            word++;
            in_quotes = !in_quotes;
            expansion->is_quoted = 1;
        } else if (*word == '$') {
            if (expand_dollar(&word, expansion, in_quotes) != 0) {
                return -1;
            }
        } else if (in_quotes) {
            add_literal(expansion, *word++);
        } else {
            add_unquoted(expansion, *word++);
        }
    }
    return 0;
}

int expand_word(const char *word, List *result) {
    Expansion expansion = {.result = result};
    int status = expand(word, &expansion);
    if (status == 0) {
        finish_argument(&expansion);
    }
    clear_expansion(&expansion);
    return status;
}

char *expand_value(const char *word) {
    Expansion expansion = {0};
    char *value = expand(word, &expansion) == 0 ? take_text(&expansion.text) : NULL;
    clear_expansion(&expansion);
    return value;
}
