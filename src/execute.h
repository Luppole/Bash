/* Runs the tree that the parser builds. */
#ifndef EXECUTE_H
#define EXECUTE_H

#include "parser.h"
#include "util.h"

/* Run a node, set last_status, and return it. */
int execute(Node *node);

int cmd_break(int argc, char **argv); /* also continue */

#endif
