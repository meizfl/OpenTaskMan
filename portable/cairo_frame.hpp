#ifndef OPENTASKMAN_CAIRO_FRAME_HPP
#define OPENTASKMAN_CAIRO_FRAME_HPP

#include <SDL3/SDL_render.h>
#include <cairo.h>
#include <memory>

namespace opentaskman::gui {

/** Draws opaque Cairo frames into an SDL renderer from the GUI thread.
 *  The renderer must outlive the frame. Drawing uses logical window coordinates.
 */
class CairoFrame {
public:
    /** Called once per visible frame with a borrowed Cairo context and logical dimensions. */
    using Paint = void (*)(void* context, cairo_t* cairo, int width, int height);

    /** Binds the frame to a renderer owned by the caller. */
    explicit CairoFrame(SDL_Renderer& renderer) noexcept : renderer_(renderer) {}

    /** Paints and presents a frame, or skips rendering at a zero-sized output.
     *  On failure the SDL error contains the diagnostic.
     */
    [[nodiscard]] bool render(int width, int height, Paint paint, void* context);

    /** Writes the most recent frame to a PNG file. Reports errors through SDL. */
    [[nodiscard]] bool write_png(const char* path) const;

private:
    SDL_Renderer& renderer_;
    std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> surface_{
        nullptr, cairo_surface_destroy};
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture_{nullptr, SDL_DestroyTexture};
};

} // namespace opentaskman::gui

#endif
