#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *check_memory(void *memory) {
    if (memory == NULL) {
        perror("shell");
        exit(1);
    }
    return memory;
}

char *copy_text(const char *text) { return check_memory(strdup(text)); }

char *copy_range(const char *start, size_t length) { return check_memory(strndup(start, length)); }

void append(Buffer *buffer, char c) {
    if (buffer->length + 1 >= buffer->capacity) {
        buffer->capacity = buffer->capacity ? buffer->capacity * 2 : 32;
        buffer->data = check_memory(realloc(buffer->data, buffer->capacity));
    }
    buffer->data[buffer->length++] = c;
    buffer->data[buffer->length] = '\0';
}

void append_text(Buffer *buffer, const char *text) {
    while (*text != '\0') {
        append(buffer, *text++);
    }
}

char *take_text(Buffer *buffer) {
    char *text = buffer->data != NULL ? buffer->data : copy_text("");
    *buffer = (Buffer){0};
    return text;
}

void list_add(List *list, const char *text) {
    if (list->count + 1 >= list->capacity) {
        list->capacity = list->capacity ? list->capacity * 2 : 8;
        list->items =
            check_memory(realloc(list->items, (size_t)list->capacity * sizeof(*list->items)));
    }
    list->items[list->count++] = copy_text(text);
    list->items[list->count] = NULL;
}

static int compare_text(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

void list_sort(List *list) {
    if (list->count == 0) {
        return;
    }
    qsort(list->items, (size_t)list->count, sizeof(*list->items), compare_text);
    int kept = 1;
    for (int i = 1; i < list->count; i++) {
        if (strcmp(list->items[i], list->items[kept - 1]) == 0) {
            free(list->items[i]);
        } else {
            list->items[kept++] = list->items[i];
        }
    }
    list->count = kept;
    list->items[kept] = NULL;
}

void list_free(List *list) {
    for (int i = 0; i < list->count; i++) {
        free(list->items[i]);
    }
    free(list->items);
    *list = (List){0};
}

int fail(const char *command, const char *subject) {
    fprintf(stderr, "%s: %s: %s\n", command, subject, strerror(errno));
    return 1;
}

int usage(const char *text) {
    fprintf(stderr, "usage: %s\n", text);
    return 2;
}

size_t name_length(const char *text) {
    size_t length = 0;
    if (isalpha((unsigned char)*text) || *text == '_') {
        while (isalnum((unsigned char)text[length]) || text[length] == '_') {
            length++;
        }
    }
    return length;
}

int is_assignment(const char *text) {
    size_t length = name_length(text);
    return length > 0 && text[length] == '=';
}
