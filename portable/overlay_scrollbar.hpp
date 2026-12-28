#pragma once

#include <SDL3/SDL.h>
#include <cairo.h>
#include <algorithm>
#include <cmath>

namespace opentaskman::gui {

struct Scrollbar {
    int right, top, height, visible, maximum;
    [[nodiscard]] bool active() const { return maximum > 0 && visible > 0 && height >= 16; }
    [[nodiscard]] int thumb() const
    {
        return std::clamp(static_cast<int>(height * (double(visible) / (visible + double(maximum)))), 14, height - 1);
    }
    [[nodiscard]] int travel() const { return height - thumb(); }
    [[nodiscard]] int offset(int first) const
    {
        return static_cast<int>(std::lround(travel() * (double(first) / maximum)));
    }
    [[nodiscard]] bool hit(int x, int y) const
    {
        return active() && x >= right - 10 && x < right && y >= top && y < top + height;
    }
};

struct ScrollbarInput {
    int x{-1}, y{-1}, grab{-1};

    bool handle(const SDL_Event& event, Scrollbar bar, int& first)
    {
        if (event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE || event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            const bool changed = bar.hit(x, y) || grab >= 0;
            if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST)
                grab = -1;
            x = y = -1;
            return changed;
        }
        if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT && grab >= 0) {
            grab = -1;
            return true;
        }
        if (!bar.active()) {
            grab = -1;
            return false;
        }
        if (event.type == SDL_EVENT_MOUSE_MOTION) {
            const bool hovered = bar.hit(x, y);
            x = static_cast<int>(event.motion.x);
            y = static_cast<int>(event.motion.y);
            if (!(event.motion.state & SDL_BUTTON_LMASK))
                grab = -1;
            if (grab < 0)
                return hovered != bar.hit(x, y);
        } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
            x = static_cast<int>(event.button.x);
            y = static_cast<int>(event.button.y);
            if (!bar.hit(x, y))
                return false;
            const int within = y - bar.top - bar.offset(first);
            grab = within >= 0 && within < bar.thumb() ? within : bar.thumb() / 2;
        } else {
            return false;
        }

        const int position = std::clamp(y - bar.top - grab, 0, bar.travel());
        first = static_cast<int>(std::lround(bar.maximum * (double(position) / bar.travel())));
        return true;
    }

    void paint(cairo_t* cr, Scrollbar bar, int first, bool dark) const
    {
        if (!bar.active())
            return;
        const bool expanded = grab >= 0 || bar.hit(x, y);
        const int width = expanded ? 8 : 3;
        const double gray = dark ? 0.78 : 0.20;
        if (expanded) {
            cairo_set_source_rgba(cr, gray, gray, gray, 0.14);
            cairo_rectangle(cr, bar.right - width, bar.top, width, bar.height);
            cairo_fill(cr);
        }
        cairo_set_source_rgba(cr, gray, gray, gray, expanded ? 0.72 : 0.50);
        cairo_rectangle(cr, bar.right - width, bar.top + bar.offset(std::clamp(first, 0, bar.maximum)),
                        width, bar.thumb());
        cairo_fill(cr);
    }
};

} // namespace opentaskman::gui
