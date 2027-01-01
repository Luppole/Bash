/* Runs the tree that the parser builds. */
#ifndef EXECUTE_H
#define EXECUTE_H

#include "parser.h"
#include "util.h"

/* Run a node, set last_status, and return it. */
int execute(Node *node);

/* Add the names of all functions, for completion. */
void list_functions(List *names);
int is_function(const char *name);
void free_functions(void);

int cmd_break(int argc, char **argv); /* also continue */
int cmd_return(int argc, char **argv);

#endif
