#include "history.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "shell.h"
#include "util.h"

#define MAX_HISTORY 1000

static char *lines[MAX_HISTORY];
static int count = 0;
static char *file_path = NULL;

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

/* Open the file so that only its owner can read it. */
static FILE *open_private(const char *path, int flags) {
    int file = open(path, O_WRONLY | O_CREAT | O_CLOEXEC | flags, 0600);
    return file >= 0 ? fdopen(file, "w") : NULL;
}

/* Replace the file in one step, so that it's never left half written. */
static void rewrite_file(void) {
    Buffer name = {0};
    append_text(&name, file_path);
    append_text(&name, ".new");
    FILE *file = open_private(name.data, O_TRUNC);
    if (file != NULL) {
        for (int i = 0; i < count; i++) {
            fprintf(file, "%s\n", lines[i]);
        }
        if (fclose(file) != 0 || rename(name.data, file_path) != 0) {
            unlink(name.data);
        }
    }
    free(name.data);
}

void open_history(const char *path) {
    int total = 0;
    FILE *file = fopen(path, "re");
    if (file != NULL) {
        char *line = NULL;
        size_t capacity = 0;
        while (getline(&line, &capacity, file) >= 0) {
            line[strcspn(line, "\n")] = '\0';
            remember(line);
            total++;
        }
        free(line);
        fclose(file);
    }
    file_path = copy_text(path);
    if (total > 2 * MAX_HISTORY) {
        rewrite_file();
    }
}

void add_history(const char *line) {
    if (!remember(line) || file_path == NULL) {
        return;
    }
    FILE *file = open_private(file_path, O_APPEND);
    if (file != NULL) {
        fprintf(file, "%s\n", line);
        fclose(file);
    }
}

void forget_history(void) {
    while (count > 0) {
        free(lines[--count]);
    }
    free(file_path);
    file_path = NULL;
}

void clear_history(void) {
    while (count > 0) {
        free(lines[--count]);
    }
    if (file_path != NULL) {
        rewrite_file();
    }
}
