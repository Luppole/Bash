#include "alias.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static List names = {0};
static List values = {0}; /* in the same order */

static int find(const char *name) {
    for (int i = 0; i < names.count; i++) {
        if (strcmp(names.items[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

static void remove_item(List *list, int index) {
    free(list->items[index]);
    memmove(list->items + index, list->items + index + 1,
            (size_t)(list->count - index) * sizeof(*list->items));
    list->count--;
}

const char *get_alias(const char *name) {
    int index = find(name);
    return index >= 0 ? values.items[index] : NULL;
}

void list_aliases(List *result) {
    for (int i = 0; i < names.count; i++) {
        list_add(result, names.items[i]);
    }
}

void free_aliases(void) {
    list_free(&names);
    list_free(&values);
}

int cmd_alias(int argc, char **argv) {
    if (argc == 1) {
        for (int i = 0; i < names.count; i++) {
            printf("%s='%s'\n", names.items[i], values.items[i]);
        }
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        size_t length = strcspn(argv[i], "=");
        char *name = copy_range(argv[i], length);
        if (argv[i][length] == '\0') {
            const char *value = get_alias(name);
            if (value != NULL) {
                printf("%s='%s'\n", name, value);
            } else {
                fprintf(stderr, "alias: %s: not found\n", name);
                status = 1;
            }
        } else if (length == 0 || strpbrk(name, " \t\n|&;<>()'\"\\$") != NULL) {
            fprintf(stderr, "alias: %s: not a valid name\n", argv[i]);
            status = 1;
        } else {
            int old = find(name);
            if (old >= 0) {
                remove_item(&names, old);
                remove_item(&values, old);
            }
            list_add(&names, name);
            list_add(&values, argv[i] + length + 1);
        }
        free(name);
    }
    return status;
}

int cmd_unalias(int argc, char **argv) {
    if (argc < 2) {
        return usage("unalias NAME...");
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        int index = find(argv[i]);
        if (index < 0) {
            fprintf(stderr, "unalias: %s: not found\n", argv[i]);
            status = 1;
        } else {
            remove_item(&names, index);
            remove_item(&values, index);
        }
    }
    return status;
}
