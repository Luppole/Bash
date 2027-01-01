/* A small Unix shell. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

int main(int argc, char **argv) {
    shell_pid = getpid();
    (void)argc;
    (void)argv;

    /* Programs share this input, so never read past the current line. */
    setvbuf(stdin, NULL, _IONBF, 0);
    interactive = isatty(STDIN_FILENO);
    if (interactive) {
        start_job_control();
    }
    run_stream(stdin, interactive);

    fflush(stdout);
    free_jobs();
    free_functions();
    free_variables();
    forget_history();
    return last_status;
}
