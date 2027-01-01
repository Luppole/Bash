/* A small Unix shell. See docs/architecture.md for how the parts fit together. */
#include <errno.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "alias.h"
#include "editor.h"
#include "execute.h"
#include "history.h"
#include "jobs.h"
#include "parser.h"
#include "prompt.h"
#include "shell.h"
#include "util.h"
#include "variables.h"

int last_status = 0;
int should_exit = 0;
int should_return = 0;
int interactive = 0;
volatile sig_atomic_t interrupted = 0;

/* Read a line without its newline. Returns NULL at the end, or after Ctrl+C. */
static char *read_line(FILE *file, int show_prompt, int is_continued) {
    if (show_prompt) {
        char *prompt = is_continued ? copy_text("> ") : build_prompt();
        if (can_edit()) {
            char *line = edit_line(prompt);
            int reason = errno;
            free(prompt);
            errno = reason;
            return line;
        }
        printf("%s", prompt);
        fflush(stdout);
        free(prompt);
    }
    char *line = NULL;
    size_t capacity = 0;
    errno = 0;
    if (getline(&line, &capacity, file) < 0) {
        int reason = errno;
        free(line);
        if (show_prompt) {
            printf("\n");
            clearerr(file);
        }
        errno = reason;
        return NULL;
    }
    line[strcspn(line, "\n")] = '\0';
    return line;
}

void run_stream(FILE *file, int show_prompt) {
    Buffer text = {0}; /* lines that don't make up a whole command yet */
    char message[128] = "";

    while (!should_exit && !should_return) {
        if (show_prompt) {
            interrupted = 0;
            report_jobs();
        }
        char *line = read_line(file, show_prompt, text.length > 0);
        if (line == NULL) {
            if (show_prompt && errno == EINTR) {
                last_status = 128 + SIGINT;
                free(text.data);
                text = (Buffer){0};
                continue;
            }
            if (text.length > 0) {
                fprintf(stderr, "%s\n", message);
                last_status = 2;
            }
            break;
        }
        if (file == stdin) {
            add_history(line);
        }
        append_text(&text, line);
        append(&text, '\n');
        free(line);

        Node *tree = NULL;
        ParseResult result = parse(text.data, &tree, message, sizeof(message));
        if (result == INCOMPLETE) {
            continue;
        }
        free(text.data);
        text = (Buffer){0};
        if (result == INVALID) {
            fprintf(stderr, "%s\n", message);
            last_status = 2;
            if (!show_prompt) {
                break; /* the rest of a broken script can't be trusted */
            }
            continue;
        }
        if (tree->part_count > 0) {
            execute(tree);
        }
        free_node(tree);
        fflush(stdout);
        if (interrupted) {
            last_status = 128 + SIGINT;
            if (!show_prompt) {
                break;
            }
            fprintf(stderr, "\n"); /* the terminal has just shown ^C */
        }
    }
    free(text.data);
}

void run_text(const char *text) {
    Buffer lines = {0};
    append_text(&lines, text);
    append(&lines, '\n');
    FILE *file = fmemopen(lines.data, lines.length, "r");
    if (file == NULL) {
        last_status = fail("shell", "memory");
    } else {
        run_stream(file, 0);
        fclose(file);
    }
    free(lines.data);
}

/* The path of a file in the home directory, or NULL. */
static char *home_file(const char *name) {
    const char *home = get_variable("HOME");
    if (home == NULL) {
        return NULL;
    }
    Buffer path = {0};
    append_text(&path, home);
    append(&path, '/');
    append_text(&path, name);
    return path.data;
}

/* Load the history, and run the user's startup file. */
static void load_user_files(void) {
    char *path = home_file(".shell_history");
    if (path != NULL) {
        open_history(path);
        free(path);
    }
    path = home_file(".shellrc");
    FILE *file = path != NULL ? fopen(path, "re") : NULL;
    if (file != NULL) {
        run_stream(file, 0);
        should_return = 0;
        fclose(file);
    }
    free(path);
}

static void print_help(void) {
    printf("usage: shell [FILE [ARGUMENT...]]\n"
           "       shell -c COMMANDS [NAME [ARGUMENT...]]\n"
           "\n"
           "Runs the commands in FILE or COMMANDS. Without them, reads commands\n"
           "from the terminal or standard input.\n"
           "\n"
           "  --help     show this text\n"
           "  --version  show the version\n");
}

static void set_arguments(int argc, char **argv) {
    for (int i = 0; i < argc; i++) {
        if (i == 0) {
            script_name = argv[0];
        } else {
            list_add(&arguments, argv[i]);
        }
    }
}

/* Returns 0 if the arguments don't say what to run. */
static int run_arguments(int argc, char **argv) {
    if (argc < 2) {
        return 0;
    }
    if (strcmp(argv[1], "--help") == 0) {
        print_help();
    } else if (strcmp(argv[1], "--version") == 0) {
        printf("shell %s\n", SHELL_VERSION);
    } else if (strcmp(argv[1], "-c") == 0 && argc > 2) {
        set_arguments(argc - 3, argv + 3);
        run_text(argv[2]);
    } else if (argv[1][0] == '-') {
        fprintf(stderr, "shell: %s: unknown option, or something is missing after it\n", argv[1]);
        last_status = 2;
    } else {
        set_arguments(argc - 1, argv + 1);
        FILE *file = fopen(argv[1], "re");
        if (file == NULL) {
            fail("shell", argv[1]);
            last_status = 127;
        } else {
            run_stream(file, 0);
            fclose(file);
        }
    }
    return 1;
}

int main(int argc, char **argv) {
    shell_pid = getpid();
    setlocale(LC_CTYPE, "");

    if (!run_arguments(argc, argv)) {
        /* Programs share this input, so never read past the current line. */
        setvbuf(stdin, NULL, _IONBF, 0);
        interactive = isatty(STDIN_FILENO);
        if (interactive) {
            start_job_control();
            load_user_files();
        }
        run_stream(stdin, interactive);
    }

    fflush(stdout);
    free_jobs();
    free_functions();
    free_aliases();
    free_variables();
    forget_history();
    return last_status;
}
