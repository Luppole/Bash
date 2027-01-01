#include "history.h"

#include <stdlib.h>
#include <string.h>

#include "shell.h"
#include "util.h"

#define MAX_HISTORY 1000

static char *lines[MAX_HISTORY];
static int count = 0;

int history_count(void) { return count; }

const char *history_line(int index) { return lines[index]; }

/* Remember a line, dropping the oldest one when the list is full. */
static int remember(const char *line) {
    if (*line == '\0' || (interactive && *line == ' ') ||
        (interactive && count > 0 && strcmp(lines[count - 1], line) == 0)) {
        return 0;
    }
    if (count == MAX_HISTORY) {
        free(lines[0]);
        memmove(lines, lines + 1, (MAX_HISTORY - 1) * sizeof(*lines));
        count--;
    }
    lines[count++] = copy_text(line);
    return 1;
}

void add_history(const char *line) { remember(line); }

void forget_history(void) {
    while (count > 0) {
        free(lines[--count]);
    }
}

void clear_history(void) {
    while (count > 0) {
        free(lines[--count]);
    }
}
