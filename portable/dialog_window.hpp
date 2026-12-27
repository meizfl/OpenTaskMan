#pragma once

#include "cairo_frame.hpp"
#include <SDL3/SDL_events.h>
#include <memory>

namespace opentaskman::gui {

/** Owns an auxiliary SDL window and its Cairo renderer on the video thread. */
class DialogWindow {
public:
    DialogWindow() = default;
    DialogWindow(const DialogWindow&) = delete;
    DialogWindow& operator=(const DialogWindow&) = delete;
    ~DialogWindow();

    bool open(SDL_Window* parent, const char* title, int width, int height, bool hidden);
    void close();
    [[nodiscard]] SDL_Window* native() const noexcept { return window_; }
    [[nodiscard]] bool owns(const SDL_Event& event) const;
    [[nodiscard]] bool render(CairoFrame::Paint paint, void* context);
    [[nodiscard]] bool write_png(const char* path) const;

private:
    SDL_Window* window_{};
    SDL_Renderer* renderer_{};
    std::unique_ptr<CairoFrame> frame_;
};

} // namespace opentaskman::gui
