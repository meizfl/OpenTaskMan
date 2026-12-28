#pragma once

#include "dialog_window.hpp"

#include <SDL3/SDL_events.h>
#include <memory>
#include <string>
#include <vector>

namespace opentaskman::gui {

/** Parent-owned modal launcher. Window and input operations run on SDL's main thread. */
class RunDialog {
public:
    ~RunDialog();
    [[nodiscard]] bool open(SDL_Window* parent, bool hidden = false);
    void close();
    [[nodiscard]] bool active() const noexcept { return dialog_.native() != nullptr; }
    /** Consumes events for the dialog. Window actions on the parent are handled by its owner. */
    [[nodiscard]] bool handle(const SDL_Event& event);
    /** Applies a completed file selection and reports a successful launch once. */
    [[nodiscard]] bool update();
    [[nodiscard]] bool write_png(const char* path) const;

private:
    struct BrowseResult;

    void browse();
    void submit();
    void redraw();
    void append(const char* text);
    void paint(cairo_t* cr) const;

    DialogWindow dialog_;
    std::shared_ptr<BrowseResult> browse_;
    std::vector<std::string> recent_;
    std::string input_;
    std::string error_;
    bool history_{};
    bool history_loaded_{};
    int history_index_{};
    bool launched_{};
    int focus_{};
};

} // namespace opentaskman::gui
