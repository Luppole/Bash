/* The commands that are part of the shell. */
#ifndef BUILTINS_H
#define BUILTINS_H

#include "util.h"

typedef int (*Builtin)(int argc, char **argv);

/*
 * Find the built-in for a command, or NULL if it should run as a program.
 * in_shell, which may be NULL, says if it has to run in the shell itself.
 */
Builtin find_builtin(int argc, char **argv, int *in_shell);

/* Add the names of all built-ins, for completion. */
void list_builtins(List *names);

/* In files.c */
int cmd_cat(int argc, char **argv);
int cmd_file(int argc, char **argv);
int cmd_ls(int argc, char **argv);
int cmd_mkdir(int argc, char **argv);
int cmd_rm(int argc, char **argv);
int cmd_touch(int argc, char **argv);

#endif
