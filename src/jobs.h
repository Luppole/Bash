/*
 * Jobs: pipelines started by the shell. In an interactive shell each one gets
 * its own process group, so that Ctrl+C and Ctrl+Z reach only the job that is
 * using the terminal.
 */
#ifndef JOBS_H
#define JOBS_H

#include <sys/types.h>

typedef struct Job Job;

extern pid_t shell_pid;           /* $$ */
extern pid_t last_background_pid; /* $!, or 0 */

/* Take control of the terminal. */
void start_job_control(void);

/* Call in a new child process: forget the shell's jobs, and restore signals. */
void enter_child(Job *job, int background);

Job *new_job(const char *text);
void add_process(Job *job, pid_t pid);

/* Wait until the job ends or is stopped, and return its status. */
int wait_for_job(Job *job);
void leave_in_background(Job *job);

/* Note which background jobs have changed, and tell the user. */
void report_jobs(void);
void free_jobs(void);

int cmd_jobs(int argc, char **argv);
int cmd_fg(int argc, char **argv);
int cmd_bg(int argc, char **argv);
int cmd_wait(int argc, char **argv);
int cmd_kill(int argc, char **argv);

#endif
