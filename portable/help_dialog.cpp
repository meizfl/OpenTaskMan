#include "help_dialog.hpp"
#include "help_content.hpp"
#include "theme.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <string>
#include <string_view>

namespace opentaskman::gui {
namespace {
constexpr int window_width = 660, window_height = 516;
constexpr int page_height = 384;

void ink(cairo_t* cr, unsigned rgb, bool text = false)
{
    rgb = theme_color(rgb, dark_theme, text);
    cairo_set_source_rgb(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0,
                         (rgb & 255) / 255.0);
}

void fill(cairo_t* cr, int x, int y, int w, int h, unsigned rgb)
{
    ink(cr, rgb);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
}

void label(cairo_t* cr, int x, int y, const char* text, unsigned rgb = 0x151515)
{
    ink(cr, rgb, true);
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, text);
}
} // namespace

bool HelpDialog::open(SDL_Window* parent, bool hidden)
{
    if (!active())
        scroll_ = 0;
    return window_.open(parent, "OpenTaskMan Help", window_width, window_height, hidden) &&
           window_.render(paint, this);
}

void HelpDialog::redraw()
{
    if (active() && !window_.render(paint, this))
        window_.close();
}

bool HelpDialog::handle(const SDL_Event& event)
{
    if (!window_.owns(event))
        return false;
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
        (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE)) {
        close();
        return true;
    }
    if (event.type == SDL_EVENT_MOUSE_WHEEL) {
        scroll_ -= static_cast<int>(event.wheel.y * 48);
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
        switch (event.key.key) {
        case SDLK_UP: scroll_ -= 19; break;
        case SDLK_DOWN: scroll_ += 19; break;
        case SDLK_PAGEUP: scroll_ -= page_height; break;
        case SDLK_PAGEDOWN:
        case SDLK_SPACE: scroll_ += page_height; break;
        case SDLK_HOME: scroll_ = 0; break;
        case SDLK_END: scroll_ = max_scroll_; break;
        default: return true;
        }
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
        if (event.button.x >= window_width - 92 && event.button.x < window_width - 12 &&
            event.button.y >= window_height - 34 && event.button.y < window_height - 11) {
            close();
            return true;
        }
        if (event.button.x >= window_width - 25 && event.button.x < window_width - 13 &&
            event.button.y >= 12 && event.button.y < window_height - 45)
            scroll_ = static_cast<int>((event.button.y - 12) * max_scroll_ / (window_height - 57));
    } else if (event.type != SDL_EVENT_WINDOW_EXPOSED && event.type != SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
        return true;
    }
    scroll_ = std::clamp(scroll_, 0, max_scroll_);
    redraw();
    return true;
}

void HelpDialog::paint(void* context, cairo_t* cr, int width, int height)
{
    auto& dialog = *static_cast<HelpDialog*>(context);
    constexpr int top = 12, left = 26;
    const int viewport = height - 57;
    const int content_width = width - 63;
    fill(cr, 0, 0, width, height, 0xe4e4e4);
    fill(cr, 12, top, width - 24, viewport, 0xadadad);
    fill(cr, 13, top + 1, width - 26, viewport - 2, 0xffffff);
    cairo_save(cr);
    cairo_rectangle(cr, 13, top + 1, width - 39, viewport - 2);
    cairo_clip(cr);
    cairo_translate(cr, 0, -dialog.scroll_);
    int y = top + 25;
    std::string_view remaining = help_content;
    while (!remaining.empty()) {
        const auto end = remaining.find('\n');
        auto paragraph = remaining.substr(0, end);
        remaining.remove_prefix(end == remaining.npos ? remaining.size() : end + 1);
        if (paragraph.empty()) {
            y += 8;
            continue;
        }
        const bool title = paragraph.starts_with("# ");
        const bool heading = title || paragraph.starts_with("## ");
        if (heading)
            paragraph.remove_prefix(title ? 2 : 3);
        cairo_select_font_face(cr, "Tahoma", CAIRO_FONT_SLANT_NORMAL,
                               heading ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, title ? 19 : heading ? 15 : 13);
        const int advance = title ? 27 : heading ? 23 : 19;
        std::string line;
        while (!paragraph.empty()) {
            const auto space = paragraph.find(' ');
            const auto word = paragraph.substr(0, space);
            paragraph.remove_prefix(space == paragraph.npos ? paragraph.size() : space + 1);
            const auto candidate = line.empty() ? std::string(word) : line + " " + std::string(word);
            cairo_text_extents_t extents{};
            cairo_text_extents(cr, candidate.c_str(), &extents);
            if (!line.empty() && extents.x_advance > content_width) {
                label(cr, left, y, line.c_str(), heading ? 0x204889 : 0x151515);
                y += advance;
                line = word;
            } else {
                line = candidate;
            }
        }
        label(cr, left, y, line.c_str(), heading ? 0x204889 : 0x151515);
        y += advance;
    }
    cairo_restore(cr);

    const int content_height = y - top;
    dialog.max_scroll_ = std::max(0, content_height - viewport);
    fill(cr, width - 25, top + 1, 12, viewport - 2, 0xeeeeee);
    const int thumb = std::max(20, viewport * viewport / std::max(content_height, viewport));
    const int offset = dialog.max_scroll_ ? (viewport - thumb) * dialog.scroll_ / dialog.max_scroll_ : 0;
    fill(cr, width - 23, top + offset + 1, 8, thumb - 2, 0x959595);
    fill(cr, width - 92, height - 34, 80, 23, 0xadadad);
    fill(cr, width - 91, height - 33, 78, 21, 0xffffff);
    cairo_set_font_size(cr, 12);
    label(cr, width - 68, height - 18, "Close");
}

} // namespace opentaskman::gui
