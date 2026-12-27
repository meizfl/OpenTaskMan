#include "process.h"

#include <stdlib.h>

bool snapshot_add(Snapshot *snapshot, Process process)
{
    if (snapshot->count == snapshot->capacity) {
        if (snapshot->capacity > SIZE_MAX / sizeof(Process) / 2)
            return false;
        size_t capacity = snapshot->capacity ? snapshot->capacity * 2 : 128;
        Process *items = realloc(snapshot->items, capacity * sizeof(*items));
        if (!items)
            return false;
        snapshot->items = items;
        snapshot->capacity = capacity;
    }
    snapshot->items[snapshot->count++] = process;
    return true;
}

void snapshot_free(Snapshot *snapshot)
{
    free(snapshot->items);
    *snapshot = (Snapshot){0};
}
