#include "overlay_scrollbar.hpp"
#include "cairo_frame.hpp"

#include <SDL3/SDL_surface.h>
#include <catch2/catch_test_macros.hpp>

using opentaskman::gui::CairoFrame;

TEST_CASE("Cairo pixels reach the SDL target in logical coordinates")
{
    const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> output{
        SDL_CreateSurface(40, 20, SDL_PIXELFORMAT_ARGB8888), SDL_DestroySurface};
    REQUIRE(output);
    const std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer{
        SDL_CreateSoftwareRenderer(output.get()), SDL_DestroyRenderer};
    REQUIRE(renderer);
    CairoFrame frame{*renderer};

    REQUIRE(frame.render(20, 10, [](void*, cairo_t* cairo, int width, int height) {
        cairo_set_source_rgb(cairo, 0, 0, 1);
        cairo_paint(cairo);
        cairo_set_source_rgb(cairo, 1, 0, 0);
        cairo_rectangle(cairo, 0, 0, width / 2.0, height);
        cairo_fill(cairo);
    }, nullptr));

    Uint8 r = 0, g = 0, b = 0, a = 0;
    REQUIRE(SDL_ReadSurfacePixel(output.get(), 19, 19, &r, &g, &b, &a));
    CHECK(r == 255);
    CHECK(g == 0);
    CHECK(b == 0);
    CHECK(a == 255);

    REQUIRE(SDL_ReadSurfacePixel(output.get(), 20, 19, &r, &g, &b, &a));
    CHECK(r == 0);
    CHECK(g == 0);
    CHECK(b == 255);
    CHECK(a == 255);
}

TEST_CASE("A zero-sized window skips the paint callback")
{
    const std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> output{
        SDL_CreateSurface(8, 8, SDL_PIXELFORMAT_ARGB8888), SDL_DestroySurface};
    REQUIRE(output);
    const std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer{
        SDL_CreateSoftwareRenderer(output.get()), SDL_DestroyRenderer};
    REQUIRE(renderer);
    CairoFrame frame{*renderer};

    bool painted = false;
    REQUIRE(frame.render(0, 8, [](void* flag, cairo_t*, int, int) {
        *static_cast<bool*>(flag) = true;
    }, &painted));
    CHECK_FALSE(painted);
    CHECK_FALSE(frame.write_png("unused.png"));
}

TEST_CASE("Overlay scrollbar expands its hit area and reaches both ends by dragging")
{
    using namespace opentaskman::gui;
    const Scrollbar bar{200, 30, 180, 10, 90};
    ScrollbarInput input;
    int first = 0;
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.x = 194;
    event.button.y = 31;
    REQUIRE(input.handle(event, bar, first));
    CHECK(first == 0);

    event = {};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.state = SDL_BUTTON_LMASK;
    event.motion.x = 199;
    event.motion.y = 220;
    REQUIRE(input.handle(event, bar, first));
    CHECK(first == 90);

    event = {};
    event.type = SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    CHECK(input.handle(event, bar, first));
    CHECK(input.grab == -1);
}
