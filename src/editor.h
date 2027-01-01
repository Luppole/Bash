/* Reads a line from the terminal with arrow keys, history and completion. */
#ifndef EDITOR_H
#define EDITOR_H

/*
 * Let the user edit a line, and return it without its newline. Returns NULL
 * with errno set to EINTR after Ctrl+C, and to 0 after Ctrl+D or at the end.
 */
char *edit_line(const char *prompt);

/* Whether the terminal can move its cursor. */
int can_edit(void);

#endif
