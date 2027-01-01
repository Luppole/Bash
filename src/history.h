/* The lines that were entered, oldest first. */
#ifndef HISTORY_H
#define HISTORY_H

/* Load earlier lines from a file, and add new ones to it from now on. */
void open_history(const char *path);

/* Skips repeated lines, and in an interactive shell those starting with a space. */
void add_history(const char *line);
int history_count(void);
const char *history_line(int index);
void clear_history(void); /* also in the file */

/* Free the memory, and leave the file alone. */
void forget_history(void);

#endif
