#include "theme.hpp"
#include "run_dialog.hpp"

#include "launch_command.hpp"

#include <SDL3/SDL.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <utility>

namespace opentaskman::gui {
namespace {

constexpr int width = 366, height = 154;
constexpr int input_x = 74, input_y = 65, input_w = 280, input_h = 23;
constexpr int buttons_y = 120, button_w = 75, button_h = 23;
constexpr int button_x[] = {112, 193, 274};
constexpr int maximum_history = 4;
constexpr int history_row_height = 15;

std::filesystem::path history_path()
{
    char* path = SDL_GetPrefPath("OpenTaskMan", "OpenTaskMan");
    if (!path)
        return {};
    auto result = std::filesystem::path(reinterpret_cast<const char8_t*>(path)) / "run-history.txt";
    SDL_free(path);
    return result;
}

enum Focus { field, okay, cancel, choose };

void box(cairo_t* cr, int x, int y, int w, int h, unsigned rgb)
{
    rgb = theme_color(rgb, dark_theme);
    cairo_set_source_rgb(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0,
                         (rgb & 255) / 255.0);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
}

void inset(cairo_t* cr, int x, int y, int w, int h, unsigned border, unsigned fill)
{
    box(cr, x, y, w, h, border);
    box(cr, x + 1, y + 1, w - 2, h - 2, fill);
}

std::string normalized_text(const char* value)
{
    std::string normalized;
    while (*value) {
        char utf8[5]{};
        const auto code = SDL_StepUTF8(&value, nullptr);
        const auto end = SDL_UCS4ToUTF8(code < 32 ? ' ' : code, utf8);
        normalized.append(utf8, static_cast<std::size_t>(end - utf8));
    }
    return normalized;
}

void text(cairo_t* cr, double x, double y, const char* value, bool muted = false)
{
    const auto normalized = normalized_text(value);
    if (dark_theme)
        cairo_set_source_rgb(cr, 0.92, muted ? 0.55 : 0.92, muted ? 0.55 : 0.92);
    else
        cairo_set_source_rgb(cr, muted ? 0.43 : 0.08, 0.08, 0.08);
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, normalized.c_str());
}

bool open_local(const std::filesystem::path& path)
{
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    if (error)
        return SDL_SetError("%s", error.message().c_str());
    const auto utf8 = absolute.generic_u8string();
    return SDL_OpenURL(local_file_uri({reinterpret_cast<const char*>(utf8.data()), utf8.size()}).c_str());
}

bool launch_process(const std::vector<std::string>& arguments)
{
    std::vector<const char*> argv;
    argv.reserve(arguments.size() + 1);
    for (const auto& arg : arguments)
        argv.push_back(arg.c_str());
    argv.push_back(nullptr);
    const auto properties = SDL_CreateProperties();
    if (!properties)
        return false;
    SDL_Process* child = nullptr;
    if (SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data()) &&
        SDL_SetBooleanProperty(properties, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true))
        child = SDL_CreateProcessWithProperties(properties);
    SDL_DestroyProperties(properties);
    if (!child)
        return false;
    SDL_DestroyProcess(child);
    return true;
}

bool launch(const std::string& input)
{
    if (SDL_strncasecmp(input.c_str(), "https://", 8) == 0 ||
        SDL_strncasecmp(input.c_str(), "http://", 7) == 0 ||
        SDL_strncasecmp(input.c_str(), "file://", 7) == 0)
        return SDL_OpenURL(input.c_str());

    auto arguments = launch_arguments(input);
    // A path entered directly or supplied by the file chooser may contain spaces.
    std::error_code error;
    auto path = std::filesystem::path{std::u8string(input.begin(), input.end())};
    auto status = std::filesystem::status(path, error);
    if (std::filesystem::exists(status)) {
        arguments = std::vector<std::string>{input};
    } else if (arguments && arguments->size() == 1) {
        const auto& argument = arguments->front();
        path = std::filesystem::path{std::u8string(argument.begin(), argument.end())};
        status = std::filesystem::status(path, error);
    }
    if (!arguments)
        return SDL_SetError("Enter a program or a path. Close any opening quote.");
    if (std::filesystem::is_directory(status))
        return open_local(path);
    if (std::filesystem::is_regular_file(status)) {
#ifdef _WIN32
        auto ext = path.extension().string();
        if (SDL_strcasecmp(ext.c_str(), ".exe") != 0 && SDL_strcasecmp(ext.c_str(), ".com") != 0)
            return open_local(path);
#else
        using std::filesystem::perms;
        constexpr auto execute = perms::owner_exec | perms::group_exec | perms::others_exec;
        if ((status.permissions() & execute) == perms::none)
            return open_local(path);
#endif
    }
    return launch_process(*arguments);
}

} // namespace

struct RunDialog::BrowseResult {
    std::mutex mutex;
    std::string selection;
    std::string error;
    bool ready{};
};

RunDialog::~RunDialog() { close(); }

bool RunDialog::open(SDL_Window* parent, bool hidden)
{
    if (active())
        return dialog_.open(parent, "Create New Task", width, height, hidden);
    if (!dialog_.open(parent, "Create New Task", width, height, hidden))
        return false;
    if (!hidden)
        SDL_StartTextInput(dialog_.native());
    if (!hidden && !history_loaded_) {
        history_loaded_ = true;
        const auto path = history_path();
        if (!path.empty()) {
            std::ifstream history(path);
            std::string command;
            while (recent_.size() < maximum_history && history >> std::quoted(command))
                if (!command.empty() && command.size() <= 4096)
                    recent_.push_back(command);
        }
    }
    focus_ = field;
    input_.clear();
    error_.clear();
    redraw();
    return true;
}

void RunDialog::close()
{
    if (!active())
        return;
    SDL_StopTextInput(dialog_.native());
    dialog_.close();
    history_ = false;
    browse_.reset();
}

void RunDialog::append(const char* value)
{
    while (*value) {
        const char* begin = value;
        const Uint32 code = SDL_StepUTF8(&value, nullptr);
        if (code >= 32 && input_.size() + static_cast<std::size_t>(value - begin) < 4096)
            input_.append(begin, value);
    }
    error_.clear();
    history_ = false;
}

void RunDialog::browse()
{
    if (browse_)
        return;
    history_ = false;
    browse_ = std::make_shared<BrowseResult>();
    // This holder is released by the callback, even after the launcher has closed.
    auto* owner = new std::shared_ptr<BrowseResult>(browse_);
    SDL_ShowOpenFileDialog([](void* data, const char* const* files, int) {
        std::unique_ptr<std::shared_ptr<BrowseResult>> holder{
            static_cast<std::shared_ptr<BrowseResult>*>(data)};
        auto& result = **holder;
        const std::lock_guard lock(result.mutex);
        if (!files) {
            result.error = SDL_GetError();
            if (result.error.empty())
                result.error = "Could not open the file chooser.";
        }
        else if (files[0])
            result.selection = files[0];
        result.ready = true;
    }, owner, dialog_.native(), nullptr, 0, nullptr, false);
}

bool RunDialog::update()
{
    if (auto result = browse_) {
        std::unique_lock lock(result->mutex, std::try_to_lock);
        if (lock && result->ready) {
            if (!result->selection.empty())
                input_ = std::move(result->selection);
            error_ = std::move(result->error);
            lock.unlock();
            browse_.reset();
            focus_ = field;
            redraw();
        }
    }
    return std::exchange(launched_, false);
}

void RunDialog::submit()
{
    if (browse_)
        return;
    const auto first = input_.find_first_not_of(" \t");
    if (first == std::string::npos)
        return;
    const auto command = input_.substr(first, input_.find_last_not_of(" \t") - first + 1);
    if (!launch(command)) {
        error_ = SDL_GetError();
        return;
    }
    std::erase(recent_, command);
    recent_.insert(recent_.begin(), command);
    if (recent_.size() > maximum_history)
        recent_.pop_back();
    if (const auto path = history_path(); !path.empty()) {
        std::ofstream history(path, std::ios::trunc);
        if (history)
            for (const auto& entry : recent_)
                history << std::quoted(entry) << '\n';
    }
    launched_ = true;
    close();
}

bool RunDialog::handle(const SDL_Event& event)
{
    if (!dialog_.owns(event))
        return false;
    switch (event.type) {
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        close();
        break;
    case SDL_EVENT_WINDOW_EXPOSED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        redraw();
        break;
    case SDL_EVENT_TEXT_INPUT:
        if (focus_ == field) {
            append(event.text.text);
            redraw();
        }
        break;
    case SDL_EVENT_KEY_DOWN: {
        const auto key = event.key.key;
        if (key == SDLK_ESCAPE) {
            if (history_) history_ = false;
            else close();
        } else if (history_ && (key == SDLK_UP || key == SDLK_DOWN)) {
            history_index_ = std::clamp(history_index_ + (key == SDLK_DOWN ? 1 : -1),
                                       0, static_cast<int>(recent_.size()) - 1);
        } else if (history_ && (key == SDLK_RETURN || key == SDLK_KP_ENTER)) {
            input_ = recent_[history_index_];
            error_.clear();
            history_ = false;
        } else if (key == SDLK_TAB && !event.key.repeat) {
            history_ = false;
            focus_ = (focus_ + ((event.key.mod & SDL_KMOD_SHIFT) ? 3 : 1)) % 4;
            if (focus_ == field) SDL_StartTextInput(dialog_.native());
            else SDL_StopTextInput(dialog_.native());
        } else if ((key == SDLK_RETURN || key == SDLK_KP_ENTER ||
                    (key == SDLK_SPACE && focus_ != field)) && !event.key.repeat) {
            if (focus_ == cancel) close();
            else if (focus_ == choose) browse();
            else submit();
        } else if (focus_ == field && key == SDLK_BACKSPACE && !input_.empty()) {
            const char* end = input_.data() + input_.size();
            SDL_StepBackUTF8(input_.data(), &end);
            input_.resize(static_cast<std::size_t>(end - input_.data()));
            error_.clear();
        } else if (focus_ == field && key == SDLK_V && (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI))) {
            if (auto* clipboard = SDL_GetClipboardText()) {
                append(clipboard);
                SDL_free(clipboard);
            }
        } else if (focus_ == field && key == SDLK_DOWN && !recent_.empty()) {
            history_ = true;
            history_index_ = 0;
        }
        redraw();
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event.button.button == SDL_BUTTON_LEFT) {
            const int x = static_cast<int>(event.button.x), y = static_cast<int>(event.button.y);
            if (history_ && x >= input_x && x < input_x + input_w && y >= input_y + input_h &&
                y < input_y + input_h + static_cast<int>(recent_.size()) * history_row_height) {
                input_ = recent_[static_cast<size_t>((y - input_y - input_h) / history_row_height)];
                error_.clear();
                history_ = false;
            } else if (y >= input_y && y < input_y + input_h && x >= input_x && x < input_x + input_w) {
                focus_ = field;
                SDL_StartTextInput(dialog_.native());
                history_ = x >= input_x + input_w - 21 && !recent_.empty() && !history_;
                history_index_ = 0;
            } else if (y >= buttons_y && y < buttons_y + button_h) {
                if (x >= button_x[0] && x < button_x[0] + button_w) submit();
                else if (x >= button_x[1] && x < button_x[1] + button_w) close();
                else if (x >= button_x[2] && x < button_x[2] + button_w) browse();
            } else {
                history_ = false;
            }
            redraw();
        }
        break;
    }
    return true;
}

void RunDialog::redraw()
{
    if (active() && !dialog_.render([](void* context, cairo_t* cairo, int, int) {
            static_cast<const RunDialog*>(context)->paint(cairo);
        }, this))
        SDL_Log("New Task rendering failed: %s", SDL_GetError());
}

bool RunDialog::write_png(const char* path) const
{
    return dialog_.write_png(path);
}

void RunDialog::paint(cairo_t* cr) const
{
    box(cr, 0, 0, width, height, 0xe5e5e5);
    cairo_select_font_face(cr, "Tahoma", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 11);
    inset(cr, 15, 17, 29, 23, 0x576b7b, 0xb0ccdf);
    box(cr, 19, 21, 21, 14, 0x234c68);
    box(cr, 26, 40, 8, 3, 0x576b7b);
    box(cr, 22, 43, 16, 2, 0x576b7b);
    box(cr, 24, 25, 10, 1, 0xcde9f8);
    box(cr, 24, 30, 7, 1, 0xcde9f8);
    text(cr, 72, 24, "Type a program, folder, document, or Internet address.");
    text(cr, 72, 39, "OpenTaskMan will open it.");
    text(cr, 13, 81, "Open:");
    inset(cr, input_x, input_y, input_w, input_h, focus_ == field ? 0x296ea0 : 0x929292, 0xffffff);
    inset(cr, input_x + input_w - 21, input_y + 2, 19, input_h - 4, 0xa6a6a6, 0xe7e7e7);
    cairo_set_source_rgb(cr, dark_theme ? 0.9 : 0.14, dark_theme ? 0.9 : 0.14, dark_theme ? 0.9 : 0.14);
    const int arrow = input_x + input_w - 15;
    cairo_move_to(cr, arrow, input_y + 10);
    cairo_line_to(cr, arrow + 7, input_y + 10);
    cairo_line_to(cr, arrow + 3.5, input_y + 14);
    cairo_close_path(cr);
    cairo_fill(cr);
    cairo_save(cr);
    cairo_rectangle(cr, input_x + 4, input_y + 2, input_w - 29, input_h - 4);
    cairo_clip(cr);
    const auto display = normalized_text(input_.c_str());
    cairo_text_extents_t extent{};
    cairo_text_extents(cr, display.c_str(), &extent);
    const double x = input_x + 5 - std::max(0.0, extent.x_advance - (input_w - 32.0));
    text(cr, x, input_y + 16, display.c_str());
    if (focus_ == field)
        box(cr, static_cast<int>(x + extent.x_advance), input_y + 5, 1, 13, 0x252525);
    cairo_restore(cr);

    if (!error_.empty()) {
        cairo_save(cr);
        cairo_rectangle(cr, 12, 93, width - 24, 16);
        cairo_clip(cr);
        text(cr, 13, 105, error_.c_str(), true);
        cairo_restore(cr);
    } else if (browse_) {
        text(cr, 13, 105, "Waiting for file selection…");
    }
    const char* const buttons[] = {"OK", "Cancel", "Browse…"};
    for (int i = 0; i < 3; ++i) {
        inset(cr, button_x[i], buttons_y, button_w, button_h,
              focus_ == i + 1 || (focus_ == field && i == 0) ? 0x296ea0 : 0x858585, 0xf4f4f4);
        cairo_text_extents_t button_extent{};
        cairo_text_extents(cr, buttons[i], &button_extent);
        text(cr, button_x[i] + (button_w - button_extent.x_advance) / 2,
             buttons_y + 15, buttons[i]);
    }
    if (history_) {
        cairo_save(cr);
        cairo_rectangle(cr, input_x, input_y + input_h, input_w, history_row_height * recent_.size() + 2);
        cairo_clip(cr);
        inset(cr, input_x, input_y + input_h, input_w, static_cast<int>(history_row_height * recent_.size() + 2),
              0x858585, 0xffffff);
        for (std::size_t i = 0; i < recent_.size(); ++i) {
            const int y = input_y + input_h + history_row_height * static_cast<int>(i);
            if (static_cast<int>(i) == history_index_)
                box(cr, input_x + 1, y + 1, input_w - 2, history_row_height - 1, 0xdbe9f6);
            text(cr, input_x + 5, y + 12, recent_[i].c_str());
        }
        cairo_restore(cr);
    }
}

} // namespace opentaskman::gui
