#include "builtins.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "alias.h"
#include "execute.h"
#include "history.h"
#include "jobs.h"
#include "shell.h"
#include "variables.h"

static int cmd_true(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

static int cmd_false(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 1;
}

static int cmd_exit(int argc, char **argv) {
    should_exit = 1;
    return argc > 1 ? atoi(argv[1]) & 0xff : last_status;
}

static int cmd_cd(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : get_variable("HOME");
    if (path == NULL) {
        fprintf(stderr, "cd: HOME is not set\n");
        return 1;
    }
    int is_back = strcmp(path, "-") == 0;
    if (is_back) {
        path = get_variable("OLDPWD");
        if (path == NULL) {
            fprintf(stderr, "cd: there is no previous directory\n");
            return 1;
        }
    }
    char old[PATH_MAX];
    int has_old = getcwd(old, sizeof(old)) != NULL;
    if (chdir(path) != 0) {
        return fail("cd", path);
    }
    if (is_back) {
        printf("%s\n", path);
    }
    if (has_old) {
        set_variable("OLDPWD", old);
    }
    char new[PATH_MAX];
    if (getcwd(new, sizeof(new)) != NULL) {
        set_variable("PWD", new);
    }
    return 0;
}

static int cmd_pwd(int argc, char **argv) {
    (void)argc;
    (void)argv;
    char path[PATH_MAX];
    if (getcwd(path, sizeof(path)) == NULL) {
        return fail("pwd", ".");
    }
    printf("%s\n", path);
    return 0;
}

static int cmd_echo(int argc, char **argv) {
    int newline = argc < 2 || strcmp(argv[1], "-n") != 0;
    int first = newline ? 1 : 2;
    for (int i = first; i < argc; i++) {
        printf("%s%s", i > first ? " " : "", argv[i]);
    }
    if (newline) {
        printf("\n");
    }
    return 0;
}

static int cmd_history(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "-c") == 0) {
        clear_history();
        return 0;
    }
    for (int i = 0; i < history_count(); i++) {
        printf("%d: %s\n", i + 1, history_line(i));
    }
    return 0;
}

static int cmd_export(int argc, char **argv) {
    if (argc < 2) {
        return usage("export NAME[=VALUE]...");
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        size_t length = name_length(argv[i]);
        if (length == 0 || (argv[i][length] != '=' && argv[i][length] != '\0')) {
            fprintf(stderr, "export: %s: not a valid name\n", argv[i]);
            status = 1;
            continue;
        }
        char *name = copy_range(argv[i], length);
        if (argv[i][length] == '=') {
            set_variable(name, argv[i] + length + 1);
        }
        export_variable(name);
        free(name);
    }
    return status;
}

static int cmd_unset(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        unset_variable(argv[i]);
    }
    return 0;
}

static int cmd_shift(int argc, char **argv) {
    int count = argc > 1 ? atoi(argv[1]) : 1;
    if (count < 0 || count > arguments.count) {
        fprintf(stderr, "shift: there are only %d arguments\n", arguments.count);
        return 1;
    }
    for (int i = 0; i < count; i++) {
        free(arguments.items[i]);
    }
    if (count > 0) {
        /* The NULL at the end moves too. */
        memmove(arguments.items, arguments.items + count,
                (size_t)(arguments.count - count + 1) * sizeof(*arguments.items));
        arguments.count -= count;
    }
    return 0;
}

/* Run a file's commands in this shell, so that it can set variables and functions. */
static int cmd_source(int argc, char **argv) {
    static int depth = 0;
    if (argc != 2) {
        return usage("source FILE");
    }
    FILE *file = fopen(argv[1], "re");
    if (file == NULL) {
        return fail("source", argv[1]);
    }
    if (depth == 100) {
        fprintf(stderr, "source: %s: too many nested files\n", argv[1]);
        fclose(file);
        return 1;
    }
    depth++;
    last_status = 0;
    run_stream(file, 0);
    depth--;
    should_return = 0;
    fclose(file);
    return last_status;
}

/*
 * Read a line into variables. The last one gets everything that's left. Reads
 * one byte at a time, because later commands need the lines after it.
 */
static int cmd_read(int argc, char **argv) {
    Buffer line = {0};
    char c;
    ssize_t size;
    while ((size = read(STDIN_FILENO, &c, 1)) != 0) {
        if (size < 0) {
            if (errno == EINTR && !interrupted) {
                continue;
            }
            break;
        }
        if (c == '\n') {
            break;
        }
        if (c != '\0') {
            append(&line, c);
        }
    }
    int has_line = size > 0 || line.length > 0;
    char *text = take_text(&line);

    char *rest = text + strspn(text, " \t");
    size_t length = strlen(rest);
    while (length > 0 && strchr(" \t", rest[length - 1]) != NULL) {
        rest[--length] = '\0';
    }
    for (int i = 1; i < argc; i++) {
        size_t size_of_word = i == argc - 1 ? strlen(rest) : strcspn(rest, " \t");
        char *word = copy_range(rest, size_of_word);
        set_variable(argv[i], word);
        free(word);
        rest += size_of_word;
        rest += strspn(rest, " \t");
    }
    free(text);
    return has_line ? 0 : 1;
}

static int cmd_type(int argc, char **argv);

typedef enum {
    IN_CHILD,   /* in its own process, so that Ctrl+C can stop it */
    IN_SHELL,   /* quick, or has to change the shell itself */
    PLAIN_ONLY, /* as IN_CHILD, but the program of the same name handles any options */
} Kind;

static const struct {
    const char *name;
    Builtin run;
    Kind kind;
} builtins[] = {
    {".", cmd_source, IN_SHELL},        {":", cmd_true, IN_SHELL},
    {"alias", cmd_alias, IN_SHELL},     {"bg", cmd_bg, IN_SHELL},
    {"break", cmd_break, IN_SHELL},     {"cat", cmd_cat, PLAIN_ONLY},
    {"cd", cmd_cd, IN_SHELL},           {"continue", cmd_break, IN_SHELL},
    {"echo", cmd_echo, IN_SHELL},       {"exit", cmd_exit, IN_SHELL},
    {"export", cmd_export, IN_SHELL},   {"false", cmd_false, IN_SHELL},
    {"fg", cmd_fg, IN_SHELL},           {"file", cmd_file, PLAIN_ONLY},
    {"history", cmd_history, IN_SHELL}, {"jobs", cmd_jobs, IN_SHELL},
    {"kill", cmd_kill, IN_SHELL},       {"ls", cmd_ls, PLAIN_ONLY},
    {"mkdir", cmd_mkdir, PLAIN_ONLY},   {"pwd", cmd_pwd, IN_SHELL},
    {"read", cmd_read, IN_SHELL},       {"return", cmd_return, IN_SHELL},
    {"rm", cmd_rm, IN_CHILD},           {"shift", cmd_shift, IN_SHELL},
    {"source", cmd_source, IN_SHELL},   {"touch", cmd_touch, PLAIN_ONLY},
    {"true", cmd_true, IN_SHELL},       {"type", cmd_type, IN_SHELL},
    {"unalias", cmd_unalias, IN_SHELL}, {"unset", cmd_unset, IN_SHELL},
    {"wait", cmd_wait, IN_SHELL},
};

#define BUILTIN_COUNT (sizeof(builtins) / sizeof(*builtins))

Builtin find_builtin(int argc, char **argv, int *in_shell) {
    for (size_t i = 0; i < BUILTIN_COUNT; i++) {
        if (strcmp(builtins[i].name, argv[0]) != 0) {
            continue;
        }
        for (int j = 1; builtins[i].kind == PLAIN_ONLY && j < argc; j++) {
            if (argv[j][0] == '-') {
                return NULL;
            }
        }
        if (in_shell != NULL) {
            *in_shell = builtins[i].kind == IN_SHELL;
        }
        return builtins[i].run;
    }
    return NULL;
}

void list_builtins(List *names) {
    for (size_t i = 0; i < BUILTIN_COUNT; i++) {
        list_add(names, builtins[i].name);
    }
}

/* Find a program in PATH, or return NULL. */
static char *find_program(const char *name) {
    const char *path = get_variable("PATH");
    while (path != NULL && *path != '\0' && strchr(name, '/') == NULL) {
        size_t length = strcspn(path, ":");
        Buffer file = {0};
        char *directory = copy_range(path, length);
        append_text(&file, length > 0 ? directory : ".");
        append(&file, '/');
        append_text(&file, name);
        free(directory);
        if (access(file.data, X_OK) == 0) {
            return file.data;
        }
        free(file.data);
        path += length + (path[length] == ':');
    }
    return strchr(name, '/') != NULL && access(name, X_OK) == 0 ? copy_text(name) : NULL;
}

/* Say what each name would run. */
static int cmd_type(int argc, char **argv) {
    int status = 0;
    for (int i = 1; i < argc; i++) {
        char *program = NULL;
        if (get_alias(argv[i]) != NULL) {
            printf("%s is an alias for %s\n", argv[i], get_alias(argv[i]));
            continue;
        }
        if (is_function(argv[i])) {
            printf("%s is a function\n", argv[i]);
            continue;
        }
        if (find_builtin(1, argv + i, NULL) != NULL) {
            printf("%s is built into the shell\n", argv[i]);
        } else if ((program = find_program(argv[i])) != NULL) {
            printf("%s is %s\n", argv[i], program);
            free(program);
        } else {
            fprintf(stderr, "type: %s: not found\n", argv[i]);
            status = 1;
        }
    }
    return status;
}
