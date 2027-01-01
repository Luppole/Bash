/* The lines that were entered, oldest first. */
#ifndef HISTORY_H
#define HISTORY_H

/* Skips repeated lines, and in an interactive shell those starting with a space. */
void add_history(const char *line);
int history_count(void);
const char *history_line(int index);
void clear_history(void);

/* Free the memory, and leave the file alone. */
void forget_history(void);

#endif
