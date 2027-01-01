#include "variables.h"

#include <stdlib.h>
#include <string.h>

/* Exported variables live in the environment. This list holds the others. */
typedef struct Variable {
    struct Variable *next;
    char *name;
    char *value;
} Variable;

static Variable *variables = NULL;
List arguments = {0};
const char *script_name = "shell";

static Variable **find(const char *name) {
    Variable **link = &variables;
    while (*link != NULL && strcmp((*link)->name, name) != 0) {
        link = &(*link)->next;
    }
    return link;
}

static void remove_at(Variable **link) {
    Variable *variable = *link;
    if (variable != NULL) {
        *link = variable->next;
        free(variable->name);
        free(variable->value);
        free(variable);
    }
}

const char *get_variable(const char *name) {
    const Variable *variable = *find(name);
    return variable != NULL ? variable->value : getenv(name);
}

void set_variable(const char *name, const char *value) {
    if (is_exported(name)) {
        setenv(name, value, 1);
        return;
    }
    Variable **link = find(name);
    if (*link == NULL) {
        *link = check_memory(calloc(1, sizeof(**link)));
        (*link)->name = copy_text(name);
    }
    char *copy = copy_text(value); /* the value may be the old one */
    free((*link)->value);
    (*link)->value = copy;
}

void export_variable(const char *name) {
    Variable **link = find(name);
    if (*link != NULL) {
        setenv(name, (*link)->value, 1);
        remove_at(link);
    }
}

int is_exported(const char *name) { return getenv(name) != NULL; }

void unset_variable(const char *name) {
    remove_at(find(name));
    unsetenv(name);
}

void free_variables(void) {
    while (variables != NULL) {
        remove_at(&variables);
    }
    list_free(&arguments);
}
