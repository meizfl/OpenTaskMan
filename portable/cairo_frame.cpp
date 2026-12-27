#include "cairo_frame.hpp"

#include <SDL3/SDL_error.h>
#include <utility>

namespace opentaskman::gui {

bool CairoFrame::render(int width, int height, Paint paint, void* context)
{
    int pixels_w, pixels_h;
    if (!SDL_GetCurrentRenderOutputSize(&renderer_, &pixels_w, &pixels_h))
        return false;
    if (width <= 0 || height <= 0 || pixels_w <= 0 || pixels_h <= 0)
        return true;

    if (!surface_ || cairo_image_surface_get_width(surface_.get()) != pixels_w ||
                     cairo_image_surface_get_height(surface_.get()) != pixels_h) {
        decltype(surface_) surface{
            cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pixels_w, pixels_h), cairo_surface_destroy};
        const auto status = cairo_surface_status(surface.get());
        if (status != CAIRO_STATUS_SUCCESS)
            return SDL_SetError("%s", cairo_status_to_string(status));

        decltype(texture_) texture{
            SDL_CreateTexture(&renderer_, SDL_PIXELFORMAT_ARGB8888,
                              SDL_TEXTUREACCESS_STREAMING, pixels_w, pixels_h), SDL_DestroyTexture};
        if (!texture || !SDL_SetTextureBlendMode(texture.get(), SDL_BLENDMODE_NONE))
            return false;
        surface_ = std::move(surface);
        texture_ = std::move(texture);
    }

    std::unique_ptr<cairo_t, decltype(&cairo_destroy)> cairo{cairo_create(surface_.get()), cairo_destroy};
    cairo_scale(cairo.get(), static_cast<double>(pixels_w) / width,
                static_cast<double>(pixels_h) / height);
    paint(context, cairo.get(), width, height);
    const auto status = cairo_status(cairo.get());
    if (status != CAIRO_STATUS_SUCCESS)
        return SDL_SetError("%s", cairo_status_to_string(status));
    cairo.reset();
    cairo_surface_flush(surface_.get());

    return SDL_UpdateTexture(texture_.get(), nullptr, cairo_image_surface_get_data(surface_.get()),
                             cairo_image_surface_get_stride(surface_.get())) &&
           SDL_RenderTexture(&renderer_, texture_.get(), nullptr, nullptr) &&
           SDL_RenderPresent(&renderer_);
}

bool CairoFrame::write_png(const char* path) const
{
    if (!surface_)
        return SDL_SetError("No frame has been drawn");
    const auto status = cairo_surface_write_to_png(surface_.get(), path);
    return status == CAIRO_STATUS_SUCCESS || SDL_SetError("%s", cairo_status_to_string(status));
}

} // namespace opentaskman::gui
