/* State and entry points shared by the whole shell. */
#ifndef SHELL_H
#define SHELL_H

#include <signal.h>
#include <stdio.h>

#define SHELL_VERSION "2.0.0"

extern int last_status;                   /* $? */
extern int should_exit;                   /* set by exit */
extern int should_return;                 /* set by return, until the function ends */
extern int interactive;                   /* a person is typing the commands */
extern volatile sig_atomic_t interrupted; /* Ctrl+C was pressed */

/* Read commands from a file and run them until it ends. */
void run_stream(FILE *file, int show_prompt);

/* Run commands held in a string. */
void run_text(const char *text);

#endif
