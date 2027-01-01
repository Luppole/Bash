/* Variables, and the arguments of the running script or function. */
#ifndef VARIABLES_H
#define VARIABLES_H

#include "util.h"

/* The value, or NULL if it isn't set. */
const char *get_variable(const char *name);

/* Set a variable. One that programs can already see stays visible to them. */
void set_variable(const char *name, const char *value);

/* Make a variable visible to programs. */
void export_variable(const char *name);
int is_exported(const char *name);
void unset_variable(const char *name);
void free_variables(void);

extern List arguments;          /* $1, $2 and so on */
extern const char *script_name; /* $0 */

#endif
