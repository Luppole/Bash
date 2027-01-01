/* A small Unix shell: built-in commands, programs, pipes, redirection and variables. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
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

#define MAX_COMMANDS 32
#define MAX_REDIRECTS 8
#define MAX_HISTORY 256

typedef struct {
    int fd;     /* the descriptor being redirected */
    int source; /* copy this descriptor, or -1 to open path */
    int flags;
    char *path;
} Redirect;

typedef struct {
    char **args; /* ends with NULL, ready for execvp */
    int count;
    int capacity;
    Redirect redirects[MAX_REDIRECTS];
    int redirect_count;
} Command;

typedef struct {
    Command commands[MAX_COMMANDS];
    int count;
} Pipeline;

/* What follows a pipeline, which decides if the next one runs. */
typedef enum { END, ALWAYS, IF_OK, IF_FAILED } Connector;

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} Buffer;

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

static void *check_memory(void *memory) {
    if (memory == NULL) {
        perror("shell");
        exit(1);
    }
    return memory;
}

static void append(Buffer *buffer, char c) {
    if (buffer->length + 1 >= buffer->capacity) {
        buffer->capacity = buffer->capacity ? buffer->capacity * 2 : 32;
        buffer->data = check_memory(realloc(buffer->data, buffer->capacity));
    }
    buffer->data[buffer->length++] = c;
    buffer->data[buffer->length] = '\0';
}

static void add_arg(Command *command, const char *text) {
    if (command->count + 1 >= command->capacity) {
        command->capacity = command->capacity ? command->capacity * 2 : 8;
        command->args = check_memory(
            realloc(command->args, command->capacity * sizeof(*command->args)));
    }
    command->args[command->count++] = check_memory(strdup(text));
    command->args[command->count] = NULL;
}

static void free_pipeline(Pipeline *pipeline) {
    for (int i = 0; i < pipeline->count; i++) {
        Command *command = &pipeline->commands[i];
        for (int j = 0; j < command->count; j++) {
            free(command->args[j]);
        }
        free(command->args);
        for (int j = 0; j < command->redirect_count; j++) {
            free(command->redirects[j].path);
        }
    }
}

static int syntax_error(const char *message) {
    fprintf(stderr, "syntax error: %s\n", message);
    return -1;
}

static size_t name_length(const char *text) {
    size_t length = 0;
    if (isalpha((unsigned char)*text) || *text == '_') {
        while (isalnum((unsigned char)text[length]) || text[length] == '_') {
            length++;
        }
    }
    return length;
}

/*
 * One word being read. Wildcards only count outside quotes, so pattern holds
 * the same text with every literal wildcard escaped for glob().
 */
typedef struct {
    Buffer text;
    Buffer pattern;
    int quoted;
    int has_wildcard;
} Word;

static void free_word(Word *word) {
    free(word->text.data);
    free(word->pattern.data);
}

static void add_literal(Word *word, char c) {
    append(&word->text, c);
    if (strchr("*?[]\\", c) != NULL) {
        append(&word->pattern, '\\');
    }
    append(&word->pattern, c);
}

static void add_text(Word *word, const char *text) {
    while (text != NULL && *text != '\0') {
        add_literal(word, *text++);
    }
}

/* Read $NAME, ${NAME} or $? at *cursor. Any other '$' is an ordinary one. */
static int read_variable(const char **cursor, Word *word) {
    const char *read = *cursor + 1;
    if (*read == '?') {
        char status[16];
        snprintf(status, sizeof(status), "%d", last_status);
        add_text(word, status);
        *cursor = read + 1;
        return 0;
    }

    int braces = *read == '{';
    read += braces;
    size_t length = name_length(read);
    if (braces && (length == 0 || read[length] != '}')) {
        return syntax_error("expected ${NAME}");
    }
    if (length == 0) {
        add_literal(word, '$');
        *cursor = read;
        return 0;
    }
    char *name = check_memory(strndup(read, length));
    add_text(word, getenv(name));
    free(name);
    *cursor = read + length + braces;
    return 0;
}

static int is_separator(char c) {
    return c == '\0' || strchr(" \t|&;<>", c) != NULL;
}

/* Read one word, replacing variables and a leading '~'. */
static int read_word(const char **cursor, Word *word) {
    const char *read = *cursor;
    char quote = '\0';

    const char *home = getenv("HOME");
    if (*read == '~' && home != NULL && (read[1] == '/' || is_separator(read[1]))) {
        add_text(word, home);
        read++;
    }

    while (quote != '\0' ? *read != '\0' : !is_separator(*read)) {
        if (*read == '\\' && quote != '\'' && read[1] != '\0') {
            read++;
            /* Inside double quotes, only these characters can be escaped. */
            if (quote == '"' && strchr("\"\\$`", *read) == NULL) {
                add_literal(word, '\\');
            }
            add_literal(word, *read++);
            word->quoted = 1;
        } else if (quote == '\0' && (*read == '\'' || *read == '"')) {
            quote = *read++;
            word->quoted = 1;
        } else if (*read == quote) {
            quote = '\0';
            read++;
        } else if (*read == '$' && quote != '\'') {
            if (read_variable(&read, word) != 0) {
                return -1;
            }
        } else if (quote == '\0' && strchr("*?[]", *read) != NULL) {
            word->has_wildcard = 1;
            append(&word->text, *read);
            append(&word->pattern, *read++);
        } else {
            add_literal(word, *read++);
        }
    }
    if (quote != '\0') {
        fprintf(stderr, "syntax error: missing closing %c\n", quote);
        return -1;
    }
    *cursor = read;
    return 0;
}

/* Add a word's arguments: the files it matches, or else the word itself. */
static void add_word(Command *command, const Word *word) {
    glob_t matches;
    if (word->has_wildcard && glob(word->pattern.data, 0, NULL, &matches) == 0) {
        for (size_t i = 0; i < matches.gl_pathc; i++) {
            add_arg(command, matches.gl_pathv[i]);
        }
        globfree(&matches);
    } else if (word->text.length > 0) {
        add_arg(command, word->text.data);
    } else if (word->quoted) {
        add_arg(command, "");
    }
}

/* Read <, >, >>, 2>, 2>> or a copy such as 2>&1, and the file that follows. */
static int read_redirect(const char **cursor, Command *command) {
    if (command->redirect_count == MAX_REDIRECTS) {
        return syntax_error("too many redirections");
    }
    const char *read = *cursor;
    Redirect redirect = {.fd = -1, .source = -1};
    if (isdigit((unsigned char)*read)) {
        redirect.fd = *read++ - '0';
    }
    if (*read == '<') {
        redirect.flags = O_RDONLY;
        read++;
        if (redirect.fd == -1) {
            redirect.fd = STDIN_FILENO;
        }
    } else {
        redirect.flags = O_WRONLY | O_CREAT | (read[1] == '>' ? O_APPEND : O_TRUNC);
        read += read[1] == '>' ? 2 : 1;
        if (redirect.fd == -1) {
            redirect.fd = STDOUT_FILENO;
        }
        if (*read == '&' && (read[1] == '1' || read[1] == '2') && is_separator(read[2])) {
            redirect.source = read[1] - '0';
            read += 2;
        }
    }

    if (redirect.source == -1) {
        read += strspn(read, " \t");
        Word word = {0};
        const char *start = read;
        if (read_word(&read, &word) != 0) {
            free_word(&word);
            return -1;
        }
        if (read == start) {
            free_word(&word);
            return syntax_error("expected a file name after a redirection");
        }
        redirect.path = check_memory(strdup(word.text.data != NULL ? word.text.data : ""));
        free_word(&word);
    }
    command->redirects[command->redirect_count++] = redirect;
    *cursor = read;
    return 0;
}

/*
 * Read commands up to ';', '&&', '||' or the end of the line, and move the
 * cursor past them. Returns 0, or -1 after printing a syntax error. Either
 * way, the pipeline has to be freed.
 */
static int parse_pipeline(const char **cursor, Pipeline *pipeline, Connector *next) {
    memset(pipeline, 0, sizeof(*pipeline));
    pipeline->count = 1;
    *next = END;
    int is_empty = 1; /* nothing read yet for the current command */

    for (;;) {
        Command *command = &pipeline->commands[pipeline->count - 1];
        const char *read = *cursor + strspn(*cursor, " \t");
        *cursor = read;

        if (*read == '\0' || *read == '#') {
            *cursor = read + strlen(read);
            if (is_empty && pipeline->count > 1) {
                return syntax_error("nothing after '|'");
            }
            return 0;
        }
        if (*read == ';' || *read == '&' || *read == '|') {
            int is_double = read[1] == *read && *read != ';';
            if (*read == '&' && !is_double) {
                return syntax_error("background jobs (&) are not supported");
            }
            if (is_empty) {
                fprintf(stderr, "syntax error near '%.*s'\n", is_double ? 2 : 1, read);
                return -1;
            }
            *cursor = read + (is_double ? 2 : 1);
            if (*read == '|' && !is_double) {
                if (pipeline->count == MAX_COMMANDS) {
                    return syntax_error("too many commands");
                }
                pipeline->count++;
                is_empty = 1;
                continue;
            }
            *next = *read == ';' ? ALWAYS : *read == '&' ? IF_OK : IF_FAILED;
            return 0;
        }

        is_empty = 0;
        if (*read == '<' || *read == '>' ||
            (*read >= '0' && *read <= '2' && (read[1] == '<' || read[1] == '>'))) {
            if (read_redirect(cursor, command) != 0) {
                return -1;
            }
            continue;
        }
        Word word = {0};
        int status = read_word(cursor, &word);
        if (status == 0) {
            add_word(command, &word);
        }
        free_word(&word);
        if (status != 0) {
            return -1;
        }
    }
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

static int cmd_export(int argc, char **argv) {
    if (argc < 2) {
        return usage("export NAME=VALUE...");
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        size_t length = name_length(argv[i]);
        if (length == 0 || (argv[i][length] != '=' && argv[i][length] != '\0')) {
            fprintf(stderr, "export: %s: not a valid name\n", argv[i]);
            status = 1;
        } else if (argv[i][length] == '=') {
            argv[i][length] = '\0';
            if (setenv(argv[i], argv[i] + length + 1, 1) != 0) {
                status = fail("export", argv[i]);
            }
        }
    }
    return status;
}

static int cmd_unset(int argc, char **argv) {
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (unsetenv(argv[i]) != 0) {
            status = fail("unset", argv[i]);
        }
    }
    return status;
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

/* Skip hidden files, like ls does. */
static int is_visible(const struct dirent *entry) {
    return entry->d_name[0] != '.';
}

static int list_directory(const char *path) {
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

/* Lists files first, then what's in each directory. */
static int cmd_ls(int argc, char **argv) {
    if (argc == 1) {
        return list_directory(".");
    }
    int status = 0;
    int printed = 0;
    struct stat info;
    for (int i = 1; i < argc; i++) {
        if (stat(argv[i], &info) != 0 && lstat(argv[i], &info) != 0) {
            status = fail("ls", argv[i]);
        } else if (!S_ISDIR(info.st_mode)) {
            printf("%s\n", argv[i]);
            printed = 1;
        }
    }
    for (int i = 1; i < argc; i++) {
        if (stat(argv[i], &info) == 0 && S_ISDIR(info.st_mode)) {
            if (argc > 2) {
                printf("%s%s:\n", printed ? "\n" : "", argv[i]);
            }
            status |= list_directory(argv[i]);
            printed = 1;
        }
    }
    return status;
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
        /* Update the time of a file that exists, or else create it. */
        if (utimensat(AT_FDCWD, argv[i], NULL, 0) == 0) {
            continue;
        }
        int file = errno == ENOENT ? open(argv[i], O_WRONLY | O_CREAT, 0666) : -1;
        if (file < 0) {
            status = fail("touch", argv[i]);
        } else {
            close(file);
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
    int recursive = 0;
    int force = 0; /* missing files aren't an error */
    int first = 1;
    for (; first < argc && argv[first][0] == '-' && argv[first][1] != '\0'; first++) {
        if (strcmp(argv[first], "--") == 0) {
            first++;
            break;
        }
        for (const char *option = argv[first] + 1; *option != '\0'; option++) {
            if (*option == 'r' || *option == 'R') {
                recursive = 1;
            } else if (*option == 'f') {
                force = 1;
            } else {
                return usage("rm [-rf] PATH...");
            }
        }
    }
    if (argc <= first) {
        return force ? 0 : usage("rm [-rf] PATH...");
    }

    int status = 0;
    for (int i = first; i < argc; i++) {
        struct stat info;
        if (lstat(argv[i], &info) != 0) {
            if (!force || errno != ENOENT) {
                status = fail("rm", argv[i]);
            }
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

typedef enum {
    IN_CHILD,   /* an ordinary command */
    IN_SHELL,   /* changes the shell itself, so it can't run in a child */
    PLAIN_ONLY, /* the program of the same name handles any options */
} Kind;

static const struct {
    const char *name;
    Builtin run;
    Kind kind;
} builtins[] = {
    {"cat", cmd_cat, PLAIN_ONLY},     {"cd", cmd_cd, IN_SHELL},
    {"echo", cmd_echo, IN_CHILD},     {"exit", cmd_exit, IN_SHELL},
    {"export", cmd_export, IN_SHELL}, {"file", cmd_file, PLAIN_ONLY},
    {"history", cmd_history, IN_CHILD}, {"ls", cmd_ls, PLAIN_ONLY},
    {"mkdir", cmd_mkdir, PLAIN_ONLY}, {"pwd", cmd_pwd, IN_CHILD},
    {"rm", cmd_rm, IN_CHILD},         {"touch", cmd_touch, PLAIN_ONLY},
    {"unset", cmd_unset, IN_SHELL},
};

/* Find the built-in for a command, or NULL if it should run as a program. */
static Builtin find_builtin(const Command *command, int *in_shell) {
    *in_shell = 0;
    for (size_t i = 0; i < sizeof(builtins) / sizeof(*builtins); i++) {
        if (strcmp(builtins[i].name, command->args[0]) != 0) {
            continue;
        }
        for (int j = 1; builtins[i].kind == PLAIN_ONLY && j < command->count; j++) {
            if (command->args[j][0] == '-') {
                return NULL;
            }
        }
        *in_shell = builtins[i].kind == IN_SHELL;
        return builtins[i].run;
    }
    return NULL;
}

/* ---------- running commands ---------- */

/* Point descriptors at the files a command names, from left to right. */
static int apply_redirects(const Command *command) {
    for (int i = 0; i < command->redirect_count; i++) {
        const Redirect *redirect = &command->redirects[i];
        int source = redirect->source;
        if (source == -1) {
            source = open(redirect->path, redirect->flags, 0666);
            if (source < 0) {
                return fail("shell", redirect->path);
            }
        }
        if (source != redirect->fd) {
            if (dup2(source, redirect->fd) < 0) {
                return fail("shell", "redirection");
            }
            if (redirect->source == -1) {
                close(source);
            }
        }
    }
    return 0;
}

/* Run a built-in inside the shell, then undo its redirections. */
static int run_in_shell(Builtin builtin, Command *command) {
    int saved[3];
    fflush(stdout);
    for (int fd = 0; fd < 3; fd++) {
        saved[fd] = fcntl(fd, F_DUPFD_CLOEXEC, 10);
    }
    int status = apply_redirects(command);
    if (status == 0) {
        status = builtin(command->count, command->args);
    }
    fflush(stdout);
    for (int fd = 0; fd < 3; fd++) {
        if (saved[fd] >= 0) {
            dup2(saved[fd], fd);
            close(saved[fd]);
        }
    }
    return status;
}

/* Runs in a child process and never returns. */
static void run_child(Command *command) {
    signal(SIGINT, SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    if (apply_redirects(command) != 0) {
        _exit(1);
    }
    if (command->count == 0) {
        _exit(0);
    }
    int in_shell;
    Builtin builtin = find_builtin(command, &in_shell);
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
    if (WIFSIGNALED(wait_status) && WTERMSIG(wait_status) == SIGINT) {
        fprintf(stderr, "\n"); /* the terminal has just shown ^C */
    }
    return failed ? 1 : exit_status(wait_status);
}

/* Check the whole line first, so that a mistake at its end runs nothing. */
static int check_syntax(const char *line) {
    Connector next = END;
    do {
        line += strspn(line, " \t");
        if ((*line == '\0' || *line == '#') && (next == IF_OK || next == IF_FAILED)) {
            return syntax_error(next == IF_OK ? "nothing after '&&'" : "nothing after '||'");
        }
        Pipeline pipeline;
        int status = parse_pipeline(&line, &pipeline, &next);
        free_pipeline(&pipeline);
        if (status != 0) {
            return -1;
        }
    } while (next != END);
    return 0;
}

static int run_commands(Pipeline *pipeline) {
    Command *first = &pipeline->commands[0];
    if (pipeline->count == 1) {
        if (first->count == 0 && first->redirect_count == 0) {
            return 0; /* only unset variables */
        }
        int in_shell = 0;
        Builtin builtin = first->count > 0 ? find_builtin(first, &in_shell) : NULL;
        if (in_shell) {
            return run_in_shell(builtin, first);
        }
    }
    return run_pipeline(pipeline);
}

/*
 * Run a line, updating last_status. Each pipeline is parsed just before it
 * runs, so its variables and wildcards see what the earlier ones did.
 */
static void run_line(const char *line) {
    line += strspn(line, " \t");
    if (*line == '\0' || *line == '#') {
        return;
    }
    if (check_syntax(line) != 0) {
        last_status = 2;
        return;
    }
    Connector previous = ALWAYS;
    while (previous != END && !should_exit) {
        line += strspn(line, " \t");
        if (*line == '\0' || *line == '#') {
            break; /* the line ended with ';' */
        }
        Pipeline pipeline;
        Connector next;
        if (parse_pipeline(&line, &pipeline, &next) != 0) {
            last_status = 2;
            next = END;
        } else if (previous == ALWAYS || (previous == IF_OK) == (last_status == 0)) {
            last_status = run_commands(&pipeline);
        }
        free_pipeline(&pipeline);
        previous = next;
    }
}

/* Does nothing, but makes getline() return so the shell can start a new line. */
static void handle_interrupt(int signal_number) {
    (void)signal_number;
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

    /* Programs share this input, so never read past the current line. */
    setvbuf(stdin, NULL, _IONBF, 0);

    /* Ctrl+C stops the running program or clears the line, not the shell. */
    struct sigaction interrupt = {.sa_handler = interactive ? handle_interrupt : SIG_IGN};
    sigaction(SIGINT, &interrupt, NULL);
    signal(SIGQUIT, SIG_IGN);

    while (!should_exit) {
        if (interactive) {
            print_prompt();
        }
        errno = 0;
        if (getline(&line, &capacity, stdin) < 0) {
            if (interactive) {
                printf("\n");
            }
            if (errno == EINTR) {
                clearerr(stdin);
                continue;
            }
            break;
        }
        line[strcspn(line, "\n")] = '\0';
        if (line[strspn(line, " \t")] != '\0') {
            add_history(line);
        }
        run_line(line);
        fflush(stdout);
    }

    free(line);
    free_history();
    return last_status;
}
