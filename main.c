/* A small Unix shell: built-in commands, programs, pipes and history. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAX_ARGS 128
#define MAX_COMMANDS 32
#define MAX_HISTORY 256

typedef struct {
    char *args[MAX_ARGS + 1]; /* ends with NULL, ready for execvp */
    int count;
} Command;

typedef struct {
    Command commands[MAX_COMMANDS];
    int count;
} Pipeline;

typedef int (*Builtin)(int argc, char **argv);

static char *history[MAX_HISTORY];
static int history_count = 0;
static int should_exit = 0;
static int last_status = 0;

/* ---------- history ---------- */

/* Remember a line, dropping the oldest one when the list is full. */
static void add_history(const char *line) {
    if (history_count == MAX_HISTORY) {
        free(history[0]);
        memmove(history, history + 1, (MAX_HISTORY - 1) * sizeof(*history));
        history_count--;
    }
    char *copy = strdup(line);
    if (copy != NULL) {
        history[history_count++] = copy;
    }
}

static void free_history(void) {
    for (int i = 0; i < history_count; i++) {
        free(history[i]);
    }
}

/* ---------- parsing ---------- */

/*
 * Split a line into commands and arguments, editing the line in place.
 * Quotes group words, a backslash escapes the next character and '|'
 * separates commands. Returns 0, or -1 after printing a syntax error.
 */
static int parse_line(char *line, Pipeline *pipeline) {
    char *read = line;
    char *write = line;

    pipeline->count = 1;
    pipeline->commands[0].count = 0;

    for (;;) {
        Command *command = &pipeline->commands[pipeline->count - 1];

        while (*read == ' ' || *read == '\t') {
            read++;
        }

        if (*read == '\0' || *read == '|') {
            command->args[command->count] = NULL;
            if (*read == '\0') {
                break;
            }
            if (command->count == 0) {
                fprintf(stderr, "syntax error near '|'\n");
                return -1;
            }
            if (pipeline->count == MAX_COMMANDS) {
                fprintf(stderr, "too many commands\n");
                return -1;
            }
            read++;
            pipeline->commands[pipeline->count++].count = 0;
            continue;
        }

        if (command->count == MAX_ARGS) {
            fprintf(stderr, "too many arguments\n");
            return -1;
        }
        command->args[command->count++] = write;

        char quote = '\0';
        while (*read != '\0') {
            if (quote == '\0' && strchr(" \t|", *read) != NULL) {
                break;
            }
            if (*read == '\\' && quote != '\'' && read[1] != '\0') {
                read++;
                *write++ = *read++;
            } else if (quote == '\0' && (*read == '\'' || *read == '"')) {
                quote = *read++;
            } else if (*read == quote) {
                quote = '\0';
                read++;
            } else {
                *write++ = *read++;
            }
        }
        if (quote != '\0') {
            fprintf(stderr, "syntax error: missing closing %c\n", quote);
            return -1;
        }

        /* Ending the word may overwrite the separator, so look at it first. */
        char separator = *read;
        if (separator != '\0') {
            read++;
        }
        *write++ = '\0';
        if (separator == '|') {
            command->args[command->count] = NULL;
            if (pipeline->count == MAX_COMMANDS) {
                fprintf(stderr, "too many commands\n");
                return -1;
            }
            pipeline->commands[pipeline->count++].count = 0;
        } else if (separator == '\0') {
            command->args[command->count] = NULL;
            break;
        }
    }

    if (pipeline->count > 1 && pipeline->commands[pipeline->count - 1].count == 0) {
        fprintf(stderr, "syntax error: nothing after '|'\n");
        return -1;
    }
    return 0;
}

/* ---------- built-in commands ---------- */

static int fail(const char *command, const char *subject) {
    fprintf(stderr, "%s: %s: %s\n", command, subject, strerror(errno));
    return 1;
}

static int usage(const char *text) {
    fprintf(stderr, "usage: %s\n", text);
    return 2;
}

static int cmd_exit(int argc, char **argv) {
    if (argc > 1) {
        last_status = atoi(argv[1]) & 0xff;
    }
    should_exit = 1;
    return last_status;
}

static int cmd_cd(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : getenv("HOME");
    if (path == NULL) {
        fprintf(stderr, "cd: HOME is not set\n");
        return 1;
    }
    return chdir(path) == 0 ? 0 : fail("cd", path);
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

static int cmd_history(int argc, char **argv) {
    (void)argc;
    (void)argv;
    for (int i = 0; i < history_count; i++) {
        printf("%d: %s\n", i + 1, history[i]);
    }
    return 0;
}

static int cmd_echo(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        printf("%s%s", i > 1 ? " " : "", argv[i]);
    }
    printf("\n");
    return 0;
}

/* Skip hidden files, like ls does. */
static int is_visible(const struct dirent *entry) {
    return entry->d_name[0] != '.';
}

static int cmd_ls(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : ".";
    struct dirent **entries;
    int count = scandir(path, &entries, is_visible, alphasort);
    if (count < 0) {
        return fail("ls", path);
    }
    for (int i = 0; i < count; i++) {
        printf("%s\n", entries[i]->d_name);
        free(entries[i]);
    }
    free(entries);
    return 0;
}

static int cmd_mkdir(int argc, char **argv) {
    if (argc < 2) {
        return usage("mkdir DIRECTORY...");
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (mkdir(argv[i], 0777) != 0) {
            status = fail("mkdir", argv[i]);
        }
    }
    return status;
}

static int cmd_touch(int argc, char **argv) {
    if (argc < 2) {
        return usage("touch FILE...");
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        FILE *file = fopen(argv[i], "a");
        if (file == NULL) {
            status = fail("touch", argv[i]);
        } else {
            fclose(file);
        }
    }
    return status;
}

/* Delete a directory and everything in it, without following links. */
static int remove_tree(const char *path) {
    DIR *dir = opendir(path);
    if (dir == NULL) {
        return fail("rm", path);
    }

    int status = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char *child;
        if (asprintf(&child, "%s/%s", path, entry->d_name) < 0) {
            status = 1;
            break;
        }
        struct stat info;
        if (lstat(child, &info) != 0) {
            status = fail("rm", child);
        } else if (S_ISDIR(info.st_mode)) {
            status |= remove_tree(child);
        } else if (unlink(child) != 0) {
            status = fail("rm", child);
        }
        free(child);
    }
    closedir(dir);

    return rmdir(path) == 0 ? status : fail("rm", path);
}

/* The root, the current directory and its parents are never deleted. */
static int is_protected(const char *path) {
    char target[PATH_MAX];
    char current[PATH_MAX];
    if (realpath(path, target) == NULL || getcwd(current, sizeof(current)) == NULL) {
        return 1;
    }
    size_t length = strlen(target);
    return strcmp(target, "/") == 0 ||
           (strncmp(current, target, length) == 0 &&
            (current[length] == '/' || current[length] == '\0'));
}

static int cmd_rm(int argc, char **argv) {
    int recursive = argc > 1 && strcmp(argv[1], "-r") == 0;
    int first = recursive ? 2 : 1;
    if (argc <= first) {
        return usage("rm [-r] PATH...");
    }

    int status = 0;
    for (int i = first; i < argc; i++) {
        struct stat info;
        if (lstat(argv[i], &info) != 0) {
            status = fail("rm", argv[i]);
        } else if (!S_ISDIR(info.st_mode)) {
            if (unlink(argv[i]) != 0) {
                status = fail("rm", argv[i]);
            }
        } else if (!recursive) {
            fprintf(stderr, "rm: %s: is a directory (use rm -r)\n", argv[i]);
            status = 1;
        } else if (is_protected(argv[i])) {
            fprintf(stderr, "rm: %s: refusing to delete this directory\n", argv[i]);
            status = 1;
        } else {
            status |= remove_tree(argv[i]);
        }
    }
    return status;
}

static int copy_to_stdout(FILE *file) {
    char buffer[4096];
    size_t size;
    while ((size = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        fwrite(buffer, 1, size, stdout);
    }
    return ferror(file) ? -1 : 0;
}

static int cmd_cat(int argc, char **argv) {
    if (argc == 1) {
        int status = copy_to_stdout(stdin) == 0 ? 0 : fail("cat", "input");
        clearerr(stdin);
        return status;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        FILE *file = fopen(argv[i], "r");
        if (file == NULL) {
            status = fail("cat", argv[i]);
            continue;
        }
        if (copy_to_stdout(file) != 0) {
            status = fail("cat", argv[i]);
        }
        fclose(file);
    }
    return status;
}

static const char *type_name(mode_t mode) {
    if (S_ISREG(mode)) {
        return mode & S_IXUSR ? "executable file" : "regular file";
    }
    if (S_ISDIR(mode)) return "directory";
    if (S_ISLNK(mode)) return "symbolic link";
    if (S_ISCHR(mode)) return "character device";
    if (S_ISBLK(mode)) return "block device";
    if (S_ISFIFO(mode)) return "FIFO";
    if (S_ISSOCK(mode)) return "socket";
    return "unknown file type";
}

static void print_permissions(mode_t mode) {
    const char letters[] = "rwxrwxrwx";
    for (int i = 0; i < 9; i++) {
        putchar(mode & (0400 >> i) ? letters[i] : '-');
    }
    putchar('\n');
}

static int cmd_file(int argc, char **argv) {
    if (argc != 2 && argc != 3) {
        return usage("file [size|owner|group|permissions] PATH");
    }
    const char *field = argc == 3 ? argv[1] : "type";
    const char *path = argv[argc - 1];

    struct stat info;
    if (lstat(path, &info) != 0) {
        return fail("file", path);
    }
    if (strcmp(field, "type") == 0) {
        printf("%s\n", type_name(info.st_mode));
    } else if (strcmp(field, "size") == 0) {
        printf("%lldB\n", (long long)info.st_size);
    } else if (strcmp(field, "owner") == 0) {
        struct passwd *owner = getpwuid(info.st_uid);
        printf("%s\n", owner != NULL ? owner->pw_name : "unknown");
    } else if (strcmp(field, "group") == 0) {
        struct group *group = getgrgid(info.st_gid);
        printf("%s\n", group != NULL ? group->gr_name : "unknown");
    } else if (strcmp(field, "permissions") == 0) {
        print_permissions(info.st_mode);
    } else {
        return usage("file [size|owner|group|permissions] PATH");
    }
    return 0;
}

static const struct {
    const char *name;
    Builtin run;
} builtins[] = {
    {"cat", cmd_cat},     {"cd", cmd_cd},       {"echo", cmd_echo},
    {"exit", cmd_exit},   {"file", cmd_file},   {"history", cmd_history},
    {"ls", cmd_ls},       {"mkdir", cmd_mkdir}, {"pwd", cmd_pwd},
    {"rm", cmd_rm},       {"touch", cmd_touch},
};

static Builtin find_builtin(const char *name) {
    for (size_t i = 0; i < sizeof(builtins) / sizeof(*builtins); i++) {
        if (strcmp(builtins[i].name, name) == 0) {
            return builtins[i].run;
        }
    }
    return NULL;
}

/* ---------- running commands ---------- */

/* Runs in a child process and never returns. */
static void run_child(Command *command) {
    signal(SIGINT, SIG_DFL);
    Builtin builtin = find_builtin(command->args[0]);
    if (builtin != NULL) {
        int status = builtin(command->count, command->args);
        fflush(stdout);
        _exit(status);
    }
    execvp(command->args[0], command->args);
    int missing = errno == ENOENT;
    fprintf(stderr, "%s: %s\n", command->args[0],
            missing ? "command not found" : strerror(errno));
    _exit(missing ? 127 : 126);
}

static int exit_status(int wait_status) {
    if (WIFSIGNALED(wait_status)) {
        return 128 + WTERMSIG(wait_status);
    }
    return WEXITSTATUS(wait_status);
}

/* Start every command at once, each reading what the previous one writes. */
static int run_pipeline(Pipeline *pipeline) {
    pid_t children[MAX_COMMANDS];
    int started = 0;
    int input = -1;
    int failed = 0;

    fflush(NULL);
    for (int i = 0; i < pipeline->count; i++) {
        int ends[2] = {-1, -1};
        if (i < pipeline->count - 1 && pipe(ends) != 0) {
            perror("pipe");
            failed = 1;
            break;
        }

        pid_t child = fork();
        if (child == 0) {
            if (input != -1) {
                dup2(input, STDIN_FILENO);
                close(input);
            }
            if (ends[1] != -1) {
                dup2(ends[1], STDOUT_FILENO);
                close(ends[0]);
                close(ends[1]);
            }
            run_child(&pipeline->commands[i]);
        }

        if (input != -1) {
            close(input);
        }
        if (ends[1] != -1) {
            close(ends[1]);
        }
        input = ends[0];
        if (child < 0) {
            perror("fork");
            failed = 1;
            break;
        }
        children[started++] = child;
    }
    if (input != -1) {
        close(input);
    }

    int wait_status = 0;
    for (int i = 0; i < started; i++) {
        while (waitpid(children[i], &wait_status, 0) < 0 && errno == EINTR) {
        }
    }
    return failed ? 1 : exit_status(wait_status);
}

static int run_line(char *line) {
    Pipeline pipeline;
    if (parse_line(line, &pipeline) != 0) {
        return 2;
    }
    Command *first = &pipeline.commands[0];
    if (first->count == 0) {
        return last_status;
    }
    /* cd and exit must change the shell itself, so they can't run in a child. */
    Builtin builtin = find_builtin(first->args[0]);
    if (pipeline.count == 1 && builtin != NULL) {
        return builtin(first->count, first->args);
    }
    return run_pipeline(&pipeline);
}

static void print_prompt(void) {
    char path[PATH_MAX];
    const char *user = getenv("USER");
    printf("\033[1;32m%s\033[0m:\033[1;34m%s\033[0m$ ", user != NULL ? user : "user",
           getcwd(path, sizeof(path)) != NULL ? path : "?");
    fflush(stdout);
}

int main(void) {
    int interactive = isatty(STDIN_FILENO);
    char *line = NULL;
    size_t capacity = 0;

    signal(SIGINT, SIG_IGN); /* Ctrl+C stops the running program, not the shell */

    while (!should_exit) {
        if (interactive) {
            print_prompt();
        }
        if (getline(&line, &capacity, stdin) < 0) {
            break;
        }
        line[strcspn(line, "\n")] = '\0';
        if (line[strspn(line, " \t")] != '\0') {
            add_history(line);
        }
        last_status = run_line(line);
        fflush(stdout);
    }

    free(line);
    free_history();
    return last_status;
}
