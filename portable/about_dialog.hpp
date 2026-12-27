#pragma once

#include "dialog_window.hpp"
#include "host_info.hpp"

namespace opentaskman::gui {

/** Modal application and operating-system information, rendered with the app theme. */
class AboutDialog {
public:
    [[nodiscard]] bool open(SDL_Window* parent, bool hidden = false);
    void set_host(const HostInfo& host);
    [[nodiscard]] bool active() const noexcept { return dialog_.native() != nullptr; }
    void close() { dialog_.close(); }
    [[nodiscard]] bool handle(const SDL_Event& event);
    [[nodiscard]] bool write_png(const char* path) const { return dialog_.write_png(path); }

private:
    void redraw();
    void paint(cairo_t* cr) const;

    DialogWindow dialog_;
    HostInfo host_;
};

} // namespace opentaskman::gui
