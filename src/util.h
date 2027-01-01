/* Small helpers: growing strings and lists, and error messages. */
#ifndef UTIL_H
#define UTIL_H

#include <stddef.h>

typedef struct {
    char *data; /* NULL while empty, otherwise ends with '\0' */
    size_t length;
    size_t capacity;
} Buffer;

/* Owns its strings. items ends with NULL once it has any. */
typedef struct {
    char **items;
    int count;
    int capacity;
} List;

/* Stop the shell if an allocation failed, or else return the memory. */
void *check_memory(void *memory);
char *copy_text(const char *text);
char *copy_range(const char *start, size_t length);

void append(Buffer *buffer, char c);
void append_text(Buffer *buffer, const char *text);

/* Hand the text to the caller, as an empty string if there is none. */
char *take_text(Buffer *buffer);

void list_add(List *list, const char *text);
void list_sort(List *list); /* also drops duplicates */
void list_free(List *list);

/* Print "command: subject: reason" from errno and return status 1. */
int fail(const char *command, const char *subject);

/* Print how to use a command and return status 2. */
int usage(const char *text);

/* The length of the variable name at the start of the text, or 0. */
size_t name_length(const char *text);

/* Whether the text starts with NAME=. */
int is_assignment(const char *text);

#endif
