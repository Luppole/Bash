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
    append_visible(&prompt, path);
    append_text(&prompt, "\033[0m");
    append_text(&prompt, "$ ");
    return take_text(&prompt);
}
