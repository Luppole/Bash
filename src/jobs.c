#include "jobs.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include "shell.h"
#include "util.h"

typedef enum { RUNNING, STOPPED, DONE } State;

typedef struct {
    pid_t pid;
    State state;
    int wait_status;
} Process;

struct Job {
    struct Job *next;
    int id;
    pid_t group; /* the first process, which the group is named after */
    char *text;
    Process *processes;
    int process_count;
    int is_reported; /* the user knows that it stopped */
};

pid_t shell_pid = 0;
static Job *jobs = NULL; /* oldest first */
static int has_control = 0;
static struct termios terminal; /* how the shell likes it */

static const int terminal_signals[] = {SIGINT, SIGQUIT, SIGTSTP, SIGTTIN, SIGTTOU};
#define SIGNAL_COUNT (sizeof(terminal_signals) / sizeof(*terminal_signals))

static void handle_interrupt(int signal_number) {
    (void)signal_number;
    interrupted = 1;
}

void start_job_control(void) {
    for (size_t i = 0; i < SIGNAL_COUNT; i++) {
        signal(terminal_signals[i], SIG_IGN);
    }
    /* Without SA_RESTART, so that Ctrl+C also ends a wait for input. */
    struct sigaction action = {.sa_handler = handle_interrupt};
    sigaction(SIGINT, &action, NULL);

    setpgid(0, 0); /* fails if the shell leads the session, which is fine */
    has_control =
        tcsetpgrp(STDIN_FILENO, getpgrp()) == 0 && tcgetattr(STDIN_FILENO, &terminal) == 0;
}

static void free_job(Job *job) {
    free(job->processes);
    free(job->text);
    free(job);
}

static void remove_job(Job *job) {
    Job **link = &jobs;
    while (*link != job) {
        link = &(*link)->next;
    }
    *link = job->next;
    free_job(job);
}

void free_jobs(void) {
    while (jobs != NULL) {
        remove_job(jobs);
    }
}

Job *new_job(const char *text) {
    Job *job = check_memory(calloc(1, sizeof(*job)));
    job->text = copy_text(text);
    job->id = 1;
    Job **link = &jobs;
    while (*link != NULL) {
        job->id = (*link)->id + 1;
        link = &(*link)->next;
    }
    *link = job;
    return job;
}

/* Both the shell and the child call this, because either could run first. */
static void join_group(Job *job, pid_t pid, int background) {
    if (has_control) {
        setpgid(pid, job->group != 0 ? job->group : pid);
        if (!background) {
            tcsetpgrp(STDIN_FILENO, job->group != 0 ? job->group : pid);
        }
    }
}

void add_process(Job *job, pid_t pid) {
    job->processes = check_memory(
        realloc(job->processes, (size_t)(job->process_count + 1) * sizeof(*job->processes)));
    job->processes[job->process_count++] = (Process){.pid = pid, .state = RUNNING};
    join_group(job, pid, 1);
    if (job->group == 0) {
        job->group = pid;
    }
}

void enter_child(Job *job, int background) {
    if (job != NULL) {
        join_group(job, getpid(), background);
    }
    if (background && !has_control) {
        /* It shares the shell's group, so keep it away from Ctrl+C and the input. */
        int nothing = open("/dev/null", O_RDONLY);
        if (nothing >= 0) {
            dup2(nothing, STDIN_FILENO);
            close(nothing);
        }
    }
    if (interactive) {
        for (size_t i = 0; i < SIGNAL_COUNT; i++) {
            signal(terminal_signals[i], SIG_DFL);
        }
    }
    if (background && !has_control) {
        signal(SIGINT, SIG_IGN);
        signal(SIGQUIT, SIG_IGN);
    }
    has_control = 0;
    interactive = 0;
    free_jobs();
}

static void note_change(Job *job, Process *process, int wait_status) {
    if (WIFSTOPPED(wait_status)) {
        process->state = STOPPED;
    } else if (WIFCONTINUED(wait_status)) {
        process->state = RUNNING;
        job->is_reported = 0;
    } else {
        process->state = DONE;
        process->wait_status = wait_status;
    }
}

/* A job is done when all of it is, and stopped when none of it runs. */
static State job_state(const Job *job) {
    State state = DONE;
    for (int i = 0; i < job->process_count; i++) {
        if (job->processes[i].state == RUNNING) {
            return RUNNING;
        }
        if (job->processes[i].state == STOPPED) {
            state = STOPPED;
        }
    }
    return state;
}

static int exit_status(const Job *job) {
    if (job->process_count == 0) {
        return 1;
    }
    int wait_status = job->processes[job->process_count - 1].wait_status;
    return WIFSIGNALED(wait_status) ? 128 + WTERMSIG(wait_status) : WEXITSTATUS(wait_status);
}

static void print_job(const Job *job, FILE *file) {
    static const char *const names[] = {"Running", "Stopped", "Done"};
    fprintf(file, "[%d] %-8s %s\n", job->id, names[job_state(job)], job->text);
}

/* Wait for each process. Returns early if the job stops, or if Ctrl+C may end the wait. */
static void wait_for_processes(Job *job, int can_interrupt) {
    for (int i = 0; i < job->process_count; i++) {
        Process *process = &job->processes[i];
        while (process->state == RUNNING) {
            int wait_status = 0;
            if (waitpid(process->pid, &wait_status, has_control ? WUNTRACED : 0) >= 0) {
                note_change(job, process, wait_status);
            } else if (errno != EINTR) {
                process->state = DONE;
            } else if (can_interrupt && interrupted) {
                return;
            }
        }
        if (process->state == STOPPED) {
            return;
        }
    }
}

int wait_for_job(Job *job) {
    wait_for_processes(job, 0);
    if (has_control) {
        tcsetpgrp(STDIN_FILENO, getpgrp());
    }

    if (job_state(job) != DONE) {
        for (int i = 0; i < job->process_count; i++) {
            if (job->processes[i].state == RUNNING) {
                job->processes[i].state = STOPPED; /* the whole group got the signal */
            }
        }
        tcsetattr(STDIN_FILENO, TCSADRAIN, &terminal);
        job->is_reported = 1;
        fprintf(stderr, "\n");
        print_job(job, stderr);
        return 128 + SIGTSTP;
    }

    int status = exit_status(job);
    if (has_control && status > 128 && job->process_count > 0 &&
        WIFSIGNALED(job->processes[job->process_count - 1].wait_status)) {
        int signal_number = status - 128;
        tcsetattr(STDIN_FILENO, TCSADRAIN, &terminal); /* it had no chance to tidy up */
        if (signal_number == SIGINT) {
            interrupted = 1; /* also leave any loop the command was in */
        } else if (signal_number != SIGPIPE) {
            fprintf(stderr, "%s\n", strsignal(signal_number));
        }
    }
    remove_job(job);
    return status;
}

static void update_jobs(void) {
    for (Job *job = jobs; job != NULL; job = job->next) {
        for (int i = 0; i < job->process_count; i++) {
            Process *process = &job->processes[i];
            int wait_status;
            while (process->state != DONE &&
                   waitpid(process->pid, &wait_status, WNOHANG | WUNTRACED | WCONTINUED) > 0) {
                note_change(job, process, wait_status);
            }
        }
    }
}

void report_jobs(void) {
    update_jobs();
    Job *next;
    for (Job *job = jobs; job != NULL; job = next) {
        next = job->next;
        State state = job_state(job);
        if (state == DONE || (state == STOPPED && !job->is_reported)) {
            print_job(job, stderr);
            job->is_reported = 1;
        }
        if (state == DONE) {
            remove_job(job);
        }
    }
}

/* ---------- built-in commands ---------- */

/* Find a job by %1 or 1, or the newest one if there's no argument. */
static Job *find_job(const char *command, const char *name) {
    if (name == NULL) {
        Job *job = jobs;
        while (job != NULL && job->next != NULL) {
            job = job->next;
        }
        if (job == NULL) {
            fprintf(stderr, "%s: no jobs\n", command);
        }
        return job;
    }
    const char *number = name + (*name == '%');
    for (Job *job = jobs; job != NULL; job = job->next) {
        if (job->id == atoi(number)) {
            return job;
        }
    }
    fprintf(stderr, "%s: %s: no such job\n", command, name);
    return NULL;
}

int cmd_jobs(int argc, char **argv) {
    (void)argc;
    (void)argv;
    update_jobs();
    Job *next;
    for (Job *job = jobs; job != NULL; job = next) {
        next = job->next;
        print_job(job, stdout);
        if (job_state(job) == DONE && interactive) {
            remove_job(job);
        }
    }
    return 0;
}

/* Let a stopped job go on, and return it. */
static Job *resume(const char *command, const char *name) {
    if (!has_control) {
        fprintf(stderr, "%s: only works in an interactive shell\n", command);
        return NULL;
    }
    update_jobs();
    Job *job = find_job(command, name);
    if (job == NULL) {
        return NULL;
    }
    for (int i = 0; i < job->process_count; i++) {
        if (job->processes[i].state == STOPPED) {
            job->processes[i].state = RUNNING;
        }
    }
    job->is_reported = 0;
    return job;
}

int cmd_fg(int argc, char **argv) {
    Job *job = resume("fg", argc > 1 ? argv[1] : NULL);
    if (job == NULL) {
        return 1;
    }
    printf("%s\n", job->text);
    fflush(stdout);
    tcsetpgrp(STDIN_FILENO, job->group);
    kill(-job->group, SIGCONT);
    return wait_for_job(job);
}

int cmd_bg(int argc, char **argv) {
    Job *job = resume("bg", argc > 1 ? argv[1] : NULL);
    if (job == NULL) {
        return 1;
    }
    kill(-job->group, SIGCONT);
    print_job(job, stdout);
    return 0;
}
