#include "format_bytes.hpp"
#include "theme.hpp"
#include "about_dialog.hpp"
#include "build_info.hpp"

#include <SDL3/SDL.h>
#include <cstdio>

namespace opentaskman::gui {
namespace {

constexpr int width = 418, height = 336;
constexpr int okay_x = width - 86, okay_y = height - 36;

void fill(cairo_t* cr, int x, int y, int w, int h, unsigned color)
{
    color = theme_color(color, dark_theme);
    cairo_set_source_rgb(cr, ((color >> 16) & 255) / 255.0, ((color >> 8) & 255) / 255.0,
                         (color & 255) / 255.0);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
}

void label(cairo_t* cr, int x, int y, const char* value, int size = 12, bool accent = false)
{
    cairo_set_font_size(cr, size);
    if (dark_theme)
        cairo_set_source_rgb(cr, accent ? 0.58 : 0.92, accent ? 0.78 : 0.92, 0.96);
    else
        cairo_set_source_rgb(cr, accent ? 0.05 : 0.08, accent ? 0.39 : 0.08, accent ? 0.54 : 0.08);
    cairo_move_to(cr, x, y);
    std::string safe;
    while (*value) {
        char bytes[5]{};
        const auto code = SDL_StepUTF8(&value, nullptr);
        const auto end = SDL_UCS4ToUTF8(code < 32 ? ' ' : code, bytes);
        safe.append(bytes, static_cast<std::size_t>(end - bytes));
    }
    cairo_show_text(cr, safe.c_str());
}

} // namespace

bool AboutDialog::open(SDL_Window* parent, bool hidden)
{
    if (!dialog_.open(parent, "About OpenTaskMan", width, height, hidden))
        return false;
    redraw();
    return true;
}

void AboutDialog::set_host(const HostInfo& host)
{
    host_ = host;
    redraw();
}

bool AboutDialog::handle(const SDL_Event& event)
{
    if (!dialog_.owns(event))
        return false;
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
        (event.type == SDL_EVENT_KEY_DOWN &&
         (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER))) {
        close();
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT &&
               event.button.x >= okay_x && event.button.x < okay_x + 72 &&
               event.button.y >= okay_y && event.button.y < okay_y + 23) {
        close();
    } else if (event.type == SDL_EVENT_WINDOW_EXPOSED || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
        redraw();
    }
    return true;
}

void AboutDialog::redraw()
{
    if (active() && !dialog_.render([](void* context, cairo_t* cairo, int, int) {
            static_cast<const AboutDialog*>(context)->paint(cairo);
        }, this))
        SDL_Log("About dialog rendering failed: %s", SDL_GetError());
}

void AboutDialog::paint(cairo_t* cr) const
{
    fill(cr, 0, 0, width, height, 0xf0f0f0);
    cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    fill(cr, 35, 25, 48, 38, 0x226683);
    fill(cr, 40, 30, 38, 26, 0xf0f7fa);
    fill(cr, 45, 44, 5, 8, 0x226683);
    fill(cr, 55, 38, 5, 14, 0x226683);
    fill(cr, 65, 34, 5, 18, 0x226683);
    fill(cr, 53, 63, 12, 6, 0x226683);
    fill(cr, 48, 69, 22, 2, 0x226683);
    label(cr, 98, 59, "OpenTaskMan", 35, true);
    fill(cr, 16, 88, width - 32, 1, 0xa5a5a5);

    label(cr, 27, 116, "System task and resource monitor", 14);
    label(cr, 27, 139, "Version");
    label(cr, 159, 139, build_version);
    label(cr, 27, 158, "Git branch");
    cairo_save(cr);
    cairo_rectangle(cr, 159, 144, width - 174, 18);
    cairo_clip(cr);
    label(cr, 159, 158, build_branch);
    cairo_restore(cr);
    label(cr, 27, 177, "Host system", 12, true);
    char cpus[36], memory[36];
    if (host_.logical_cpus)
        snprintf(cpus, sizeof(cpus), "%d", *host_.logical_cpus);
    else
        snprintf(cpus, sizeof(cpus), "—");
    const auto bytes = host_.memory_mib ? std::optional{*host_.memory_mib * 1048576.0} : std::nullopt;
    format_bytes(memory, sizeof(memory), bytes);
    const char* const labels[] = {"Operating system", "Version / kernel", "Architecture", "Logical CPUs", "Physical memory"};
    const char* const values[] = {host_.os.c_str(), host_.release.c_str(), host_.architecture.c_str(), cpus, memory};
    for (int i = 0; i < 5; ++i) {
        const int y = 199 + i * 19;
        label(cr, 27, y, labels[i]);
        cairo_save(cr);
        cairo_rectangle(cr, 159, y - 14, width - 174, 18);
        cairo_clip(cr);
        label(cr, 159, y, values[i][0] ? values[i] : "—");
        cairo_restore(cr);
    }

    fill(cr, okay_x, okay_y, 72, 23, 0x226683);
    fill(cr, okay_x + 1, okay_y + 1, 70, 21, 0xf7f7f7);
    label(cr, okay_x + 27, okay_y + 16, "OK");
}

} // namespace opentaskman::gui
