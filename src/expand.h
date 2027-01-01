/* Turns the words of a command into arguments: variables, wildcards, quotes. */
#ifndef EXPAND_H
#define EXPAND_H

#include "util.h"

/*
 * Add the arguments a word stands for. Outside quotes, variables split at
 * spaces and wildcards match files. Returns 0, or -1 after printing an error.
 */
int expand_word(const char *word, List *result);

/* Expand a word that is always a single value, or return NULL after an error. */
char *expand_value(const char *word);

/* Run commands and return what they print, without the newlines at its end. */
char *capture_output(const char *text);

/* Calculate $((text)). Returns 0, or -1 after printing an error. */
int calculate(const char *text, long long *result);

#endif
