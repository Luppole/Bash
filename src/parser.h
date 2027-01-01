/*
 * Turns text into a tree of commands. Words keep their quotes and variables,
 * because those are only replaced when a command runs.
 */
#ifndef PARSER_H
#define PARSER_H

#include <stddef.h>

typedef enum {
    NODE_LIST,     /* chains, run one after another */
    NODE_CHAIN,    /* pipelines joined by && and || */
    NODE_PIPELINE, /* commands joined by | */
    NODE_SIMPLE,   /* words: a program or built-in and its arguments */
    NODE_IF,       /* condition, body, condition, body... and maybe an else body */
    NODE_WHILE,    /* condition, body */
    NODE_UNTIL,    /* condition, body */
    NODE_FOR,      /* name, words and a body */
    NODE_GROUP,    /* { list; } */
    NODE_SUBSHELL, /* ( list ) */
    NODE_FUNCTION, /* name and a body */
} NodeType;

/* When a pipeline in a chain runs, based on the status before it. */
typedef enum { ALWAYS, IF_OK, IF_FAILED } Condition;

typedef struct {
    int fd;     /* the descriptor being redirected */
    int source; /* copy this descriptor, or -1 to open path */
    int flags;
    char *path;
} Redirect;

typedef struct Node {
    NodeType type;
    int users;           /* the tree, and functions that outlive it */
    Condition condition; /* for pipelines in a chain */
    int negated;         /* for pipelines starting with ! */
    int background;      /* for chains ending with & */
    char *name;
    char *text; /* the source of a pipeline or chain, shown by jobs */
    char **words;
    int word_count;
    Redirect *redirects;
    int redirect_count;
    struct Node **parts;
    int part_count;
} Node;

typedef enum {
    PARSED,
    INCOMPLETE, /* valid so far, but more lines are needed */
    INVALID,
} ParseResult;

/*
 * Parse whole lines, each ending with '\n'. Unless the result is PARSED, tree
 * is NULL and message says what's wrong, or what's missing.
 */
ParseResult parse(const char *text, Node **tree, char *message, size_t message_size);

void free_node(Node *node);

/* Skip the quoted text or $(...) at the start of the text, or return NULL if it never ends. */
const char *skip_single_quotes(const char *text);
const char *skip_double_quotes(const char *text);
const char *skip_dollar(const char *text);

#endif
