/* Short names for longer commands. */
#ifndef ALIAS_H
#define ALIAS_H

#include "util.h"

/* The text an alias stands for, or NULL. */
const char *get_alias(const char *name);
void list_aliases(List *names);
void free_aliases(void);

int cmd_alias(int argc, char **argv);
int cmd_unalias(int argc, char **argv);

#endif
