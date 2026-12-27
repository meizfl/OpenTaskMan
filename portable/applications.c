#include "applications.h"

#include <stdlib.h>
#include <string.h>

bool applications_add(ApplicationList *list, const Application *application)
{
    if (list->count >= SIZE_MAX / sizeof(*list->items))
        return false;
    Application *items = realloc(list->items, (list->count + 1) * sizeof(*items));
    if (!items)
        return false;
    list->items = items;
    list->items[list->count++] = *application;
    return true;
}

void applications_free(ApplicationList *list)
{
    free(list->items);
    *list = (ApplicationList){0};
}

bool application_same(const Application *a, const Application *b)
{
    return a->id && a->id == b->id && a->pid == b->pid && a->backend == b->backend &&
           strcmp(a->key, b->key) == 0;
}
