#ifndef OPENTASKMAN_WINDOW_LAYOUT_H
#define OPENTASKMAN_WINDOW_LAYOUT_H

#include "applications.h"

typedef struct {
    uint32_t x, y, width, height;
} WindowRect;

/* The caller provides a validated work area and an index below count. */
static inline WindowRect window_layout_rect(WindowRect area, size_t index, size_t count,
                                            WindowArrangement layout)
{
    WindowRect rect = area;
    if (layout == APPLICATION_TILE_HORIZONTAL) {
        const uint32_t top = (uint64_t)area.height * index / count;
        rect.y += top;
        rect.height = (uint64_t)area.height * (index + 1) / count - top;
    } else if (layout == APPLICATION_TILE_VERTICAL) {
        const uint32_t left = (uint64_t)area.width * index / count;
        rect.x += left;
        rect.width = (uint64_t)area.width * (index + 1) / count - left;
    } else if (count > 1) {
        rect.width = area.width - area.width / 4;
        rect.height = area.height - area.height / 4;
        rect.x += (uint64_t)(area.width - rect.width) * index / (count - 1);
        rect.y += (uint64_t)(area.height - rect.height) * index / (count - 1);
    }
    return rect;
}

#endif
