/* Whole-number arithmetic for $((...)). */
#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "expand.h"
#include "variables.h"

#define MAX_DEPTH 200

typedef struct {
    const char *text;
    int depth;
    const char *error;
} Formula;

/* Longer operators come first, so that "<=" isn't read as "<". */
static const struct {
    const char *text;
    int priority;
} operators[] = {
    {"||", 1}, {"&&", 2}, {"==", 6}, {"!=", 6}, {"<=", 7}, {">=", 7},
    {"<<", 8}, {">>", 8}, {"|", 3},  {"^", 4},  {"&", 5},  {"<", 7},
    {">", 7},  {"+", 9},  {"-", 9},  {"*", 10}, {"/", 10}, {"%", 10},
};

static long long read_expression(Formula *formula, int lowest_priority);

static void skip_space(Formula *formula) {
    while (isspace((unsigned char)*formula->text)) {
        formula->text++;
    }
}

static long long read_value(Formula *formula) {
    if (formula->error != NULL || ++formula->depth > MAX_DEPTH) {
        formula->error = formula->error != NULL ? formula->error : "nested too deeply";
        return 0;
    }
    skip_space(formula);
    long long value = 0;
    char c = *formula->text;
    size_t length = name_length(formula->text);
    if (c == '(') {
        formula->text++;
        value = read_expression(formula, 1);
        skip_space(formula);
        if (*formula->text == ')') {
            formula->text++;
        } else if (formula->error == NULL) {
            formula->error = "missing closing )";
        }
    } else if (c != '\0' && strchr("-+!~", c) != NULL) {
        formula->text++;
        value = read_value(formula);
        /* Unsigned, because going past the limits is undefined otherwise. */
        value = c == '-'   ? (long long)(0ULL - (unsigned long long)value)
                : c == '!' ? !value
                : c == '~' ? ~value
                           : value;
    } else if (length > 0) {
        char *name = copy_range(formula->text, length);
        const char *text = get_variable(name);
        value = text != NULL ? strtoll(text, NULL, 0) : 0;
        free(name);
        formula->text += length;
    } else if (isdigit((unsigned char)c)) {
        char *end;
        value = strtoll(formula->text, &end, 0);
        formula->text = end;
    } else {
        formula->error = "expected a number";
    }
    formula->depth--;
    return value;
}

static long long apply(Formula *formula, const char *operator, long long a, long long b) {
    unsigned long long x = (unsigned long long)a;
    unsigned long long y = (unsigned long long)b;
    switch (operator[0]) {
    case '+': return (long long)(x + y);
    case '-': return (long long)(x - y);
    case '*': return (long long)(x * y);
    case '/':
    case '%':
        if (b == 0) {
            formula->error = "division by zero";
            return 0;
        }
        if (b == -1) { /* the smallest number has no positive twin */
            return operator[0] == '/' ? (long long)(0ULL - x) : 0;
        }
        return operator[0] == '/' ? a / b : a % b;
    case '=': return a == b;
    case '!': return a != b;
    case '^': return a ^ b;
    case '|': return operator[1] == '|' ? a || b : a | b;
    case '&': return operator[1] == '&' ? a && b : a & b;
    case '<':
        return operator[1] == '<' ? (long long)(x << (y & 63)) : operator[1] == '=' ? a <= b : a<b;
    default: return operator[1] == '>' ? a >> (y & 63) : operator[1] == '=' ? a >= b : a> b;
    }
}

static long long read_expression(Formula *formula, int lowest_priority) {
    long long value = read_value(formula);
    while (formula->error == NULL) {
        skip_space(formula);
        size_t i = 0;
        size_t count = sizeof(operators) / sizeof(*operators);
        while (i < count &&
               strncmp(formula->text, operators[i].text, strlen(operators[i].text)) != 0) {
            i++;
        }
        if (i == count || operators[i].priority < lowest_priority) {
            break;
        }
        formula->text += strlen(operators[i].text);
        long long right = read_expression(formula, operators[i].priority + 1);
        if (formula->error == NULL) {
            value = apply(formula, operators[i].text, value, right);
        }
    }
    return value;
}

int calculate(const char *text, long long *result) {
    Formula formula = {.text = text};
    *result = read_expression(&formula, 1);
    skip_space(&formula);
    if (formula.error == NULL && *formula.text != '\0') {
        formula.error = "expected an operator";
    }
    if (formula.error != NULL) {
        fprintf(stderr, "shell: %s: %s\n", text, formula.error);
        return -1;
    }
    return 0;
}
