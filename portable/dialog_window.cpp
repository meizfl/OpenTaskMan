#include "dialog_window.hpp"

#include <SDL3/SDL.h>

namespace opentaskman::gui {

DialogWindow::~DialogWindow() { close(); }

bool DialogWindow::open(SDL_Window* parent, const char* title, int width, int height, bool hidden)
{
    if (window_) {
        SDL_RaiseWindow(window_);
        return true;
    }
    if (!SDL_CreateWindowAndRenderer(title, width, height, SDL_WINDOW_HIDDEN |
                                    SDL_WINDOW_HIGH_PIXEL_DENSITY, &window_, &renderer_))
        return false;
    if (SDL_SetWindowParent(window_, parent))
        SDL_SetWindowModal(window_, true);

    frame_ = std::make_unique<CairoFrame>(*renderer_);
    if (!hidden) {
        int x, y, w, h;
        if (SDL_GetWindowPosition(parent, &x, &y) && SDL_GetWindowSize(parent, &w, &h))
            SDL_SetWindowPosition(window_, x + (w - width) / 2, y + (h - height) / 2);
        if (!SDL_ShowWindow(window_)) {
            close();
            return false;
        }
        SDL_RaiseWindow(window_);
    }
    return true;
}

void DialogWindow::close()
{
    frame_.reset();
    if (renderer_)
        SDL_DestroyRenderer(renderer_);
    if (window_)
        SDL_DestroyWindow(window_);
    renderer_ = nullptr;
    window_ = nullptr;
}

bool DialogWindow::owns(const SDL_Event& event) const
{
    return window_ && SDL_GetWindowFromEvent(&event) == window_;
}

bool DialogWindow::render(CairoFrame::Paint paint, void* context)
{
    int width, height;
    return window_ && SDL_GetWindowSize(window_, &width, &height) &&
           frame_->render(width, height, paint, context);
}

bool DialogWindow::write_png(const char* path) const
{
    return frame_ && frame_->write_png(path);
}

} // namespace opentaskman::gui
