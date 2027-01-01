#include "prompt.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "shell.h"
#include "util.h"
#include "variables.h"

/* Names can hold control characters, which could confuse the terminal. */
static void append_visible(Buffer *buffer, const char *text) {
    for (; *text != '\0'; text++) {
        append(buffer, iscntrl((unsigned char)*text) ? '?' : *text);
    }
}

/* Read the branch from the .git of this directory or a parent, without running git. */
static void append_branch(Buffer *buffer, const char *path) {
    char directory[PATH_MAX];
    snprintf(directory, sizeof(directory), "%s", path);
    for (;;) {
        char name[PATH_MAX + 16];
        snprintf(name, sizeof(name), "%s/.git/HEAD", directory);
        FILE *file = fopen(name, "re");
        if (file != NULL) {
            char line[256] = "";
            const char *prefix = "ref: refs/heads/";
            if (fgets(line, sizeof(line), file) != NULL) {
                line[strcspn(line, "\n")] = '\0';
                append_text(buffer, " \033[33m(");
                if (strncmp(line, prefix, strlen(prefix)) == 0) {
                    append_visible(buffer, line + strlen(prefix));
                } else {
                    line[7] = '\0'; /* not on a branch, so show the commit */
                    append_visible(buffer, line);
                }
                append_text(buffer, ")\033[0m");
            }
            fclose(file);
            return;
        }
        char *slash = strrchr(directory, '/');
        if (slash == NULL || directory[0] == '\0') {
            return;
        }
        *slash = '\0';
    }
}

char *build_prompt(void) {
    Buffer prompt = {0};
    char path[PATH_MAX];
    const char *user = get_variable("USER");
    if (getcwd(path, sizeof(path)) == NULL) {
        strcpy(path, "?");
    }

    append_text(&prompt, "\033[1;32m");
    append_visible(&prompt, user != NULL ? user : "user");
    append_text(&prompt, "\033[0m:\033[1;34m");
    const char *home = get_variable("HOME");
    size_t length = home != NULL ? strlen(home) : 0;
    if (length > 1 && strncmp(path, home, length) == 0 &&
        (path[length] == '/' || path[length] == '\0')) {
        append(&prompt, '~');
        append_visible(&prompt, path + length);
    } else {
        append_visible(&prompt, path);
    }
    append_text(&prompt, "\033[0m");
    append_branch(&prompt, path);
    append_text(&prompt, last_status == 0 ? "$ " : "\033[31m$\033[0m ");
    return take_text(&prompt);
}
