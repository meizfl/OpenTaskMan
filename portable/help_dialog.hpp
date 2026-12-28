#pragma once

#include "dialog_window.hpp"
#include "overlay_scrollbar.hpp"

namespace opentaskman::gui {

class HelpDialog {
public:
    bool open(SDL_Window* parent, bool hidden = false);
    bool handle(const SDL_Event& event);
    void redraw();
    void close() { window_.close(); }
    [[nodiscard]] bool active() const { return window_.native() != nullptr; }
    [[nodiscard]] bool write_png(const char* path) const { return window_.write_png(path); }

private:
    static void paint(void* context, cairo_t* cr, int width, int height);

    DialogWindow window_;
    int scroll_{};
    int max_scroll_{};
    ScrollbarInput scrollbar_;
};

} // namespace opentaskman::gui
