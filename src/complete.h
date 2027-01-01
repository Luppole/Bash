#ifndef COMPLETE_H
#define COMPLETE_H

#include <stddef.h>

#include "util.h"

/*
 * Find what the word before the cursor could become. Each match replaces the
 * text from start to the cursor, with special characters escaped. Directories
 * end with '/'.
 */
void find_completions(const char *line, size_t cursor, size_t *start, List *matches);

#endif
