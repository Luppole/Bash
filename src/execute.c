#include "execute.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "builtins.h"
#include "expand.h"
#include "jobs.h"
#include "shell.h"
#include "variables.h"

#define MAX_CALLS 500

/* A simple command after expansion, ready to run. */
typedef struct {
    List arguments;
    List assignments; /* NAME=value before the command */
    Redirect *redirects;
    int redirect_count;
} Command;

static int captured_status = 0; /* of the last $(...) */
static int is_last_step = 0;    /* in a child with nothing else to do, so it needn't fork */
static int loop_depth = 0;
static int loops_to_leave = 0; /* set by break and continue */
static int should_continue = 0;

typedef struct Function {
    struct Function *next;
    char *name;
    Node *body;
} Function;

static Function *functions = NULL;
static int call_depth = 0;

/* Whether exit, return, break or Ctrl+C cuts the current list short. */
static int is_stopping(void) {
    return should_exit || interrupted || should_return || loops_to_leave > 0;
}

/* ---------- redirection ---------- */

/* Expand file names. Returns 0, or -1 after printing an error. */
static int expand_redirects(const Node *node, Redirect **result) {
    if (node->redirect_count == 0) {
        *result = NULL;
        return 0;
    }
    *result = check_memory(calloc((size_t)node->redirect_count, sizeof(**result)));
    for (int i = 0; i < node->redirect_count; i++) {
        (*result)[i] = node->redirects[i];
        (*result)[i].path = NULL;
    }
    for (int i = 0; i < node->redirect_count; i++) {
        if (node->redirects[i].path != NULL) {
            (*result)[i].path = expand_value(node->redirects[i].path);
            if ((*result)[i].path == NULL) {
                return -1;
            }
        }
    }
    return 0;
}

static void free_redirects(Redirect *redirects, int count) {
    for (int i = 0; redirects != NULL && i < count; i++) {
        free(redirects[i].path);
    }
    free(redirects);
}

/* Point descriptors at the files a command names, from left to right. */
static int apply_redirects(const Redirect *redirects, int count) {
    for (int i = 0; i < count; i++) {
        int source = redirects[i].source;
        if (source == -1) {
            source = open(redirects[i].path, redirects[i].flags, 0666);
            if (source < 0) {
                return fail("shell", redirects[i].path);
            }
        }
        if (source != redirects[i].fd) {
            if (dup2(source, redirects[i].fd) < 0) {
                return fail("shell", "redirection");
            }
            if (redirects[i].source == -1) {
                close(source);
            }
        }
    }
    return 0;
}

static void save_descriptors(int saved[3]) {
    fflush(stdout);
    for (int fd = 0; fd < 3; fd++) {
        saved[fd] = fcntl(fd, F_DUPFD_CLOEXEC, 10);
    }
}

static void restore_descriptors(const int saved[3]) {
    fflush(stdout);
    for (int fd = 0; fd < 3; fd++) {
        if (saved[fd] >= 0) {
            dup2(saved[fd], fd);
            close(saved[fd]);
        }
    }
}

/* ---------- processes ---------- */

/* Turn this process into the program. Never returns. */
static void become(const Command *command) {
    for (int i = 0; i < command->assignments.count; i++) {
        putenv(command->assignments.items[i]);
    }
    if (apply_redirects(command->redirects, command->redirect_count) != 0) {
        _exit(1);
    }
    char **words = command->arguments.items;
    int count = command->arguments.count;
    if (count == 0) {
        _exit(0);
    }
    Builtin builtin = find_builtin(count, words, NULL);
    if (builtin != NULL) {
        int status = builtin(count, words);
        fflush(stdout);
        _exit(status);
    }
    execvp(words[0], words);
    int missing = errno == ENOENT;
    fprintf(stderr, "%s: %s\n", words[0], missing ? "command not found" : strerror(errno));
    _exit(missing ? 127 : 126);
}

/* Run part of the tree in a child process. Never returns. */
static void run_part(Node *node) {
    is_last_step = node->type == NODE_SIMPLE;
    int status = execute(node);
    fflush(stdout);
    _exit(status);
}

/*
 * Start every part at once, each reading what the previous one writes. The
 * single command, if there is one, has been expanded already.
 */
static int launch(Node *const *parts, int count, const Command *command, const char *text,
                  int background) {
    Job *job = new_job(text);
    int input = -1;
    int failed = 0;
    fflush(stdout);
    for (int i = 0; i < count; i++) {
        int ends[2] = {-1, -1};
        if (i < count - 1 && pipe(ends) != 0) {
            perror("pipe");
            failed = 1;
            break;
        }
        pid_t child = fork();
        if (child == 0) {
            enter_child(job, background);
            if (input != -1) {
                dup2(input, STDIN_FILENO);
                close(input);
            }
            if (ends[1] != -1) {
                dup2(ends[1], STDOUT_FILENO);
                close(ends[0]);
                close(ends[1]);
            }
            if (command != NULL) {
                become(command);
            }
            run_part(parts[i]);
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
        add_process(job, child);
    }
    if (input != -1) {
        close(input);
    }

    if (background) {
        leave_in_background(job);
        return failed;
    }
    int status = wait_for_job(job);
    return failed ? 1 : status;
}

char *capture_output(const char *text) {
    Buffer output = {0};
    int ends[2];
    if (pipe(ends) != 0) {
        perror("pipe");
        return take_text(&output);
    }
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        enter_child(NULL, 0);
        dup2(ends[1], STDOUT_FILENO);
        close(ends[0]);
        close(ends[1]);
        run_text(text);
        fflush(stdout);
        _exit(last_status);
    }
    close(ends[1]);

    char bytes[4096];
    ssize_t size;
    while ((size = read(ends[0], bytes, sizeof(bytes))) != 0) {
        if (size < 0 && errno != EINTR) {
            break;
        }
        for (ssize_t i = 0; i < size; i++) {
            if (bytes[i] != '\0') {
                append(&output, bytes[i]);
            }
        }
    }
    close(ends[0]);
    while (output.length > 0 && output.data[output.length - 1] == '\n') {
        output.data[--output.length] = '\0';
    }

    int status = 1 << 8;
    while (child > 0 && waitpid(child, &status, 0) < 0 && errno == EINTR) {
    }
    captured_status = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
    return take_text(&output);
}

/* ---------- functions ---------- */

static Function *find_function(const char *name) {
    Function *function = functions;
    while (function != NULL && strcmp(function->name, name) != 0) {
        function = function->next;
    }
    return function;
}

int is_function(const char *name) { return find_function(name) != NULL; }

void list_functions(List *names) {
    for (const Function *function = functions; function != NULL; function = function->next) {
        list_add(names, function->name);
    }
}

void free_functions(void) {
    while (functions != NULL) {
        Function *next = functions->next;
        free_node(functions->body);
        free(functions->name);
        free(functions);
        functions = next;
    }
}

static int define_function(const Node *node) {
    Function *function = find_function(node->name);
    if (function == NULL) {
        function = check_memory(calloc(1, sizeof(*function)));
        function->name = copy_text(node->name);
        function->next = functions;
        functions = function;
    }
    free_node(function->body);
    function->body = node->parts[0];
    function->body->users++;
    return 0;
}

static int call_function(const Function *function, const List *words) {
    if (call_depth == MAX_CALLS) {
        fprintf(stderr, "%s: too many nested calls\n", function->name);
        return 1;
    }
    List outer = arguments;
    arguments = (List){0};
    for (int i = 1; i < words->count; i++) {
        list_add(&arguments, words->items[i]);
    }
    Node *body = function->body; /* the function may replace itself */
    body->users++;
    int outer_loops = loop_depth;
    loop_depth = 0;
    call_depth++;
    int status = execute(body);
    call_depth--;
    loop_depth = outer_loops;
    should_return = 0;
    free_node(body);
    list_free(&arguments);
    arguments = outer;
    return status;
}

int cmd_return(int argc, char **argv) {
    should_return = 1;
    return argc > 1 ? atoi(argv[1]) & 0xff : last_status;
}

/* ---------- simple commands ---------- */

static void free_command(Command *command) {
    list_free(&command->arguments);
    list_free(&command->assignments);
    free_redirects(command->redirects, command->redirect_count);
}

/* Add NAME=value as it is, without splitting the value at spaces. */
static int expand_assignment(const char *word, List *result) {
    size_t length = name_length(word) + 1;
    char *value = expand_value(word + length);
    if (value == NULL) {
        return -1;
    }
    Buffer text = {0};
    char *name = copy_range(word, length);
    append_text(&text, name);
    append_text(&text, value);
    list_add(result, text.data);
    free(text.data);
    free(name);
    free(value);
    return 0;
}

static int expand_command(const Node *node, Command *command) {
    command->redirect_count = node->redirect_count;
    int i = 0;
    for (; i < node->word_count && is_assignment(node->words[i]); i++) {
        if (expand_assignment(node->words[i], &command->assignments) != 0) {
            return -1;
        }
    }
    int is_export = i < node->word_count && strcmp(node->words[i], "export") == 0;
    for (; i < node->word_count; i++) {
        int status = is_export && is_assignment(node->words[i])
                         ? expand_assignment(node->words[i], &command->arguments)
                         : expand_word(node->words[i], &command->arguments);
        if (status != 0) {
            return -1;
        }
    }
    return expand_redirects(node, &command->redirects);
}

static void assign(const char *assignment) {
    size_t length = name_length(assignment);
    char *name = copy_range(assignment, length);
    set_variable(name, assignment + length + 1);
    free(name);
}

/* Run a built-in or function in the shell itself, then undo its redirections and variables. */
static int run_in_shell(const Command *command, Builtin builtin) {
    int saved[3];
    save_descriptors(saved);

    const List *assignments = &command->assignments;
    char **old_values = check_memory(calloc((size_t)assignments->count + 1, sizeof(char *)));
    int *were_exported = check_memory(calloc((size_t)assignments->count + 1, sizeof(int)));
    for (int i = 0; i < assignments->count; i++) {
        char *name = copy_range(assignments->items[i], name_length(assignments->items[i]));
        const char *value = get_variable(name);
        old_values[i] = value != NULL ? copy_text(value) : NULL;
        were_exported[i] = is_exported(name);
        assign(assignments->items[i]);
        export_variable(name);
        free(name);
    }

    int status = apply_redirects(command->redirects, command->redirect_count);
    if (status == 0) {
        const List *words = &command->arguments;
        status = builtin != NULL ? builtin(words->count, words->items)
                                 : call_function(find_function(words->items[0]), words);
    }

    for (int i = assignments->count - 1; i >= 0; i--) {
        char *name = copy_range(assignments->items[i], name_length(assignments->items[i]));
        unset_variable(name);
        if (old_values[i] != NULL) {
            set_variable(name, old_values[i]);
            if (were_exported[i]) {
                export_variable(name);
            }
        }
        free(old_values[i]);
        free(name);
    }
    free(old_values);
    free(were_exported);
    restore_descriptors(saved);
    return status;
}

static int run_simple(const Node *node) {
    Command command = {0};
    int can_replace = is_last_step;
    is_last_step = 0;
    captured_status = 0;
    if (expand_command(node, &command) != 0) {
        free_command(&command);
        return 1;
    }

    int status;
    const List *words = &command.arguments;
    if (words->count == 0) {
        for (int i = 0; i < command.assignments.count; i++) {
            assign(command.assignments.items[i]);
        }
        int saved[3];
        save_descriptors(saved);
        status = apply_redirects(command.redirects, command.redirect_count);
        restore_descriptors(saved);
        status = status != 0 ? status : captured_status; /* as in x=$(false) */
    } else {
        int in_shell = 0;
        Builtin builtin = find_builtin(words->count, words->items, &in_shell);
        if (is_function(words->items[0])) {
            builtin = NULL;
            in_shell = 1;
        }
        if (in_shell) {
            status = run_in_shell(&command, builtin);
        } else if (can_replace) {
            become(&command);
            status = 127; /* never reached */
        } else {
            status = launch(NULL, 1, &command, words->items[0], 0);
        }
    }
    free_command(&command);
    return status;
}

/* ---------- the rest of the tree ---------- */

int cmd_break(int argc, char **argv) {
    if (loop_depth == 0) {
        fprintf(stderr, "%s: not in a loop\n", argv[0]);
        return 1;
    }
    int count = argc > 1 ? atoi(argv[1]) : 1;
    if (count < 1) {
        return usage("break|continue [LOOPS]");
    }
    loops_to_leave = count < loop_depth ? count : loop_depth;
    should_continue = strcmp(argv[0], "continue") == 0;
    return 0;
}

static int run_if(const Node *node) {
    for (int i = 0; i + 1 < node->part_count; i += 2) {
        int status = execute(node->parts[i]);
        if (is_stopping()) {
            return status;
        }
        if (status == 0) {
            return execute(node->parts[i + 1]);
        }
    }
    return node->part_count % 2 == 1 ? execute(node->parts[node->part_count - 1]) : 0;
}

/* Run a loop's body once. Returns 0 if the loop should end. */
static int run_body(Node *body, int *status) {
    *status = execute(body);
    if (loops_to_leave > 0) {
        loops_to_leave--;
        return loops_to_leave == 0 && should_continue;
    }
    return !is_stopping();
}

static int run_while(const Node *node) {
    int status = 0;
    loop_depth++;
    for (;;) {
        int condition = execute(node->parts[0]);
        if (is_stopping()) {
            /* A break in the condition leaves this loop too. */
            loops_to_leave -= loops_to_leave > 0;
            break;
        }
        if ((condition == 0) != (node->type == NODE_WHILE) || !run_body(node->parts[1], &status)) {
            break;
        }
    }
    loop_depth--;
    return status;
}

static int run_for(const Node *node) {
    List values = {0};
    int status = 0;
    for (int i = 0; i < node->word_count; i++) {
        if (expand_word(node->words[i], &values) != 0) {
            list_free(&values);
            return 1;
        }
    }
    loop_depth++;
    for (int i = 0; i < values.count; i++) {
        set_variable(node->name, values.items[i]);
        if (!run_body(node->parts[0], &status)) {
            break;
        }
    }
    loop_depth--;
    list_free(&values);
    return status;
}

static int run_pipeline(const Node *node) {
    int status;
    if (node->part_count == 1) {
        status = execute(node->parts[0]);
    } else {
        status = launch(node->parts, node->part_count, NULL, node->text, 0);
    }
    return node->negated ? status == 0 : status;
}

static int run_chain(Node *node) {
    if (node->background) {
        Node *first = node->parts[0];
        if (node->part_count == 1 && !first->negated) {
            return launch(first->parts, first->part_count, NULL, node->text, 1);
        }
        /* A chain runs in one child, which must not put itself in the background again. */
        node->background = 0;
        int status = launch(&node, 1, NULL, node->text, 1);
        node->background = 1;
        return status;
    }
    int status = last_status;
    for (int i = 0; i < node->part_count && !is_stopping(); i++) {
        Condition condition = node->parts[i]->condition;
        if (condition == ALWAYS || (condition == IF_OK) == (status == 0)) {
            status = execute(node->parts[i]);
        }
    }
    return status;
}

static int run_node(Node *node) {
    int status = 0;
    switch (node->type) {
    case NODE_LIST:
        for (int i = 0; i < node->part_count && !is_stopping(); i++) {
            status = execute(node->parts[i]);
        }
        return status;
    case NODE_CHAIN: return run_chain(node);
    case NODE_PIPELINE: return run_pipeline(node);
    case NODE_SIMPLE: return run_simple(node);
    case NODE_IF: return run_if(node);
    case NODE_WHILE:
    case NODE_UNTIL: return run_while(node);
    case NODE_FOR: return run_for(node);
    case NODE_GROUP: return execute(node->parts[0]);
    case NODE_SUBSHELL: return launch(node->parts, 1, NULL, "( ... )", 0);
    case NODE_FUNCTION: return define_function(node);
    }
    return status;
}

int execute(Node *node) {
    /* Simple commands handle their own redirections, and a function's belong to its calls. */
    if (node->redirect_count == 0 || node->type == NODE_SIMPLE) {
        last_status = run_node(node);
        return last_status;
    }
    Redirect *redirects = NULL;
    int saved[3];
    int status = 1;
    if (expand_redirects(node, &redirects) == 0) {
        save_descriptors(saved);
        status = apply_redirects(redirects, node->redirect_count);
        if (status == 0) {
            status = run_node(node);
        }
        restore_descriptors(saved);
    }
    free_redirects(redirects, node->redirect_count);
    last_status = status;
    return status;
}
