#include "format_bytes.hpp"
#include "process.h"
#include "applications.h"
#include "cairo_frame.hpp"
#include "network_table.hpp"
#include "network_control.hpp"
#include "overlay_scrollbar.hpp"
#include "about_dialog.hpp"
#include "help_dialog.hpp"
#include "run_dialog.hpp"
#include "process_control.hpp"
#include "process_tree.hpp"
#include "theme.hpp"
#include "cpu_history_layout.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <future>
#include <span>
#include <string_view>
#include <utility>
#include "opentaskman/core/models.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <cairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ROW = 14, APP_ROW = 18, HEADER = 76, FOOTER = 70 };
enum { APPLICATIONS, PROCESSES, SERVICES, PERFORMANCE, NETWORKING, SESSIONS, PAGE_COUNT };
static constexpr int tab_x[] = {6, 79, 137, 190, 265, 334, 378};
static constexpr int PROCESS_HEADER = HEADER + 25;
static constexpr int NETWORK_FOOTER = 112;
enum { BY_NAME, BY_PID, BY_CPU, BY_TIME, BY_MEMORY, COLUMN_COUNT };
enum class Flyout { none, speed, cpu, columns, priority, theme };
using opentaskman::gui::Theme;
enum class ContextMenu { none, process, application, application_background, session, service, network };
enum class ApplicationView { large, small, details };

struct App {
    Snapshot snapshot;
    std::chrono::steady_clock::time_point sampled_at;
    Process selected;
    opentaskman::platform::ProcessControl process_control;
    opentaskman::core::CapabilitySet process_access;
    std::optional<opentaskman::core::ProcessPriority> selected_priority;
    bool debug_channels_available{};
    std::optional<opentaskman::core::Error> process_access_error;
    ContextMenu context_menu{};
    int context_x;
    int context_y;
    ApplicationList applications;
    Application selected_application;
    std::vector<Application> window_selection;
    bool applications_loaded;
    int first_application;
    int first_network;
    std::string process_query;
    bool process_search_focus{};
    opentaskman::gui::ScrollbarInput main_scrollbar, affinity_scrollbar, channel_scrollbar;
    int first_service;
    int service_sort;
    std::optional<std::pair<std::string, std::string>> selected_service_key;
    std::optional<opentaskman::platform::Services> services;
    int first_session;
    std::string selected_session_id;
    std::optional<opentaskman::core::Result<opentaskman::platform::SessionSample>> sessions;
    std::string selected_interface;
    opentaskman::gui::NetworkTable networking;
    opentaskman::gui::SnapshotWorker* worker;
    int sort;
    bool descending;
    int page;
    int menu;
    Flyout flyout{};
    int menu_hover{-1};
    int flyout_hover{-1};
    ApplicationView application_view{ApplicationView::details};
    std::array<bool, COLUMN_COUNT> visible_columns{true, true, true, true, true};
    bool always_on_top;
    bool minimize_on_use;
    SDL_Tray* tray;
    SDL_TrayEntry* tray_top;
    SDL_Window* window;
    bool all_users;
    opentaskman::gui::RefreshSchedule refresh{};
    opentaskman::gui::PerformanceHistory performance;
    bool per_cpu_history;
    bool show_kernel;
    int history_cpu_row;
    bool process_read_failed;
    opentaskman::gui::RunDialog run_dialog;
    opentaskman::gui::AboutDialog about_dialog;
    opentaskman::gui::HelpDialog help_dialog;
    Theme theme{Theme::system};
    opentaskman::gui::DialogWindow affinity_dialog;
    opentaskman::core::ProcessId affinity_id{};
    opentaskman::platform::Affinity affinity;
    int affinity_row{};
    std::string affinity_error;
    opentaskman::gui::DialogWindow channel_window;
    opentaskman::core::ProcessId channel_target{};
    std::vector<opentaskman::platform::DebugChannel> channels;
    std::future<opentaskman::core::Result<std::vector<opentaskman::platform::DebugChannel>>> channel_job;
    bool channel_update{};
    std::string channel_caption, channel_error;
    int first_channel{}, selected_channel{-1}, selected_debug_class{};
    int first;
    char status[200];
};

static int pid_order(const void *left, const void *right)
{
    const auto* a = static_cast<const Process*>(left);
    const auto* b = static_cast<const Process*>(right);
    return (a->pid > b->pid) - (a->pid < b->pid);
}

static int display_order(void *context, const void *left, const void *right)
{
    const auto* app = static_cast<const App*>(context);
    const auto* a = static_cast<const Process*>(left);
    const auto* b = static_cast<const Process*>(right);
    int order;
    switch (app->sort) {
    case BY_NAME: order = SDL_strcasecmp(a->name, b->name); break;
    case BY_CPU:
        order = (a->cpu_percent > b->cpu_percent) - (a->cpu_percent < b->cpu_percent);
        break;
    case BY_TIME: order = (a->cpu_ns > b->cpu_ns) - (a->cpu_ns < b->cpu_ns); break;
    case BY_MEMORY: order = (a->rss > b->rss) - (a->rss < b->rss); break;
    default: order = pid_order(a, b); break;
    }
    if (!app->all_users && a->owned != b->owned)
        return a->owned ? -1 : 1;
    if (!order)
        return pid_order(a, b);
    return app->descending ? (order < 0) - (order > 0) : order;
}

static opentaskman::core::ProcessId process_id(const Process& process)
{
    return {process.pid, process.has_identity ? std::optional{process.started} : std::nullopt};
}

static bool same_process(const Process *a, const Process *b)
{
    return process_id(*a).same_instance(process_id(*b));
}

using opentaskman::core::Capability;
using opentaskman::core::CapabilityStatus;
using opentaskman::core::Error;
using opentaskman::core::ErrorCode;
using opentaskman::core::ProcessPriority;

static void refresh_process_access(App* app)
{
    app->process_access = {};
    app->process_access_error.reset();
    app->selected_priority.reset();
    app->debug_channels_available = false;
    if (!app->selected.has_identity)
        return;
    const auto access = app->process_control.get_process_capabilities(process_id(app->selected));
    if (access) {
        app->process_access = *access.value();
        app->debug_channels_available = app->process_control.can_edit_debug_channels(process_id(app->selected));
        const auto priority = app->process_control.get_priority(process_id(app->selected));
        if (priority)
            app->selected_priority = *priority.value();
    } else {
        app->process_access_error = *access.error();
    }
}

static bool process_action_available(const App* app, Capability action)
{
    if (!app->selected.has_identity || app->process_access_error)
        return false;
    const auto status = app->process_access.get(action);
    return status == CapabilityStatus::available || status == CapabilityStatus::unknown;
}

static int application_order(const void *left, const void *right)
{
    const auto* a = static_cast<const Application*>(left);
    const auto* b = static_cast<const Application*>(right);
    int order = SDL_strcasecmp(a->title, b->title);
    if (order)
        return order;
    return (a->id > b->id) - (a->id < b->id);
}

static void sort_services(App* app);

static void request_refresh(App* app)
{
    app->worker->request({app->page == APPLICATIONS, app->page == NETWORKING,
                          opentaskman::gui::refresh_interval(app->refresh.rate()), app->page == SESSIONS,
                          app->page == SERVICES});
}

static bool window_selected(const App* app, const Application& entry)
{
    return std::ranges::any_of(app->window_selection,
        [&](const auto& selected) { return application_same(&selected, &entry); });
}

static void select_application(App* app, const Application* entry, bool toggle)
{
    if (!toggle)
        app->window_selection.clear();
    if (entry) {
        const auto removed = std::erase_if(app->window_selection,
            [&](const auto& selected) { return application_same(&selected, entry); });
        if (!removed) {
            app->window_selection.push_back(*entry);
            app->selected_application = *entry;
            return;
        }
    }
    app->selected_application = app->window_selection.empty() ? Application{} : app->window_selection.back();
}

static void apply_applications(App* app, ApplicationList next)
{
    if (next.count)
        qsort(next.items, next.count, sizeof(Application), application_order);
    for (auto& selected : app->window_selection) {
        Application refreshed{};
        for (size_t i = 0; i < next.count; ++i)
            if (application_same(&selected, &next.items[i])) {
                refreshed = next.items[i];
                break;
            }
        selected = refreshed;
    }
    std::erase_if(app->window_selection, [](const auto& entry) { return !entry.id; });
    Application selected{};
    for (const auto& entry : app->window_selection)
        if (application_same(&app->selected_application, &entry))
            selected = entry;
    if (!selected.id && !app->window_selection.empty())
        selected = app->window_selection.back();
    applications_free(&app->applications);
    app->applications = next;
    app->applications_loaded = true;
    app->selected_application = selected;
}

static const opentaskman::core::SessionInfo* selected_session(const App* app)
{
    const auto* sample = app->sessions ? app->sessions->value() : nullptr;
    if (!sample || app->selected_session_id.empty())
        return nullptr;
    const auto found = std::ranges::find(sample->data, app->selected_session_id,
                                         &opentaskman::core::SessionInfo::id);
    return found == sample->data.end() ? nullptr : &*found;
}

static auto service_key(const opentaskman::platform::Service& row)
{
    return std::pair{std::string_view(row.name), std::string_view(row.group)};
}

static const opentaskman::platform::Service* selected_service(const App* app)
{
    const auto* rows = app->services ? app->services->value() : nullptr;
    if (!rows || !app->selected_service_key)
        return nullptr;
    const auto& [name, group] = *app->selected_service_key;
    const auto found = std::ranges::find(*rows, std::pair{std::string_view(name), std::string_view(group)}, service_key);
    return found == rows->end() ? nullptr : &*found;
}

static void select_service(App* app, const opentaskman::platform::Service* row)
{
    if (row)
        app->selected_service_key.emplace(row->name, row->group);
    else
        app->selected_service_key.reset();
}

static bool apply_snapshot(App* app, opentaskman::gui::CollectedSnapshot& report)
{
    if (report.applications)
        apply_applications(app, std::exchange(*report.applications, ApplicationList{}));
    if (report.network)
        app->networking.update(std::move(*report.network));
    if (report.services) {
        app->services = std::move(report.services);
        sort_services(app);
        if (!selected_service(app))
            app->selected_service_key.reset();
    }
    if (report.sessions) {
        app->sessions = std::move(report.sessions);
        if (!selected_session(app))
            app->selected_session_id.clear();
    }
    app->performance.append(std::move(report.performance), report.captured_at, report.interval);
    if (report.host)
        app->about_dialog.set_host(*report.host);
    if (!report.system_ok) {
        snprintf(app->status, sizeof(app->status), "%s",
                 report.system.error[0] ? report.system.error : "Could not read the process list.");
        app->process_read_failed = true;
        return false;
    }
    const auto now = report.captured_at;
    auto next = std::exchange(report.system, Snapshot{});
    if (app->process_read_failed) {
        app->status[0] = '\0';
        app->process_read_failed = false;
    }
    if (app->snapshot.count)
        qsort(app->snapshot.items, app->snapshot.count, sizeof(Process), pid_order);
    bool selection_alive = false;
    const auto elapsed = std::chrono::duration<double, std::nano>(now - app->sampled_at).count();
    for (size_t i = 0; i < next.count; ++i) {
        Process *process = &next.items[i];
        process->cpu_percent = -1;
        const Process *previous = app->snapshot.count ?
            static_cast<const Process*>(bsearch(process, app->snapshot.items, app->snapshot.count,
                                               sizeof(Process), pid_order)) : nullptr;
        if (previous && same_process(process, previous) && process->has_cpu && previous->has_cpu &&
            process->cpu_ns >= previous->cpu_ns && elapsed > 0)
            process->cpu_percent = 100.0 * (process->cpu_ns - previous->cpu_ns) /
                                   elapsed;
        selection_alive |= same_process(process, &app->selected);
    }
    if (!selection_alive) {
        app->selected = Process{};
        app->process_access = {};
        app->process_access_error.reset();
        if (app->context_menu == ContextMenu::process) {
            app->context_menu = ContextMenu::none;
            app->flyout = Flyout::none;
        }
    }

    snapshot_free(&app->snapshot);
    app->snapshot = next;
    app->sampled_at = now;
    if (next.count)
        SDL_qsort_r(next.items, next.count, sizeof(Process), display_order, app);
    return true;
}

static void color(cairo_t *cr, unsigned int rgb, bool ink = false)
{
    rgb = opentaskman::gui::theme_color(rgb, opentaskman::gui::dark_theme, ink);
    cairo_set_source_rgb(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0,
                         (rgb & 255) / 255.0);
}

static void box(cairo_t *cr, double x, double y, double w, double h, unsigned int rgb)
{
    color(cr, rgb);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
}

static void label(cairo_t *cr, double x, double y, const char *value, unsigned int rgb)
{
    /* Cairo rejects malformed UTF-8, which can occur in Unix process names. */
    char safe[4096], *out = safe;
    while (*value && out < safe + sizeof(safe) - 5) {
        Uint32 code = SDL_StepUTF8(&value, NULL);
        out = SDL_UCS4ToUTF8(code < 32 || code == 127 ? ' ' : code, out);
    }
    *out = '\0';
    color(cr, rgb, true);
    cairo_move_to(cr, x, y);
    cairo_show_text(cr, safe);
}

static void right_label(cairo_t *cr, double x, double y, const char *text, unsigned int rgb)
{
    cairo_text_extents_t extents;
    cairo_text_extents(cr, text, &extents);
    label(cr, x - extents.x_advance, y, text, rgb);
}

static void panel(cairo_t *cr, int x, int y, int width, int height,
                  unsigned int background, unsigned int border)
{
    box(cr, x, y, width, height, border);
    box(cr, x + 1, y + 1, width - 2, height - 2, background);
}

static void checkmark(cairo_t* cr, int x, int y, unsigned rgb)
{
    cairo_save(cr);
    color(cr, rgb, true);
    cairo_set_line_width(cr, 1.6);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, x + 3, y + 6.5);
    cairo_line_to(cr, x + 5.5, y + 9.5);
    cairo_line_to(cr, x + 10, y + 3.5);
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void button(cairo_t *cr, int x, int y, int width, const char *name, bool active)
{
    panel(cr, x, y, width, 23, 0xffffff, 0xadadad);
    cairo_text_extents_t extents;
    cairo_text_extents(cr, name, &extents);
    label(cr, x + (width - extents.x_advance) / 2, y + 16, name,
          active ? 0x151515 : 0xa0a0a0);
}

static int visible_rows(int height)
{
    return SDL_max(0, (height - PROCESS_HEADER - FOOTER) / ROW);
}

struct ApplicationLayout {
    int top;
    int columns;
    int width;
    int height;
};

static ApplicationLayout application_layout(const App* app, int width)
{
    const int space = width - 39;
    if (app->application_view == ApplicationView::details)
        return {HEADER, 1, space, APP_ROW};
    const bool large = app->application_view == ApplicationView::large;
    const int columns = std::max(1, space / (large ? 112 : 140));
    return {58, columns, space / columns, large ? 62 : 23};
}

static int visible_applications(const App* app, int width, int height)
{
    const auto layout = application_layout(app, width);
    return SDL_max(0, (height - FOOTER - layout.top) / layout.height);
}

static void clamp_application_scroll(App* app, int width, int height)
{
    const int columns = application_layout(app, width).columns;
    const int rows = (static_cast<int>(app->applications.count) + columns - 1) / columns;
    const int last = SDL_max(0, rows - visible_applications(app, width, height));
    app->first_application = SDL_clamp(app->first_application, 0, last);
}

static std::vector<const Process*> matching_processes(const App* app)
{
    std::vector<const Process*> rows;
    for (std::size_t i = 0; i < app->snapshot.count; ++i) {
        const auto& row = app->snapshot.items[i];
        if ((app->all_users || row.owned) && SDL_strcasestr(row.name, app->process_query.c_str()))
            rows.push_back(&row);
    }
    return rows;
}

static void clamp_scroll(App* app, int height)
{
    const int last = std::max(0, static_cast<int>(matching_processes(app).size()) - visible_rows(height));
    app->first = std::clamp(app->first, 0, last);
}

static int visible_network_rows(int height)
{
    return SDL_max(0, (height - HEADER - NETWORK_FOOTER) / APP_ROW);
}

static void clamp_network_scroll(App* app, int height)
{
    const int last = SDL_max(0, static_cast<int>(app->networking.rows().size()) -
                                visible_network_rows(height));
    app->first_network = SDL_clamp(app->first_network, 0, last);
}

static const opentaskman::core::NetworkInterfaceInfo* selected_network(const App* app)
{
    const auto& rows = app->networking.rows();
    const auto row = std::ranges::find(rows, app->selected_interface, &opentaskman::core::NetworkInterfaceInfo::id);
    return row == rows.end() ? nullptr : &*row;
}

static bool select_network_row(App* app, int width, int height, int x, int y)
{
    if (app->page != NETWORKING || x < 22 || x >= width - 16 || y < HEADER ||
        y >= HEADER + visible_network_rows(height) * APP_ROW)
        return false;
    clamp_network_scroll(app, height);
    const auto index = static_cast<std::size_t>(app->first_network + (y - HEADER) / APP_ROW);
    const auto& rows = app->networking.rows();
    if (index >= rows.size())
        return false;
    app->selected_interface = rows[index].id;
    return true;
}

static void clipped_label(cairo_t* cr, int x, int y, int width, const char* text, unsigned int ink)
{
    cairo_save(cr);
    cairo_rectangle(cr, x, y - 13, width, 17);
    cairo_clip(cr);
    label(cr, x, y, text, ink);
    cairo_restore(cr);
}

using opentaskman::gui::format_bytes;

static void draw_networking(App* app, cairo_t* cr, int width, int height)
{
    const int bottom = height - NETWORK_FOOTER;
    const int state_x = width * 39 / 100;
    const int rx_x = width * 59 / 100;
    const int tx_x = width * 78 / 100;
    panel(cr, 21, 56, width - 37, bottom - 56, 0xffffff, 0xadadad);
    box(cr, 22, 57, width - 39, 19, 0xf7f7f7);
    box(cr, 22, 75, width - 39, 1, 0xd0d0d0);
    for (const int x : {state_x, rx_x, tx_x})
        box(cr, x - 5, 58, 1, 17, 0xc0c0c0);
    label(cr, 28, 70, "Interface", 0x151515);
    label(cr, state_x, 70, "State", 0x151515);
    label(cr, rx_x, 70, "Receive", 0x151515);
    label(cr, tx_x, 70, "Send", 0x151515);

    const auto& table = app->networking;
    const auto& rows = table.rows();
    const auto selected = std::find_if(rows.begin(), rows.end(), [&](const auto& entry) {
        return entry.id == app->selected_interface;
    });
    const auto active = selected != rows.end() ? selected : rows.begin();
    clamp_network_scroll(app, height);
    for (int row = 0; row < visible_network_rows(height); ++row) {
        auto index = static_cast<size_t>(app->first_network + row);
        if (index >= rows.size())
            break;
        const auto& info = rows[index];
        const bool highlighted = &info == &*active;
        const int y = HEADER + row * APP_ROW;
        const unsigned int ink = highlighted ? 0xffffff : 0x151515;
        if (highlighted)
            box(cr, 22, y, width - 39, APP_ROW, 0x0a64ad);
        clipped_label(cr, 28, y + 13, state_x - 35, info.name.c_str(), ink);
        label(cr, state_x, y + 13, !info.operational ? "—" : *info.operational ? "Up" : "Down", ink);
        char amount[32];
        format_bytes(amount, sizeof(amount), table.rates()[index].receive_bytes_per_second, true);
        clipped_label(cr, rx_x, y + 13, tx_x - rx_x - 5, amount, ink);
        format_bytes(amount, sizeof(amount), table.rates()[index].transmit_bytes_per_second, true);
        clipped_label(cr, tx_x, y + 13, width - tx_x - 16, amount, ink);
    }

    if (table.error()) {
        const auto& error = *table.error();
        std::string message = table.loaded() ? "Last sample · " : "";
        if (error.code == opentaskman::core::ErrorCode::permission_denied)
            message += "Permission denied reading network statistics.";
        else if (error.code == opentaskman::core::ErrorCode::unsupported)
            message += error.detail;
        else
            message += "Could not read network statistics.";
        clipped_label(cr, 28, rows.empty() ? HEADER + 17 : bottom + 17,
                      width - 50, message.c_str(), 0x666666);
    } else if (rows.empty()) {
        label(cr, 28, HEADER + 17, table.loaded() ? "No network interfaces." : "Collecting network statistics…", 0x666666);
    }

    if (active == rows.end())
        return;
    int y = bottom + (table.error() ? 32 : 17);
    char receive[32], send[32], totals[104];
    std::optional<double> rx, tx;
    if (active->counters && active->counters->received_bytes)
        rx = static_cast<double>(*active->counters->received_bytes);
    if (active->counters && active->counters->transmitted_bytes)
        tx = static_cast<double>(*active->counters->transmitted_bytes);
    format_bytes(receive, sizeof(receive), rx);
    format_bytes(send, sizeof(send), tx);
    snprintf(totals, sizeof(totals), "Total received: %s     Total sent: %s", receive, send);
    clipped_label(cr, 23, y, width - 42, totals, 0x151515);
    y += 15;
    if (!active->addresses || active->addresses->empty()) {
        label(cr, 23, y, active->addresses ? "IP addresses: none" : "IP addresses: —", 0x151515);
        return;
    }
    for (const auto& address : *active->addresses) {
        if (y > height - 32)
            break;
        auto display = address.address;
        if (address.prefix_length)
            display += "/" + std::to_string(*address.prefix_length);
        clipped_label(cr, 23, y, width - 42, display.c_str(), 0x151515);
        y += 15;
    }
}

static void group(cairo_t *cr, int x, int y, int w, int h, const char *name)
{
    panel(cr, x, y + 7, w, h - 7, 0xe4e4e4, 0xb0b0b0);
    cairo_text_extents_t extents;
    cairo_text_extents(cr, name, &extents);
    box(cr, x + 7, y, extents.x_advance + 6, 14, 0xe4e4e4);
    label(cr, x + 10, y + 11, name, 0x204889);
}

using opentaskman::gui::PerformanceHistory;
using opentaskman::gui::PerformancePoint;
using opentaskman::gui::RefreshRate;

template<class Metric, class Kernel>
static void graph(cairo_t* cr, int x, int y, int width, int height,
                  const PerformanceHistory& history, Metric metric, Kernel kernel, bool show_kernel)
{
    box(cr, x, y, width, height, 0x000000);
    color(cr, 0x408040);
    for (int i = 0; i < width; i += 8)
        for (int j = 0; j < height; j += 2)
            cairo_rectangle(cr, x + i, y + j, 1, 1);
    for (int j = 10; j < height; j += 10)
        for (int i = 0; i < width; i += 2)
            cairo_rectangle(cr, x + i, y + j, 1, 1);
    cairo_fill(cr);

    const auto& points = history.points();
    if (points.empty())
        return;
    const auto end = points.back().at;
    const std::chrono::duration<double> elapsed = end - points.front().at;
    const std::chrono::duration<double> desired =
        points.back().interval * static_cast<int>(PerformanceHistory::capacity - 1);
    const auto span = std::max(elapsed, desired);
    const auto trace = [&](auto read, unsigned ink) {
        color(cr, ink);
        cairo_set_line_width(cr, 1);
        const PerformancePoint* previous = nullptr;
        for (const auto& point : points) {
            const auto value = read(point);
            if (!value) {
                previous = nullptr;
                continue;
            }
            const auto age = std::chrono::duration<double>(end - point.at);
            const double point_x = x + (1 - age / span) * (width - 2.0);
            const double point_y = y + height - 1 - (height - 2.0) * *value / 100;
            if (previous && point.at - previous->at <= 2 * std::max(point.interval, previous->interval))
                cairo_line_to(cr, point_x, point_y);
            else {
                cairo_move_to(cr, point_x, point_y);
                cairo_rel_line_to(cr, 0.75, 0);
                cairo_move_to(cr, point_x, point_y);
            }
            previous = &point;
        }
        cairo_stroke(cr);
    };
    trace(metric, 0x00ff00);
    if (show_kernel)
        trace(kernel, 0xff3b30);
}

static std::optional<double> cpu_point(const PerformancePoint& point) { return point.cpu; }
static std::optional<double> kernel_point(const PerformancePoint& point) { return point.cpu_kernel; }

static auto core_point(std::uint32_t cpu, bool kernel = false)
{
    return [cpu, kernel](const PerformancePoint& point) -> std::optional<double> {
        const auto& values = kernel ? point.core_kernels : point.cores;
        const auto entry = values.find(cpu);
        return entry == values.end() ? std::nullopt : entry->second;
    };
}
static std::optional<double> memory_point(const PerformancePoint& point) { return point.memory; }

static void meter(cairo_t* cr, int x, int y, int width, int height, std::optional<double> value,
                  std::optional<std::uint64_t> bytes)
{
    box(cr, x, y, width, height, 0x000000);
    char text[24];
    if (!value)
        snprintf(text, sizeof(text), "—");
    else if (bytes)
        format_bytes(text, sizeof(text), static_cast<double>(*bytes));
    else
        snprintf(text, sizeof(text), "%.0f%%", *value);
    const int bar_space = std::max(0, height - 20);
    const int bars = bar_space / 4;
    const int filled = static_cast<int>(std::clamp(value.value_or(0.0), 0.0, 100.0) * bar_space / 400);
    for (int i = 0; i < bars; ++i)
        box(cr, x + width / 4, y + height - 19 - i * 4, width / 2, 2, i < filled ? 0x00ff00 : 0x505050);
    cairo_text_extents_t extents;
    cairo_text_extents(cr, text, &extents);
    label(cr, x + (width - extents.x_advance) / 2, y + height - 5, text, 0x00ff00);
}

static auto cpu_history_layout(const App* app, int width, int height)
{
    return opentaskman::gui::cpu_history_layout(width, height,
        app->per_cpu_history ? static_cast<int>(app->performance.core_ids().size()) : 0);
}

static void draw_overview_cpu(App* app, cairo_t* cr, int width, int y,
                              const opentaskman::gui::CpuHistoryLayout& layout)
{
    const int h = layout.cpu_height;
    const auto& ids = app->performance.core_ids();
    if (!app->per_cpu_history || ids.empty()) {
        group(cr, 126, y, width - 144, h, "CPU usage history");
        graph(cr, 138, y + 17, width - 169, h - 24, app->performance,
              cpu_point, kernel_point, app->show_kernel);
        if (app->per_cpu_history)
            label(cr, 144, y + 31, "Per-CPU statistics unavailable", 0xcccccc);
        return;
    }

    app->history_cpu_row = SDL_clamp(app->history_cpu_row, 0, layout.last_scroll_row());
    const auto first = static_cast<size_t>(app->history_cpu_row * layout.columns);
    const auto last = std::min(ids.size(), first + static_cast<size_t>(layout.columns * layout.rows));
    char caption[64];
    snprintf(caption, sizeof(caption), "CPU usage history (%zu–%zu of %zu)", first + 1, last, ids.size());
    group(cr, 126, y, width - 144, h, caption);
    const int chart_width = (width - 169) / layout.columns;
    const int chart_height = (h - 24 - (layout.rows - 1) * layout.gap) / layout.rows;
    for (size_t i = first; i < last; ++i) {
        const auto id = ids[i];
        const int offset = static_cast<int>(i - first);
        const int x = 138 + offset % layout.columns * chart_width;
        const int top = y + 17 + offset / layout.columns * (chart_height + layout.gap);
        graph(cr, x, top, chart_width - layout.gap, chart_height, app->performance,
              core_point(id), core_point(id, true), app->show_kernel);
        char tag[24];
        snprintf(tag, sizeof(tag), "%u", id);
        label(cr, x + 3, top + 12, tag, 0xe0e0e0);
    }
}

static void draw_performance(App* app, cairo_t* cr, int width, int height)
{
    char interval[32];
    const auto milliseconds = opentaskman::gui::refresh_interval(app->refresh.rate()).count();
    if (app->refresh.paused())
        snprintf(interval, sizeof(interval), "Paused");
    else
        snprintf(interval, sizeof(interval), "Interval: %.1f s", milliseconds / 1000.0);
    right_label(cr, width - 23, 66, interval, 0x666666);
    if (app->show_kernel)
        label(cr, 24, 66, "Kernel", 0xb12b21);
    const auto& points = app->performance.points();
    const auto& latest = app->performance.latest();
    const auto layout = cpu_history_layout(app, width, height);
    const int total_height = height - 275;
    for (int i = 0; i < 2; ++i) {
        const int h = i == 0 ? layout.cpu_height : total_height - layout.cpu_height;
        const int y = i == 0 ? 78 : 86 + layout.cpu_height;
        const auto metric = i == 0 ? cpu_point : memory_point;
        group(cr, 23, y, 90, h, i == 0 ? "CPU usage" : "Mem usage");
        meter(cr, 34, y + 17, 68, h - 24, points.empty() ? std::nullopt : metric(points.back()),
              i == 0 ? std::nullopt : latest.memory.physical_used_bytes);
        if (i == 0) {
            draw_overview_cpu(app, cr, width, y, layout);
        } else {
            group(cr, 126, y, width - 144, h, "Memory usage history");
            graph(cr, 138, y + 17, width - 169, h - 24, app->performance,
                  memory_point, kernel_point, false);
        }
    }
    const int swap_y = 96 + total_height;
    char used[24], total[24], summary[90];
    format_bytes(used, sizeof(used), latest.swap.used_bytes);
    format_bytes(total, sizeof(total), latest.swap.total_bytes);
    snprintf(summary, sizeof(summary), "%s used: %s / %s",
             latest.swap_kind == opentaskman::gui::SwapKind::pagefile ? "Pagefile" : "Swap", used, total);
    label(cr, 24, swap_y + 12, summary, 0x151515);

    const int y = swap_y + 19, half = std::min(168, (width - 62) / 2);
    const int right = 37 + half;
    group(cr, 23, y, half, 60, "Totals");
    group(cr, right, y, half + 6, 60, "Physical memory");
    group(cr, 23, y + 66, half, 60, "Commit charge");
    group(cr, right, y + 66, half + 6, 60, "Kernel memory");

    const char* const labels[][3] = {
        {"Handles", "Threads", "Processes"},
        {"Total", "Available", "System Cache"},
        {"Total", "Limit", "Peak"},
        {"Total", "Paged", "Nonpaged"}
    };
    for (int group_index = 0; group_index < 4; ++group_index) {
        const int x = group_index % 2 == 0 ? 32 : right + 9;
        const int top = group_index < 2 ? y : y + 66;
        for (int row = 0; row < 3; ++row) {
            const int baseline = top + 24 + row * 14;
            label(cr, x, baseline, labels[group_index][row], 0x151515);
            std::optional<std::uint64_t> number;
            const auto& snapshot = app->snapshot;
            if (group_index == 0) {
                if (row == 2 && app->sampled_at.time_since_epoch().count())
                    number = snapshot.count;
                else if (row < 2 && snapshot.has_extended_memory)
                    number = row == 0 ? snapshot.handles : snapshot.threads;
            } else if (group_index == 1 && row < 2) {
                const auto& memory = latest.memory;
                const auto total_bytes = memory.physical_total_bytes;
                if (row == 0 && total_bytes)
                    number = *total_bytes;
                else if (row == 1 && total_bytes && memory.physical_used_bytes &&
                         *memory.physical_used_bytes <= *total_bytes)
                    number = *total_bytes - *memory.physical_used_bytes;
            } else if (snapshot.has_extended_memory) {
                number = group_index == 1 ? snapshot.cache :
                         group_index == 2 ? snapshot.commit[row] : snapshot.kernel[row];
            }
            char text[32];
            if (group_index != 0)
                format_bytes(text, sizeof(text), number);
            else if (number)
                snprintf(text, sizeof(text), "%llu", static_cast<unsigned long long>(*number));
            else
                snprintf(text, sizeof(text), "—");
            right_label(cr, x + half - 20, baseline, text, 0x151515);
        }
    }
}

static constexpr const char* column_names[COLUMN_COUNT] = {
    "Image Name", "PID", "CPU", "CPU Time", "Mem Usage"
};

struct Column { int x; int width; };

static std::array<Column, COLUMN_COUNT> process_columns(const App* app, int window_width)
{
    constexpr int sizes[] = {0, 50, 36, 68, 92};
    int name_width = window_width - 39;
    for (int column = BY_PID; column <= BY_MEMORY; ++column)
        if (app->visible_columns[column])
            name_width -= sizes[column];
    name_width = std::min(name_width, 124);
    std::array<Column, COLUMN_COUNT> columns{};
    int x = 22;
    for (int column = BY_NAME; column <= BY_MEMORY; ++column) {
        if (app->visible_columns[column]) {
            const int width = column == BY_NAME ? name_width : sizes[column];
            columns[column] = {x, width};
            x += width;
        }
    }
    return columns;
}

static void app_icon(cairo_t* cr, int x, int y, int size)
{
    panel(cr, x, y, size, size - 2, 0xf0f4fa, 0x546878);
    box(cr, x + 1, y + 1, size - 2, size / 4, 0x386d9d);
    box(cr, x + 3, y + size / 2, size / 4, 1, 0x507487);
}

static void draw_applications(App* app, cairo_t* cr, int width, int height)
{
    const auto layout = application_layout(app, width);
    const bool details = app->application_view == ApplicationView::details;
    const bool large = app->application_view == ApplicationView::large;
    const int status_x = std::min(width - 124, 276);
    if (details) {
        box(cr, 22, 57, width - 39, 19, 0xeaeaea);
        box(cr, 22, 75, width - 39, 1, 0xd0d0d0);
        label(cr, 28, 70, "Task", 0x151515);
        box(cr, status_x, 58, 1, 17, 0xc0c0c0);
        label(cr, status_x + 8, 70, "Status", 0x151515);
    }
    clamp_application_scroll(app, width, height);
    for (int row = 0; row < visible_applications(app, width, height); ++row) {
        for (int col = 0; col < layout.columns; ++col) {
            const auto index = static_cast<size_t>((app->first_application + row) * layout.columns + col);
            if (index >= app->applications.count)
                break;
            const auto* entry = &app->applications.items[index];
            const int x = 22 + col * layout.width, y = layout.top + row * layout.height;
            const bool selected = window_selected(app, *entry);
            const auto ink = selected ? 0xffffff : 0x151515;
            if (selected)
                box(cr, x, y, layout.width, layout.height, 0x0a64ad);
            if (large) {
                app_icon(cr, x + (layout.width - 31) / 2, y + 6, 31);
                clipped_label(cr, x + 5, y + 52, layout.width - 10, entry->title, ink);
            } else {
                app_icon(cr, x + 4, y + 3, 13);
                clipped_label(cr, x + 21, y + 13, details ? status_x - 44 : layout.width - 25,
                              entry->title, ink);
                if (details)
                    label(cr, status_x + 8, y + 13, entry->hung ? "Not Responding" : "Running", ink);
            }
        }
    }
    if (!app->applications.available)
        label(cr, 28, layout.top + 15, app->applications_loaded ?
              "Window list unavailable in this session." : "Collecting application windows…", 0x666666);
}

enum class MenuAction {
    separator, new_task, exit_app, always_on_top, minimize_on_use, hide_minimized, show_16bit,
    new_refresh, speed_menu, cpu_menu, column_menu, kernel_times, cpu, per_cpu, theme_menu, theme_system, theme_light, theme_dark,
    large_icons, small_icons, details, help, about,
    tile_h, tile_v, minimize, maximize, cascade, bring, switch_to, end_task, go_to_process,
    end_process, end_tree, debug, priority_menu, affinity, debug_channels, copy_session_user, copy_session_id, copy_service_name, copy_service_pid, interface_up, interface_down,
    low, below_normal, normal, above_normal, high, realtime,
    faster, regular, slower, very_slow, pause, col_name, col_pid, col_cpu, col_time, col_memory
};

struct MenuItem { const char* label; MenuAction action; };
using Action = MenuAction;
static constexpr MenuItem file_items[] = {
    {"New Task (Run...)", Action::new_task}, {"", Action::separator}, {"Exit Task Manager", Action::exit_app}
};
static constexpr MenuItem option_items[] = {
    {"Always on Top", Action::always_on_top}, {"Minimize On Use", Action::minimize_on_use},
    {"Hide When Minimized", Action::hide_minimized}, {"Show 16-bit tasks", Action::show_16bit}
};
static constexpr MenuItem view_app_items[] = {
    {"Refresh Now", Action::new_refresh}, {"Update Speed", Action::speed_menu}, {"", Action::separator},
    {"Large Icons", Action::large_icons}, {"Small Icons", Action::small_icons}, {"Details", Action::details},
    {"", Action::separator}, {"Theme", Action::theme_menu}
};
static constexpr MenuItem view_process_items[] = {
    {"Refresh Now", Action::new_refresh}, {"Update Speed", Action::speed_menu}, {"", Action::separator},
    {"Select Columns...", Action::column_menu},
    {"", Action::separator}, {"Theme", Action::theme_menu}
};
static constexpr MenuItem view_performance_items[] = {
    {"Refresh Now", Action::new_refresh}, {"Update Speed", Action::speed_menu}, {"", Action::separator},
    {"CPU History", Action::cpu_menu}, {"Show Kernel Times", Action::kernel_times},
    {"", Action::separator}, {"Theme", Action::theme_menu}
};
static constexpr MenuItem view_network_items[] = {
    {"Refresh Now", Action::new_refresh}, {"Update Speed", Action::speed_menu},
    {"", Action::separator}, {"Theme", Action::theme_menu}
};
static constexpr MenuItem theme_items[] = {
    {"System", Action::theme_system}, {"Light", Action::theme_light}, {"Dark", Action::theme_dark}
};
static constexpr MenuItem help_items[] = {{"Contents", Action::help}, {"About OpenTaskMan", Action::about}};
static constexpr MenuItem window_items[] = {
    {"Tile Horizontally", Action::tile_h}, {"Tile Vertically", Action::tile_v}, {"Minimize", Action::minimize},
    {"Maximize", Action::maximize}, {"Cascade", Action::cascade}, {"Bring To Front", Action::bring}
};
static constexpr MenuItem application_context[] = {
    {"Switch To", Action::switch_to}, {"Bring To Front", Action::bring}, {"", Action::separator},
    {"Tile Horizontally", Action::tile_h}, {"Tile Vertically", Action::tile_v}, {"Minimize", Action::minimize},
    {"Maximize", Action::maximize}, {"Cascade", Action::cascade}, {"", Action::separator},
    {"End Task", Action::end_task}, {"Go To Process", Action::go_to_process}
};
static constexpr MenuItem application_background[] = {
    {"New Task (Run...)", Action::new_task}, {"", Action::separator}, {"Large Icons", Action::large_icons},
    {"Small Icons", Action::small_icons}, {"Details", Action::details}
};
static constexpr MenuItem process_context[] = {
    {"End Process", Action::end_process}, {"End Process Tree", Action::end_tree}, {"Debug", Action::debug},
    {"", Action::separator}, {"Set Priority", Action::priority_menu}, {"Set Affinity...", Action::affinity},
    {"Edit Debug Channels...", Action::debug_channels}
};
static constexpr MenuItem session_context[] = {
    {"Copy User Name", Action::copy_session_user}, {"Copy Session ID", Action::copy_session_id},
    {"", Action::separator}, {"Refresh Now", Action::new_refresh}
};
static constexpr MenuItem network_context[] = {
    {"Bring Interface Up", Action::interface_up}, {"Bring Interface Down", Action::interface_down},
    {"", Action::separator}, {"Refresh Now", Action::new_refresh}
};
static constexpr MenuItem service_context[] = {
    {"Copy Service Name", Action::copy_service_name}, {"Copy PID", Action::copy_service_pid},
    {"", Action::separator}, {"Refresh Now", Action::new_refresh}
};
static constexpr MenuItem speed_items[] = {
    {"High (0.5 s)", Action::faster}, {"Normal (1 s)", Action::regular}, {"Low (2 s)", Action::slower},
    {"Very low (5 s)", Action::very_slow}, {"Paused", Action::pause}
};
static constexpr MenuItem cpu_items[] = {
    {"One Graph, All CPUs", Action::cpu}, {"One Graph per CPU", Action::per_cpu}
};
static constexpr MenuItem column_items[] = {
    {column_names[BY_NAME], Action::col_name}, {column_names[BY_PID], Action::col_pid},
    {column_names[BY_CPU], Action::col_cpu}, {column_names[BY_TIME], Action::col_time},
    {column_names[BY_MEMORY], Action::col_memory}
};
static constexpr MenuItem priority_items[] = {
    {"Realtime", Action::realtime}, {"High", Action::high}, {"Above Normal", Action::above_normal},
    {"Normal", Action::normal}, {"Below Normal", Action::below_normal}, {"Low", Action::low}
};
static constexpr RefreshRate refresh_rates[] = {
    RefreshRate::fast, RefreshRate::normal, RefreshRate::slow, RefreshRate::very_slow
};
struct MenuBarItem { int id, x, width; };
static constexpr MenuBarItem application_menu_bar[] = {
    {1, 0, 34}, {2, 34, 55}, {3, 89, 38}, {5, 127, 63}, {4, 190, 40}
};
static constexpr MenuBarItem other_menu_bar[] = {
    {1, 0, 34}, {2, 34, 55}, {3, 89, 38}, {4, 127, 45}
};

static std::span<const MenuBarItem> menu_bar(int page)
{
    if (page == APPLICATIONS)
        return application_menu_bar;
    return other_menu_bar;
}

static int menu_position(int index, int page)
{
    for (const auto& item : menu_bar(page))
        if (item.id == index + 1)
            return item.x;
    return 0;
}

static std::span<const MenuItem> main_menu(const App* app)
{
    switch (app->context_menu) {
    case ContextMenu::process: return process_context;
    case ContextMenu::application: return application_context;
    case ContextMenu::application_background: return application_background;
    case ContextMenu::session: return session_context;
    case ContextMenu::service: return service_context;
    case ContextMenu::network: return network_context;
    case ContextMenu::none: break;
    }
    switch (app->menu) {
    case 1: return file_items;
    case 2: return app->page == PROCESSES ? std::span<const MenuItem>{option_items} :
                                           std::span<const MenuItem>{option_items}.first(3);
    case 3:
        if (app->page == APPLICATIONS) return view_app_items;
        if (app->page == PROCESSES) return view_process_items;
        if (app->page == PERFORMANCE) return view_performance_items;
        return view_network_items;
    case 4: return help_items;
    case 5: return window_items;
    default: return {};
    }
}

static std::span<const MenuItem> child_menu(Flyout flyout)
{
    switch (flyout) {
    case Flyout::speed: return speed_items;
    case Flyout::cpu: return cpu_items;
    case Flyout::columns: return column_items;
    case Flyout::priority: return priority_items;
    case Flyout::theme: return theme_items;
    default: return {};
    }
}

static Flyout child_of(Action action)
{
    switch (action) {
    case Action::speed_menu: return Flyout::speed;
    case Action::cpu_menu: return Flyout::cpu;
    case Action::column_menu: return Flyout::columns;
    case Action::priority_menu: return Flyout::priority;
    case Action::theme_menu: return Flyout::theme;
    default: return Flyout::none;
    }
}

static bool menu_enabled(const App* app, Action action)
{
    switch (action) {
    case Action::tile_h:
    case Action::tile_v:
    case Action::cascade:
        return !app->window_selection.empty() && std::ranges::all_of(app->window_selection,
            [](const auto& entry) { return entry.can_arrange; });
    case Action::affinity:
#if defined(__APPLE__) || defined(OPENTASKMAN_BSD)
        return false;
#else
        return app->page == PROCESSES && app->selected.has_identity;
#endif
    case Action::separator: return false;
    case Action::debug:
#if defined(__APPLE__) || defined(OPENTASKMAN_BSD)
        return false;
#else
        return app->page == PROCESSES && app->selected.has_identity && !app->process_access_error;
#endif
    case Action::debug_channels:
        return menu_enabled(app, Action::debug) && app->debug_channels_available;
    case Action::realtime:
#ifdef OPENTASKMAN_BSD
        return false;
#else
        return process_action_available(app, Capability::set_process_priority);
#endif
    case Action::show_16bit:
    case Action::col_name: return false;
    case Action::switch_to:
    case Action::bring: return app->selected_application.can_switch;
    case Action::end_task: return app->selected_application.can_close;
    case Action::minimize:
    case Action::maximize:
        return !app->window_selection.empty() && std::ranges::all_of(app->window_selection,
            [action](const auto& entry) {
                return action == Action::minimize ? entry.can_minimize : entry.can_maximize;
            });
    case Action::go_to_process: return app->selected_application.pid != 0;
    case Action::interface_up:
    case Action::interface_down: return selected_network(app) && !app->networking.error();
    case Action::copy_service_name: return selected_service(app) != nullptr;
    case Action::copy_service_pid: {
        const auto* row = selected_service(app);
        return row && row->pid;
    }
    case Action::copy_session_id: return selected_session(app) != nullptr;
    case Action::copy_session_user: {
        const auto* row = selected_session(app);
        return row && row->user && !row->user->name.empty();
    }
    case Action::end_tree:
    case Action::end_process: return process_action_available(app, Capability::terminate_process);
    case Action::priority_menu: return app->page == PROCESSES &&
                                        process_action_available(app, Capability::set_process_priority);
    default: return true;
    }
}

static constexpr std::array priority_values = {ProcessPriority::low, ProcessPriority::below_normal,
                                               ProcessPriority::normal, ProcessPriority::above_normal,
                                               ProcessPriority::high, ProcessPriority::realtime};

static bool menu_checked(const App* app, Action action)
{
    if (action >= Action::low && action <= Action::realtime)
        return app->selected_priority == priority_values[static_cast<int>(action) - static_cast<int>(Action::low)];
    if (action >= Action::faster && action <= Action::very_slow)
        return !app->refresh.paused() && app->refresh.rate() ==
                refresh_rates[static_cast<int>(action) - static_cast<int>(Action::faster)];
    if (action >= Action::col_name && action <= Action::col_memory)
        return app->visible_columns[static_cast<int>(action) - static_cast<int>(Action::col_name)];
    switch (action) {
    case Action::always_on_top: return app->always_on_top;
    case Action::minimize_on_use: return app->minimize_on_use;
    case Action::hide_minimized: return app->tray != nullptr;
    case Action::large_icons: return app->application_view == ApplicationView::large;
    case Action::small_icons: return app->application_view == ApplicationView::small;
    case Action::details: return app->application_view == ApplicationView::details;
    case Action::pause: return app->refresh.paused();
    case Action::theme_system: return app->theme == Theme::system;
    case Action::theme_light: return app->theme == Theme::light;
    case Action::theme_dark: return app->theme == Theme::dark;
    case Action::cpu: return !app->per_cpu_history;
    case Action::per_cpu: return app->per_cpu_history;
    case Action::kernel_times: return app->show_kernel;
    default: return false;
    }
}

constexpr int menu_row = 19;

struct Popup {
    std::span<const MenuItem> entries;
    int x, y, width;

    [[nodiscard]] int row_top(int row) const
    {
        int position = y + 2;
        for (int i = 0; i < row; ++i)
            position += entries[i].action == Action::separator ? 6 : menu_row;
        return position;
    }
    [[nodiscard]] int height() const { return row_top(static_cast<int>(entries.size())) - y + 2; }
    [[nodiscard]] int hit(int px, int py) const
    {
        if (px < x || px >= x + width || py < y + 2 || py >= y + height() - 2)
            return -1;
        for (int i = 0; i < static_cast<int>(entries.size()); ++i)
            if (py < row_top(i + 1))
                return i;
        return -1;
    }
};

static Popup root_popup(const App* app, int width, int height)
{
    const auto entries = main_menu(app);
    if (app->context_menu != ContextMenu::none) {
        constexpr int w = 170;
        Popup popup{entries, SDL_clamp(app->context_x, 0, width - w), 0, w};
        popup.y = SDL_clamp(app->context_y, 20, height - popup.height());
        return popup;
    }
    return {entries, app->menu ? menu_position(app->menu - 1, app->page) : 0, 19, 150};
}

static Popup child_popup(const Popup& root, Flyout flyout, int width, int height)
{
    const auto entries = child_menu(flyout);
    constexpr int w = 136;
    int row = 0;
    while (row < static_cast<int>(root.entries.size()) && child_of(root.entries[row].action) != flyout)
        ++row;
    const int x = root.x + root.width + w - 1 > width && root.x >= w - 1 ?
                  root.x - w + 1 : std::min(root.x + root.width - 1, width - w);
    Popup popup{entries, x, 0, w};
    popup.y = SDL_clamp(root.row_top(row), 19, height - popup.height());
    return popup;
}

static void draw_popup(const App* app, cairo_t* cr, const Popup& popup, int highlight)
{
    if (popup.entries.empty())
        return;
    panel(cr, popup.x, popup.y, popup.width, popup.height(), 0xfafafa, 0x959595);
    for (int i = 0; i < static_cast<int>(popup.entries.size()); ++i) {
        const auto& item = popup.entries[i];
        const int y = popup.row_top(i);
        if (item.action == Action::separator) {
            box(cr, popup.x + 4, y + 3, popup.width - 8, 1, 0xbdbdbd);
            continue;
        }
        const bool enabled = menu_enabled(app, item.action);
        if (enabled && (i == highlight || (app->flyout != Flyout::none && child_of(item.action) == app->flyout)))
            box(cr, popup.x + 1, y, popup.width - 2, menu_row, 0xc9d9e7);
        const unsigned ink = enabled ? 0x151515 : 0x929292;
        label(cr, popup.x + 17, y + 13, item.label, ink);
        if (menu_checked(app, item.action)) {
            color(cr, ink);
            cairo_arc(cr, popup.x + 8, y + 9, 2, 0, 6.284);
            cairo_fill(cr);
        }
        if (child_of(item.action) != Flyout::none) {
            color(cr, ink);
            cairo_move_to(cr, popup.x + popup.width - 10, y + 5);
            cairo_rel_line_to(cr, 4, 4);
            cairo_rel_line_to(cr, -4, 4);
            cairo_close_path(cr);
            cairo_fill(cr);
        }
    }
}

static int visible_session_rows(int height)
{
    return std::max(0, (height - 46 - HEADER) / APP_ROW);
}

static void scroll_sessions(App* app, int height, int delta)
{
    const auto* sample = app->sessions ? app->sessions->value() : nullptr;
    const auto count = sample ? static_cast<int>(sample->data.size()) : 0;
    app->first_session = std::clamp(app->first_session + delta, 0,
                                    std::max(0, count - visible_session_rows(height)));
}

static bool select_session_row(App* app, int width, int height, int x, int y)
{
    if (app->page != SESSIONS || x < 22 || x >= width - 16 || y < HEADER ||
        y >= HEADER + visible_session_rows(height) * APP_ROW)
        return false;
    scroll_sessions(app, height, 0);
    const auto* sample = app->sessions ? app->sessions->value() : nullptr;
    const auto row = static_cast<std::size_t>(app->first_session + (y - HEADER) / APP_ROW);
    app->selected_session_id = sample && row < sample->data.size() ? sample->data[row].id : std::string{};
    return !app->selected_session_id.empty();
}

static void move_session_selection(App* app, int height, SDL_Keycode key)
{
    const auto* sample = app->sessions ? app->sessions->value() : nullptr;
    if (!sample || sample->data.empty())
        return;
    const auto current = std::ranges::find(sample->data, app->selected_session_id,
                                          &opentaskman::core::SessionInfo::id);
    const int last = static_cast<int>(sample->data.size()) - 1;
    const int index = current == sample->data.end() ? app->first_session :
                      static_cast<int>(current - sample->data.begin());
    const int next = key == SDLK_HOME ? 0 : key == SDLK_END ? last :
        current == sample->data.end() ? index : SDL_clamp(index + (key == SDLK_UP ? -1 : 1), 0, last);
    app->selected_session_id = sample->data[static_cast<std::size_t>(next)].id;
    const int visible = visible_session_rows(height);
    if (visible)
        app->first_session = SDL_clamp(app->first_session, std::max(0, next - visible + 1), next);
}

static const char* session_state_label(std::optional<opentaskman::core::SessionState> state)
{
    using opentaskman::core::SessionState;
    if (!state)
        return "—";
    switch (*state) {
    case SessionState::active: return "Active";
    case SessionState::connected: return "Connected";
    case SessionState::disconnected: return "Disconnected";
    case SessionState::idle: return "Idle";
    }
    return "—";
}

static void draw_sessions(App* app, cairo_t* cr, int width, int height)
{
    const int bottom = height - 46;
    const int user = width / 3;
    const int state = width * 2 / 3;
    panel(cr, 21, 56, width - 37, bottom - 56, 0xffffff, 0xadadad);
    box(cr, 22, 57, width - 39, 19, 0xeaeaea);
    label(cr, 27, 70, "Session ID", 0x151515);
    label(cr, user, 70, "User", 0x151515);
    label(cr, state, 70, "State", 0x151515);
    scroll_sessions(app, height, 0);
    const auto* sample = app->sessions ? app->sessions->value() : nullptr;
    if (!sample || sample->data.empty()) {
        const auto* error = app->sessions ? app->sessions->error() : nullptr;
        const char* text = error ? error->detail.c_str() : sample ? "No login sessions reported." :
                                                                 "Collecting login sessions…";
        clipped_label(cr, 27, HEADER + 14, width - 50, text, 0x666666);
        return;
    }
    const auto& rows = sample->data;
    const int last = std::min(static_cast<int>(rows.size()), app->first_session + visible_session_rows(height));
    for (int i = app->first_session; i < last; ++i) {
        const auto& row = rows[static_cast<std::size_t>(i)];
        const int y = HEADER + (i - app->first_session) * APP_ROW;
        const int baseline = y + 13;
        const bool selected = row.id == app->selected_session_id;
        const unsigned ink = selected ? 0xffffff : 0x151515;
        if (selected)
            box(cr, 22, y, width - 39, APP_ROW, 0x0a64ad);
        clipped_label(cr, 27, baseline, user - 32, row.id.c_str(), ink);
        clipped_label(cr, user, baseline, state - user - 5, row.user ? row.user->name.c_str() : "—", ink);
        clipped_label(cr, state, baseline, width - state - 21, session_state_label(row.state), ink);
    }
}

static void sort_services(App* app)
{
    auto* rows = app->services ? app->services->value() : nullptr;
    if (!rows)
        return;
    std::ranges::sort(*rows, [order = app->service_sort](const auto& a, const auto& b) {
        if (order && a.pid != b.pid) {
            if (!a.pid || !b.pid)
                return a.pid != 0;
            return order > 0 ? a.pid < b.pid : a.pid > b.pid;
        }
        return a.name < b.name;
    });
}

static void scroll_services(App* app, int height, int delta)
{
    const auto* rows = app->services ? app->services->value() : nullptr;
    const int count = rows ? static_cast<int>(rows->size()) : 0;
    app->first_service = std::clamp(app->first_service + delta, 0,
                                  std::max(0, count - visible_session_rows(height)));
}

static bool select_service_row(App* app, int width, int height, int x, int y)
{
    if (app->page != SERVICES || x < 22 || x >= width - 16 || y < HEADER ||
        y >= HEADER + visible_session_rows(height) * APP_ROW)
        return false;
    scroll_services(app, height, 0);
    const auto* rows = app->services ? app->services->value() : nullptr;
    const auto index = static_cast<std::size_t>(app->first_service + (y - HEADER) / APP_ROW);
    select_service(app, rows && index < rows->size() ? &(*rows)[index] : nullptr);
    return selected_service(app) != nullptr;
}

static void move_service_selection(App* app, int height, SDL_Keycode key)
{
    const auto* rows = app->services ? app->services->value() : nullptr;
    if (!rows || rows->empty())
        return;
    const auto* current = selected_service(app);
    scroll_services(app, height, 0);
    const int last = static_cast<int>(rows->size()) - 1;
    const int index = current ? static_cast<int>(current - rows->data()) : app->first_service;
    const int next = key == SDLK_HOME ? 0 : key == SDLK_END ? last :
                     current ? std::clamp(index + (key == SDLK_DOWN ? 1 : -1), 0, last) : index;
    select_service(app, &(*rows)[next]);
    if (const int visible = visible_session_rows(height); visible > 0)
        app->first_service = std::clamp(app->first_service, std::max(0, next - visible + 1), next);
}

static void service_cell(cairo_t* cr, int x, int y, int width, const char* text, unsigned ink)
{
    std::string safe;
    std::vector<std::size_t> ends{0};
    while (*text) {
        char bytes[5];
        const auto code = SDL_StepUTF8(&text, nullptr);
        safe.append(bytes, SDL_UCS4ToUTF8(code < 32 ? ' ' : code, bytes));
        ends.push_back(safe.size());
    }
    const auto fits = [cr, width](const std::string& value) {
        cairo_text_extents_t extents{};
        cairo_text_extents(cr, value.c_str(), &extents);
        return std::max(extents.x_advance, extents.x_bearing + extents.width) <= width;
    };
    if (!fits(safe)) {
        auto first = ends.begin();
        auto last = ends.end();
        while (first != last) {
            const auto mid = first + (last - first) / 2;
            if (fits(safe.substr(0, *mid) + "…"))
                first = mid + 1;
            else
                last = mid;
        }
        safe = first == ends.begin() ? "" : safe.substr(0, *std::prev(first)) + "…";
    }
    clipped_label(cr, x, y, width, safe.c_str(), ink);
}

static std::array<int, 6> service_columns(int width)
{
    const int available = width - 49;
    return {27, 27 + available * 27 / 100, 27 + available * 41 / 100,
            27 + available * 69 / 100, 27 + available * 86 / 100, width - 22};
}

static void draw_services(App* app, cairo_t* cr, int width, int height)
{
    const auto x = service_columns(width);
    const int bottom = height - 46;
    panel(cr, 21, 56, width - 37, bottom - 56, 0xffffff, 0xadadad);
    box(cr, 22, 57, width - 39, 19, 0xeaeaea);
    const char* pid_header = app->service_sort > 0 ? "PID ↑" : app->service_sort < 0 ? "PID ↓" : "PID";
    const std::array headings{"Name", pid_header, "Description", "Status", "Group"};
    for (std::size_t col = 0; col < headings.size(); ++col)
        clipped_label(cr, x[col], 70, x[col + 1] - x[col] - 3, headings[col], 0x151515);
    scroll_services(app, height, 0);
    const auto* rows = app->services ? app->services->value() : nullptr;
    if (!rows || rows->empty()) {
        const auto* error = app->services ? app->services->error() : nullptr;
        const char* message = error ? error->detail.c_str() :
                              rows ? "No active services reported." : "Collecting services…";
        clipped_label(cr, 27, HEADER + 14, width - 50, message, 0x666666);
        return;
    }
    const int last = std::min(static_cast<int>(rows->size()),
                              app->first_service + visible_session_rows(height));
    const auto* selected = selected_service(app);
    for (int i = app->first_service; i < last; ++i) {
        const auto& row = (*rows)[i];
        const auto pid = row.pid ? std::to_string(row.pid) : "—";
        const std::array cells{row.name.c_str(), pid.c_str(), row.description.c_str(),
                               row.state.c_str(), row.group.c_str()};
        const int y = HEADER + (i - app->first_service) * APP_ROW;
        const int baseline = y + 13;
        const unsigned ink = &row == selected ? 0xffffff : 0x151515;
        if (&row == selected)
            box(cr, 22, y, width - 39, APP_ROW, 0x0a64ad);
        for (std::size_t col = 0; col < cells.size(); ++col)
            service_cell(cr, x[col], baseline, x[col + 1] - x[col] - 10, cells[col], ink);
    }
}

struct ListScroll {
    opentaskman::gui::Scrollbar bar;
    int* first;
};

static ListScroll list_scroll(App* app, int width, int height)
{
    int top = HEADER, visible = 0, total = 0, stride = APP_ROW;
    int* first = &app->first;
    switch (app->page) {
    case PROCESSES:
        top = PROCESS_HEADER;
        visible = visible_rows(height);
        total = static_cast<int>(matching_processes(app).size());
        stride = ROW;
        break;
    case APPLICATIONS: {
        const auto layout = application_layout(app, width);
        top = layout.top;
        stride = layout.height;
        visible = visible_applications(app, width, height);
        total = static_cast<int>((app->applications.count + layout.columns - 1) / layout.columns);
        first = &app->first_application;
        break;
    }
    case NETWORKING:
        visible = visible_network_rows(height);
        total = static_cast<int>(app->networking.rows().size());
        first = &app->first_network;
        break;
    case SERVICES:
        visible = visible_session_rows(height);
        total = app->services && app->services->value() ? static_cast<int>(app->services->value()->size()) : 0;
        first = &app->first_service;
        break;
    case SESSIONS:
        visible = visible_session_rows(height);
        total = app->sessions && app->sessions->value() ? static_cast<int>(app->sessions->value()->data.size()) : 0;
        first = &app->first_session;
        break;
    case PERFORMANCE: {
        const auto layout = cpu_history_layout(app, width, height);
        return {{width - 19, 95, layout.cpu_height - 24, layout.rows, layout.last_scroll_row()},
                &app->history_cpu_row};
    }
    }
    return {{width - 18, top, visible * stride, visible, std::max(0, total - visible)}, first};
}

static void draw(App *app, cairo_t *cr, int width, int height)
{
    static const char *const menus[] = {"File", "Options", "View", "Help", "Windows"};
    static const char *const tabs[] = {"Applications", "Processes", "Services", "Performance", "Networking", "Users"};
    box(cr, 0, 0, width, height, 0xdcdcdc);
    cairo_select_font_face(cr, "Tahoma", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 11);
    box(cr, 0, 0, width, 19, 0xffffff);
    box(cr, 0, 19, width, 1, 0xa5a5a5);
    for (const auto& item : menu_bar(app->page)) {
        const auto* name = menus[item.id - 1];
        const int x = item.x;
        if (app->menu == item.id)
            box(cr, x, 0, item.width, 19, 0xdbe9f6);
        label(cr, x + 6, 14, name, 0x151515);
        cairo_text_extents_t extent;
        char mnemonic[] = {name[0], 0};
        cairo_text_extents(cr, mnemonic, &extent);
        box(cr, x + 6, 15, extent.x_advance, 1, 0x151515);
    }

    panel(cr, 5, 44, width - 10, height - 69, 0xe4e4e4, 0xadadad);
    for (int i = APPLICATIONS; i < PAGE_COUNT; ++i) {
        bool selected = app->page == i;
        int y = selected ? 24 : 26;
        panel(cr, tab_x[i], y, tab_x[i + 1] - tab_x[i] + 1, 45 - y,
              selected ? 0xffffff : 0xeeeeee, 0xadadad);
        if (selected)
            box(cr, tab_x[i] + 1, 44, tab_x[i + 1] - tab_x[i] - 1, 1, 0xffffff);
        label(cr, tab_x[i] + 6, selected ? 38 : 39, tabs[i], 0x151515);
    }

    if (app->page == PERFORMANCE) {
        draw_performance(app, cr, width, height);
    } else if (app->page == NETWORKING) {
        draw_networking(app, cr, width, height);
    } else if (app->page == SESSIONS) {
        draw_sessions(app, cr, width, height);
    } else if (app->page == SERVICES) {
        draw_services(app, cr, width, height);
    } else {
        int bottom = height - FOOTER;
        panel(cr, 21, 56, width - 37, bottom - 56, 0xffffff, 0xadadad);
        if (app->page == APPLICATIONS) {
            draw_applications(app, cr, width, height);
            button(cr, width - 331, bottom + 7, 102, "End Task", app->selected_application.can_close);
            button(cr, width - 225, bottom + 7, 102, "Switch To", app->selected_application.can_switch);
            button(cr, width - 118, bottom + 7, 102, "New Task...", true);
        } else {
            const int search_width = width - 47;
            panel(cr, 26, 59, search_width, 19, 0xffffff,
                  app->process_search_focus ? 0x0a64ad : 0xadadad);
            const int text_x = 31, text_space = search_width - 10;
            if (app->process_search_focus) {
                cairo_text_extents_t extents{};
                cairo_text_extents(cr, app->process_query.c_str(), &extents);
                const double shift = std::max(0.0, extents.x_advance - text_space + 2);
                cairo_save(cr);
                cairo_rectangle(cr, text_x, 60, text_space, 17);
                cairo_clip(cr);
                label(cr, text_x - shift, 73, app->process_query.c_str(), 0x151515);
                box(cr, std::floor(text_x + extents.x_advance - shift), 63, 1, 12, 0x151515);
                cairo_restore(cr);
            } else {
                clipped_label(cr, text_x, 73, text_space,
                              app->process_query.empty() ? "Search by name" : app->process_query.c_str(),
                              app->process_query.empty() ? 0x666666 : 0x151515);
            }
            const auto columns = process_columns(app, width);
            box(cr, 22, 82, width - 39, 19, 0xeaeaea);
            box(cr, 22, 100, width - 39, 1, 0xd0d0d0);
            for (int column = BY_NAME; column <= BY_MEMORY; ++column) {
                const auto [x, w] = columns[column];
                if (!w)
                    continue;
                if (column)
                    box(cr, x, 83, 1, 17, 0xc0c0c0);
                clipped_label(cr, x + 5, 95, w - 6, column_names[column], 0x151515);
            }

            const auto rows = matching_processes(app);
            app->first = std::clamp(app->first, 0, std::max(0, static_cast<int>(rows.size()) - visible_rows(height)));
            for (int row = 0; row < visible_rows(height); ++row) {
                const auto index = static_cast<std::size_t>(app->first + row);
                if (index >= rows.size())
                    break;
                const Process* process = rows[index];
                const int y = PROCESS_HEADER + row * ROW;
                const bool selected = same_process(process, &app->selected);
                const unsigned ink = selected ? 0xffffff : 0x151515;
                if (selected)
                    box(cr, 22, y, width - 39, ROW, 0x0a64ad);
                clipped_label(cr, 27, y + 11, columns[BY_NAME].width - 10, process->name, ink);
                for (int column = BY_PID; column <= BY_MEMORY; ++column) {
                    const auto [x, w] = columns[column];
                    if (!w)
                        continue;
                    char value[32] = "—";
                    if (column == BY_PID)
                        snprintf(value, sizeof(value), "%u", process->pid);
                    else if (column == BY_CPU && process->cpu_percent >= 0)
                        snprintf(value, sizeof(value), "%02.0f", process->cpu_percent);
                    else if (column == BY_TIME && process->has_cpu) {
                        const uint64_t seconds = process->cpu_ns / 1000000000;
                        snprintf(value, sizeof(value), "%llu:%02u:%02u",
                                 static_cast<unsigned long long>(seconds / 3600),
                                 static_cast<unsigned>(seconds / 60 % 60), static_cast<unsigned>(seconds % 60));
                    } else if (column == BY_MEMORY && process->has_rss)
                        format_bytes(value, sizeof(value), static_cast<double>(process->rss));
                    right_label(cr, x + w - 7, y + 11, value, ink);
                }
            }
            panel(cr, 21, bottom + 11, 13, 13, 0xffffff, 0xadadad);
            if (app->all_users)
                checkmark(cr, 21, bottom + 11, 0x151515);
            label(cr, 38, bottom + 22, "Show processes from all users", 0x151515);
            button(cr, width - 133, bottom + 7, 117, "End Process",
                   process_action_available(app, Capability::terminate_process));
        }
    }

    const auto scroll = list_scroll(app, width, height);
    app->main_scrollbar.paint(cr, scroll.bar, *scroll.first, opentaskman::gui::dark_theme);

    int bottom = height - 25;
    box(cr, 0, bottom, width, 1, 0xb0b0b0);
    char value[256];
    if (app->status[0]) {
        snprintf(value, sizeof(value), "%s", app->status);
        label(cr, 3, bottom + 18, value, 0x151515);
    } else {
        box(cr, 98, bottom + 1, 1, 24, 0xb0b0b0);
        box(cr, 208, bottom + 1, 1, 24, 0xb0b0b0);
        if (app->sampled_at.time_since_epoch().count())
            snprintf(value, sizeof(value), "Processes: %llu", (unsigned long long)app->snapshot.count);
        else
            snprintf(value, sizeof(value), "Processes: —");
        label(cr, 3, bottom + 18, value, 0x151515);
        const auto& points = app->performance.points();
        const auto load = points.empty() ? std::nullopt : points.back().cpu;
        if (app->refresh.paused())
            snprintf(value, sizeof(value), "CPU Usage: paused");
        else if (!load)
            snprintf(value, sizeof(value), "CPU Usage: —");
        else
            snprintf(value, sizeof(value), "CPU Usage:  %.0f%%", *load);
        label(cr, 104, bottom + 18, value, 0x151515);
        const auto& memory = app->performance.latest().memory;
        char used[24], total[24];
        format_bytes(used, sizeof(used), memory.physical_used_bytes);
        format_bytes(total, sizeof(total), memory.physical_total_bytes);
        snprintf(value, sizeof(value), "Mem Usage: %s / %s", used, total);
        label(cr, 214, bottom + 18, value, 0x151515);
    }

    const auto root = root_popup(app, width, height);
    draw_popup(app, cr, root, app->menu_hover);
    if (app->flyout != Flyout::none)
        draw_popup(app, cr, child_popup(root, app->flyout, width, height), app->flyout_hover);
}

static void show_process_error(App* app, const Error& error)
{
    const char* message = error.detail.c_str();
    switch (error.code) {
    case ErrorCode::permission_denied: if (!*message) message = "Permission denied for the selected process."; break;
    case ErrorCode::process_exited: message = "The selected process has already exited."; break;
    case ErrorCode::identity_mismatch: message = "The PID has been reused. Select the process again."; break;
    default: break;
    }
    snprintf(app->status, sizeof(app->status), "%s", *message ? message : "Could not control the selected process.");
}

static bool confirm_process_access(App* app, Capability action)
{
    if (app->page != PROCESSES || !app->selected.has_identity)
        return false;
    refresh_process_access(app);
    if (app->process_access_error) {
        show_process_error(app, *app->process_access_error);
        return false;
    }
    if (process_action_available(app, action))
        return true;
    switch (app->process_access.get(action)) {
    case CapabilityStatus::permission_denied:
        show_process_error(app, {ErrorCode::permission_denied, {}});
        break;
    case CapabilityStatus::unsupported:
        show_process_error(app, {ErrorCode::unsupported, "This action is unavailable on this platform."});
        break;
    default:
        show_process_error(app, {ErrorCode::temporarily_unavailable, "Process access could not be verified."});
        break;
    }
    return false;
}

static void end_selected(App *app, SDL_Window *window, bool tree = false)
{
    if (!confirm_process_access(app, Capability::terminate_process))
        return;
    const auto target = process_id(app->selected);
    if (tree && app->process_read_failed)
        return;
    const auto plan = tree ? opentaskman::gui::process_tree(target, {app->snapshot.items, app->snapshot.count})
                           : std::vector{target};
    if (plan.empty())
        return;
    char prompt[1200];
    if (tree)
        snprintf(prompt, sizeof(prompt), "End the tree of %s (PID %u)?\n\n%llu verified processes from the current snapshot. Unsaved work may be lost.",
                 app->selected.name, app->selected.pid, static_cast<unsigned long long>(plan.size()));
    else
        snprintf(prompt, sizeof(prompt), "End %s (PID %u)?\n\nUnsaved work may be lost.",
                 app->selected.name, app->selected.pid);
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
        {0, 1, tree ? "End tree" : "End process"}
    };
    const SDL_MessageBoxData dialog = {
        .flags = SDL_MESSAGEBOX_WARNING, .window = window, .title = "End process",
        .message = prompt, .numbuttons = SDL_arraysize(buttons), .buttons = buttons,
        .colorScheme = nullptr
    };
    int choice = 0;
    if (!SDL_ShowMessageBox(&dialog, &choice) || choice != 1)
        return;
    if (tree) {
        // Check the root again after confirmation, before touching descendants.
        if (!confirm_process_access(app, Capability::terminate_process))
            return;
        size_t accepted = 0;
        for (const auto& process : plan)
            if (app->process_control.terminate(process))
                ++accepted;
        snprintf(app->status, sizeof(app->status), "Tree: %llu of %llu termination requests accepted.",
                 static_cast<unsigned long long>(accepted), static_cast<unsigned long long>(plan.size()));
        request_refresh(app);
        return;
    }
    const auto result = app->process_control.terminate(target);
    if (result) {
        snprintf(app->status, sizeof(app->status), "Termination requested for PID %llu.",
                 static_cast<unsigned long long>(target.pid));
        request_refresh(app);
    } else {
        show_process_error(app, *result.error());
    }
}

static bool confirm_selected(App* app, SDL_Window* window, const char* title,
                             const char* action, const char* explanation)
{
    const auto prompt = std::string(action) + " for " + app->selected.name + " (PID " +
                        std::to_string(app->selected.pid) + ")?\n\n" + explanation;
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
        {0, 1, action}
    };
    const SDL_MessageBoxData dialog = {
        .flags = SDL_MESSAGEBOX_WARNING, .window = window, .title = title, .message = prompt.c_str(),
        .numbuttons = SDL_arraysize(buttons), .buttons = buttons, .colorScheme = nullptr
    };
    int choice = 0;
    return SDL_ShowMessageBox(&dialog, &choice) && choice == 1;
}

static void launch_debugger(App* app, SDL_Window* window)
{
    const auto target = process_id(app->selected);
    if (!confirm_selected(app, window, "Debug", "Start debugger",
                          "Attaching a debugger may pause the process. The operating system checks attach permissions."))
        return;
    const auto result = app->process_control.launch_debugger(target);
    if (!result)
        show_process_error(app, *result.error());
    else
        snprintf(app->status, sizeof(app->status), "Debugger launched for PID %llu.",
                 static_cast<unsigned long long>(target.pid));
}

static void apply_priority(App* app, ProcessPriority priority, const char* name)
{
    const auto target = process_id(app->selected);
    const auto result = app->process_control.set_priority(target, priority);
    if (result) {
        snprintf(app->status, sizeof(app->status), "PID %llu priority: %s.",
                 static_cast<unsigned long long>(target.pid), name);
        refresh_process_access(app);
        request_refresh(app);
    } else {
        show_process_error(app, *result.error());
    }
}

static void open_run(App *app, SDL_Window *window)
{
    if (!app->run_dialog.open(window))
        snprintf(app->status, sizeof(app->status), "Could not open New Task: %s", SDL_GetError());
}

static void act_on_application(App *app, bool close_window, bool minimize_on_success = false)
{
    const Application *selected = &app->selected_application;
    if (close_window ? !selected->can_close : !selected->can_switch)
        return;
    if (!application_action(selected, close_window))
        snprintf(app->status, sizeof(app->status), "Could not %s the selected application.",
                 close_window ? "close" : "activate");
    else {
        app->status[0] = '\0';
        if (minimize_on_success && app->minimize_on_use)
            SDL_MinimizeWindow(app->window);
    }
    request_refresh(app);
}

static void close_menus(App* app)
{
    app->menu = 0;
    app->context_menu = ContextMenu::none;
    app->flyout = Flyout::none;
    app->menu_hover = app->flyout_hover = -1;
}

static void select_page(App* app, int page)
{
    app->page = page;
    app->main_scrollbar.grab = -1;
    close_menus(app);
    app->status[0] = '\0';
    if (!app->refresh.paused())
        request_refresh(app);
}

static bool select_process_row(App* app, int width, int height, int x, int y)
{
    if (app->page != PROCESSES || x < 22 || x >= width - 16 ||
        y < PROCESS_HEADER || y >= PROCESS_HEADER + visible_rows(height) * ROW)
        return false;
    const auto index = static_cast<size_t>(app->first + (y - PROCESS_HEADER) / ROW);
    const auto rows = matching_processes(app);
    if (index >= rows.size())
        return false;
    app->selected = *rows[index];
    app->status[0] = '\0';
    refresh_process_access(app);
    return true;
}

static const Application* application_at(const App* app, int width, int height, int x, int y)
{
    const auto layout = application_layout(app, width);
    if (x < 22 || x >= 22 + layout.width * layout.columns || y < layout.top ||
        y >= layout.top + visible_applications(app, width, height) * layout.height)
        return nullptr;
    const auto row = app->first_application + (y - layout.top) / layout.height;
    const auto col = (x - 22) / layout.width;
    const auto index = static_cast<size_t>(row * layout.columns + col);
    return index < app->applications.count ? &app->applications.items[index] : nullptr;
}

static void open_context_menu(App* app, int width, int height, int x, int y)
{
    close_menus(app);
    if (select_process_row(app, width, height, x, y)) {
        app->context_menu = ContextMenu::process;
    } else if (select_network_row(app, width, height, x, y)) {
        app->context_menu = ContextMenu::network;
    } else if (select_service_row(app, width, height, x, y)) {
        app->context_menu = ContextMenu::service;
    } else if (select_session_row(app, width, height, x, y)) {
        app->context_menu = ContextMenu::session;
    } else if (app->page == APPLICATIONS && x >= 22 && x < width - 16 &&
               y >= 57 && y < height - FOOTER) {
        const auto* entry = application_at(app, width, height, x, y);
        if (!entry || !window_selected(app, *entry))
            select_application(app, entry, false);
        else
            app->selected_application = *entry;
        app->context_menu = entry ? ContextMenu::application : ContextMenu::application_background;
    }
    app->context_x = x;
    app->context_y = y;
}

static bool hover_menu(App* app, int width, int height, int x, int y)
{
    const auto root = root_popup(app, width, height);
    if (root.entries.empty())
        return false;
    const auto before = app->flyout;
    const int root_hover = app->menu_hover, child_hover = app->flyout_hover;
    if (app->flyout != Flyout::none) {
        const int row = child_popup(root, app->flyout, width, height).hit(x, y);
        if (row >= 0) {
            app->flyout_hover = row;
            return child_hover != row;
        }
    }
    app->flyout_hover = -1;
    const int row = root.hit(x, y);
    if (row >= 0) {
        app->menu_hover = row;
        const auto action = root.entries[row].action;
        app->flyout = menu_enabled(app, action) ? child_of(action) : Flyout::none;
    }
    return before != app->flyout || root_hover != app->menu_hover || child_hover != app->flyout_hover;
}

static void toggle_top(App* app)
{
    const bool enabled = !app->always_on_top;
    if (SDL_SetWindowAlwaysOnTop(app->window, enabled))
        app->always_on_top = enabled;
    if (app->tray_top)
        SDL_SetTrayEntryChecked(app->tray_top, app->always_on_top);
}

static void toggle_tray(App* app)
{
    if (app->tray) {
        SDL_DestroyTray(app->tray);
        app->tray = nullptr;
        app->tray_top = nullptr;
        return;
    }
    SDL_Surface* icon = SDL_CreateSurface(16, 16, SDL_PIXELFORMAT_ARGB8888);
    if (icon) {
        SDL_FillSurfaceRect(icon, nullptr, 0xff236783);
        for (int i = 0; i < 3; ++i) {
            const SDL_Rect bar{4 + i * 4, 10 - i * 3, 2, 4 + i * 3};
            SDL_FillSurfaceRect(icon, &bar, 0xfff0f7fa);
        }
    }
    SDL_Tray* tray = icon ? SDL_CreateTray(icon, "OpenTaskMan") : nullptr;
    SDL_DestroySurface(icon);
    SDL_TrayMenu* menu = tray ? SDL_CreateTrayMenu(tray) : nullptr;
    SDL_TrayEntry* restore = menu ? SDL_InsertTrayEntryAt(menu, -1, "Restore", SDL_TRAYENTRY_BUTTON) : nullptr;
    SDL_TrayEntry* close = menu ? SDL_InsertTrayEntryAt(menu, -1, "Close", SDL_TRAYENTRY_BUTTON) : nullptr;
    SDL_TrayEntry* top = menu ? SDL_InsertTrayEntryAt(menu, -1, "Always on Top", SDL_TRAYENTRY_CHECKBOX) : nullptr;
    if (!restore || !close || !top) {
        if (tray)
            SDL_DestroyTray(tray);
        snprintf(app->status, sizeof(app->status), "The system tray is unavailable.");
        return;
    }
    SDL_SetTrayEntryCallback(restore, [](void* data, SDL_TrayEntry*) {
        auto* current = static_cast<App*>(data);
        SDL_ShowWindow(current->window);
        SDL_RestoreWindow(current->window);
        SDL_RaiseWindow(current->window);
    }, app);
    SDL_SetTrayEntryCallback(close, [](void*, SDL_TrayEntry*) {
        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
    }, nullptr);
    SDL_SetTrayEntryCallback(top, [](void* data, SDL_TrayEntry*) {
        toggle_top(static_cast<App*>(data));
    }, app);
    app->tray = tray;
    app->tray_top = top;
    SDL_SetTrayEntryChecked(top, app->always_on_top);
}

static void go_to_process(App* app, int height)
{
    const auto pid = app->selected_application.pid;
    if (!app->snapshot.count)
        return;
    const auto* begin = app->snapshot.items;
    const auto* end = begin + app->snapshot.count;
    const auto* process = std::find_if(begin, end, [pid](const auto& entry) { return entry.pid == pid; });
    if (process == end) {
        snprintf(app->status, sizeof(app->status), "The application's process is not in the current snapshot.");
        return;
    }
    app->selected = *process;
    if (!app->selected.owned && !app->all_users) {
        app->all_users = true;
        SDL_qsort_r(app->snapshot.items, app->snapshot.count, sizeof(Process), display_order, app);
    }
    app->process_query.clear();
    select_page(app, PROCESSES);
    for (size_t i = 0; i < app->snapshot.count; ++i)
        if (app->snapshot.items[i].pid == pid) {
            app->first = static_cast<int>(i);
            break;
        }
    clamp_scroll(app, height);
    refresh_process_access(app);
}

static void update_theme(const App* app)
{
    opentaskman::gui::dark_theme = opentaskman::gui::use_dark_theme(
        app->theme, SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK);
}

static constexpr int affinity_columns = 4;
static constexpr int affinity_rows = 8;
static constexpr int affinity_top = 54;
static constexpr int affinity_cell_height = 22;
static constexpr int affinity_cell_width = 92;

static int affinity_last_row(const App* app)
{
    return std::max(0, (static_cast<int>(app->affinity.available.size()) +
                        affinity_columns - 1) / affinity_columns - affinity_rows);
}

static opentaskman::gui::Scrollbar affinity_scrollbar_geometry(const App* app, int width)
{
    return {width - 13, affinity_top + 1, affinity_cell_height * affinity_rows, affinity_rows, affinity_last_row(app)};
}

static void paint_affinity(void* context, cairo_t* cr, int width, int height)
{
    const auto* app = static_cast<App*>(context);
    box(cr, 0, 0, width, height, 0xe4e4e4);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 12);
#ifdef __linux__
    const char* instruction = "Choose logical CPUs for the main thread.";
#else
    const char* instruction = "Choose logical CPUs for the process.";
#endif
    label(cr, 12, 21, instruction, 0x151515);
    char summary[128];
    snprintf(summary, sizeof(summary), "%zu selected of %zu • Scroll or use Page Up / Page Down",
             app->affinity.selected.size(), app->affinity.available.size());
    label(cr, 12, 42, summary, 0x666666);
    panel(cr, 12, affinity_top, width - 24, affinity_cell_height * affinity_rows + 2, 0xffffff, 0xadadad);
    const auto first = static_cast<size_t>(app->affinity_row * affinity_columns);
    const auto last = std::min(first + affinity_rows * affinity_columns, app->affinity.available.size());
    for (auto index = first; index < last; ++index) {
        const auto relative = static_cast<int>(index - first);
        const int x = 14 + relative % affinity_columns * affinity_cell_width;
        const int y = affinity_top + 1 + relative / affinity_columns * affinity_cell_height;
        const unsigned cpu = app->affinity.available[index];
        const bool checked = std::ranges::find(app->affinity.selected, cpu) != app->affinity.selected.end();
        panel(cr, x + 5, y + 4, 13, 13, checked ? 0x0a64ad : 0xffffff, 0x929292);
        if (checked)
            checkmark(cr, x + 5, y + 4, 0xffffff);
        char name[24];
        snprintf(name, sizeof(name), "CPU %u", cpu);
        label(cr, x + 23, y + 15, name, 0x151515);
    }
    app->affinity_scrollbar.paint(cr, affinity_scrollbar_geometry(app, width), app->affinity_row, opentaskman::gui::dark_theme);
    label(cr, 12, height - 46, app->affinity_error.c_str(), 0xb12b21);
    button(cr, width - 178, height - 33, 78, "OK", !app->affinity.selected.empty());
    button(cr, width - 90, height - 33, 78, "Cancel", true);
}

static void redraw_affinity(App* app)
{
    if (!app->affinity_dialog.render(paint_affinity, app))
        snprintf(app->status, sizeof(app->status), "Could not render Set Affinity: %s", SDL_GetError());
}

static void open_affinity(App* app, SDL_Window* window)
{
    const auto id = process_id(app->selected);
    auto result = app->process_control.get_affinity(id);
    if (!result) {
        show_process_error(app, *result.error());
        return;
    }
    if (!app->affinity_dialog.open(window, "Set Affinity", 394, 306, false)) {
        snprintf(app->status, sizeof(app->status), "Could not open Set Affinity: %s", SDL_GetError());
        return;
    }
    app->affinity_id = id;
    app->affinity = std::move(*result.value());
    app->affinity_row = 0;
    app->affinity_error.clear();
    redraw_affinity(app);
}

static bool handle_affinity(App* app, const SDL_Event& event)
{
    if (!app->affinity_dialog.owns(event))
        return false;
    bool apply = false;
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
        (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE)) {
        app->affinity_dialog.close();
        return true;
    }
    int dialog_width = 0;
    SDL_GetWindowSize(app->affinity_dialog.native(), &dialog_width, nullptr);
    if (app->affinity_scrollbar.handle(event, affinity_scrollbar_geometry(app, dialog_width), app->affinity_row)) {
        redraw_affinity(app);
        return true;
    }
    if (event.type == SDL_EVENT_MOUSE_WHEEL) {
        app->affinity_row = SDL_clamp(app->affinity_row + (event.wheel.y < 0 ? 1 : event.wheel.y > 0 ? -1 : 0),
                                     0, affinity_last_row(app));
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
        if (event.key.key == SDLK_RETURN && !event.key.repeat)
            apply = true;
        if (event.key.key == SDLK_PAGEUP || event.key.key == SDLK_PAGEDOWN)
            app->affinity_row = SDL_clamp(app->affinity_row +
                (event.key.key == SDLK_PAGEUP ? -affinity_rows : affinity_rows), 0, affinity_last_row(app));
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
        const int x = static_cast<int>(event.button.x), y = static_cast<int>(event.button.y);
        if (y >= affinity_top + 1 && y < affinity_top + 1 + affinity_rows * affinity_cell_height &&
            x >= 14 && x < 14 + affinity_columns * affinity_cell_width) {
            const auto index = static_cast<size_t>(app->affinity_row * affinity_columns +
                (y - affinity_top - 1) / affinity_cell_height * affinity_columns +
                (x - 14) / affinity_cell_width);
            if (index < app->affinity.available.size()) {
                const auto cpu = app->affinity.available[index];
                if (!std::erase(app->affinity.selected, cpu))
                    app->affinity.selected.push_back(cpu);
                app->affinity_error.clear();
            }
        } else if (y >= 273 && y < 296) {
            if (x >= 304 && x < 382) {
                app->affinity_dialog.close();
                return true;
            }
            apply = x >= 216 && x < 294;
        }
    }
    if (apply && !app->affinity.selected.empty()) {
        const auto result = app->process_control.set_affinity(app->affinity_id, app->affinity.selected);
        if (result) {
            app->affinity_dialog.close();
            return true;
        }
        show_process_error(app, *result.error());
        app->affinity_error = app->status;
    }
    redraw_affinity(app);
    return true;
}

using opentaskman::platform::DebugClass;

static constexpr std::array debug_classes = {
    DebugClass::trace, DebugClass::warn, DebugClass::fixme, DebugClass::err
};
static constexpr int channel_width = 460, channel_height = 360;
static constexpr int channel_top = 60, channel_rows = 13, channel_row_height = 18;
static constexpr int check_start = 192, check_column_width = 60;

static int last_channel_row(const App* app)
{
    return std::max(0, static_cast<int>(app->channels.size()) - channel_rows);
}

static opentaskman::gui::Scrollbar channel_scrollbar_geometry(const App* app, int width)
{
    return {width - 13, channel_top, channel_rows * channel_row_height, channel_rows, last_channel_row(app)};
}

static void paint_channels(void* context, cairo_t* cr, int width, int height)
{
    const auto* app = static_cast<App*>(context);
    box(cr, 0, 0, width, height, 0xe4e4e4);
    cairo_select_font_face(cr, "Tahoma", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 12);
    clipped_label(cr, 12, 21, width - 80, app->channel_caption.c_str(), 0x151515);
    panel(cr, 12, 40, width - 24, channel_top - 40 + channel_rows * channel_row_height + 1,
          0xffffff, 0xadadad);
    box(cr, 13, 41, width - 26, 19, 0xeeeeee);
    label(cr, 20, 54, "Channel", 0x151515);
    static constexpr const char* headers[] = {"trace", "warn", "fixme", "err"};
    for (int col = 0; col < static_cast<int>(debug_classes.size()); ++col)
        label(cr, check_start + col * check_column_width + 13, 54, headers[col], 0x151515);

    const int count = static_cast<int>(app->channels.size());
    const int last = std::min(count, app->first_channel + channel_rows);
    for (int index = app->first_channel; index < last; ++index) {
        const auto& channel = app->channels[static_cast<std::size_t>(index)];
        const int y = channel_top + (index - app->first_channel) * channel_row_height;
        const bool selected = index == app->selected_channel;
        if (selected)
            box(cr, 13, y, width - 26, channel_row_height, 0x0a64ad);
        label(cr, 20, y + 13, channel.name.c_str(), selected ? 0xffffff : 0x151515);
        for (int col = 0; col < static_cast<int>(debug_classes.size()); ++col) {
            const bool checked = channel.enabled(debug_classes[static_cast<std::size_t>(col)]);
            const bool focused = selected && col == app->selected_debug_class;
            const int x = check_start + col * check_column_width + 21;
            panel(cr, x, y + 2, 14, 14, channel.editable ? 0xffffff : 0xe0e0e0,
                  focused ? 0x151515 : 0x929292);
            if (checked)
                checkmark(cr, x, y + 2, channel.editable ? 0x151515 : 0x666666);
        }
    }
    if (count == 0 && !app->channel_job.valid() && app->channel_error.empty())
        label(cr, 20, channel_top + 18, "No named channels. Start the Wine process with WINEDEBUG.", 0x666666);

    char range[80];
    snprintf(range, sizeof(range), "%d–%d of %d", count ? app->first_channel + 1 : 0, last, count);
    right_label(cr, width - 13, 21, range, 0x666666);
    const bool pending = app->channel_job.valid();
    const char* status = pending ? (app->channel_update ? "Applying change…" : "Reading Wine debug channels…") :
        app->channel_error.empty() ? "Changes apply immediately. Grey boxes are read-only." : app->channel_error.c_str();
    app->channel_scrollbar.paint(cr, channel_scrollbar_geometry(app, width), app->first_channel, opentaskman::gui::dark_theme);
    clipped_label(cr, 12, height - 46, width - 24, status,
                  pending || app->channel_error.empty() ? 0x666666 : 0xb12b21);
    button(cr, width - 176, height - 34, 78, "Refresh", !pending);
    button(cr, width - 90, height - 34, 78, "Close", true);
}

static void load_channels(App* app)
{
    if (app->channel_job.valid())
        return;
    app->channel_update = false;
    app->channel_job = std::async(std::launch::async, [target = app->channel_target] {
        return opentaskman::platform::ProcessControl{}.get_debug_channels(target);
    });
}

static bool update_channels(App* app)
{
    if (!app->channel_job.valid() ||
        app->channel_job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return false;
    auto result = app->channel_job.get();
    if (!result) {
        show_process_error(app, *result.error());
        app->channel_error = app->status;
    } else {
        auto& rows = *result.value();
        if (app->channel_update) {
            const auto row = std::ranges::find(app->channels, rows.front().name,
                                               &opentaskman::platform::DebugChannel::name);
            if (row != app->channels.end())
                *row = std::move(rows.front());
        } else {
            app->channels = std::move(rows);
            app->selected_channel = app->channels.empty() ? -1 :
                SDL_clamp(app->selected_channel, 0, static_cast<int>(app->channels.size()) - 1);
            app->first_channel = SDL_clamp(app->first_channel, 0, last_channel_row(app));
        }
        app->channel_error.clear();
    }
    if (app->channel_window.native() && !app->channel_window.render(paint_channels, app))
        snprintf(app->status, sizeof(app->status), "Could not render Edit Debug Channels: %s", SDL_GetError());
    return true;
}

static void open_channels(App* app, SDL_Window* window)
{
    if (app->channel_job.valid()) {
        snprintf(app->status, sizeof(app->status), "A Wine debug channel operation is already in progress.");
        return;
    }
    app->channel_target = process_id(app->selected);
    app->channel_caption = std::string(app->selected.name) + " (PID " +
                           std::to_string(app->selected.pid) + ")";
    app->channels.clear();
    app->channel_error.clear();
    app->selected_channel = 0;
    app->selected_debug_class = 0;
    app->first_channel = 0;
    if (!app->channel_window.open(window, "Edit Debug Channels", channel_width, channel_height, false)) {
        snprintf(app->status, sizeof(app->status), "Could not open Edit Debug Channels: %s", SDL_GetError());
        return;
    }
    load_channels(app);
    if (!app->channel_window.render(paint_channels, app))
        snprintf(app->status, sizeof(app->status), "Could not render Edit Debug Channels: %s", SDL_GetError());
}

static void toggle_debug_class(App* app)
{
    if (app->channel_job.valid() || app->selected_channel < 0 ||
        static_cast<std::size_t>(app->selected_channel) >= app->channels.size())
        return;
    const auto& channel = app->channels[static_cast<std::size_t>(app->selected_channel)];
    if (!channel.editable)
        return;
    const auto level = debug_classes[static_cast<std::size_t>(app->selected_debug_class)];
    app->channel_update = true;
    app->channel_job = std::async(std::launch::async,
        [target = app->channel_target, name = channel.name, level, enabled = !channel.enabled(level)] {
            using Reply = opentaskman::core::Result<std::vector<opentaskman::platform::DebugChannel>>;
            auto changed = opentaskman::platform::ProcessControl{}.set_debug_channel(target, name, level, enabled);
            if (!changed)
                return Reply::failure(*changed.error());
            return Reply::success({std::move(*changed.value())});
        });
}

static bool handle_channels(App* app, const SDL_Event& event)
{
    if (!app->channel_window.owns(event))
        return false;
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
        (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE)) {
        app->channel_window.close();
        return true;
    }
    int dialog_width = 0;
    SDL_GetWindowSize(app->channel_window.native(), &dialog_width, nullptr);
    if (app->channel_scrollbar.handle(event, channel_scrollbar_geometry(app, dialog_width), app->first_channel)) {
        (void)app->channel_window.render(paint_channels, app);
        return true;
    }
    if (event.type == SDL_EVENT_MOUSE_WHEEL) {
        const int delta = event.wheel.y < 0 ? 3 : event.wheel.y > 0 ? -3 : 0;
        app->first_channel = SDL_clamp(app->first_channel + delta, 0, last_channel_row(app));
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
        const auto key = event.key.key;
        if (key == SDLK_F5)
            load_channels(app);
        else if (key == SDLK_SPACE && !event.key.repeat)
            toggle_debug_class(app);
        else if (key == SDLK_LEFT || key == SDLK_RIGHT)
            app->selected_debug_class = SDL_clamp(app->selected_debug_class + (key == SDLK_LEFT ? -1 : 1), 0, 3);
        else if (!app->channels.empty() &&
                 (key == SDLK_UP || key == SDLK_DOWN || key == SDLK_PAGEUP || key == SDLK_PAGEDOWN)) {
            const int delta = key == SDLK_UP ? -1 : key == SDLK_DOWN ? 1 :
                              key == SDLK_PAGEUP ? -channel_rows : channel_rows;
            app->selected_channel = SDL_clamp(app->selected_channel + delta, 0,
                                               static_cast<int>(app->channels.size()) - 1);
            app->first_channel = SDL_clamp(app->first_channel, std::max(0, app->selected_channel - channel_rows + 1),
                                            std::min(last_channel_row(app), app->selected_channel));
        }
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
        const int x = static_cast<int>(event.button.x), y = static_cast<int>(event.button.y);
        if (y >= channel_height - 34 && y < channel_height - 11) {
            if (x >= channel_width - 90 && x < channel_width - 12) {
                app->channel_window.close();
                return true;
            }
            if (x >= channel_width - 176 && x < channel_width - 98)
                load_channels(app);
        } else if (x >= 13 && x < channel_width - 13 && y >= channel_top &&
                   y < channel_top + channel_rows * channel_row_height) {
            const auto row = app->first_channel + (y - channel_top) / channel_row_height;
            if (row < static_cast<int>(app->channels.size())) {
                app->selected_channel = row;
                if (x >= check_start && x < check_start + 4 * check_column_width) {
                    const int col = (x - check_start) / check_column_width;
                    app->selected_debug_class = col;
                    const int box_x = check_start + col * check_column_width + 21;
                    const int rel_y = (y - channel_top) % channel_row_height;
                    if (x >= box_x && x < box_x + 14 && rel_y >= 2 && rel_y < 16)
                        toggle_debug_class(app);
                }
            }
        }
    } else if (event.type != SDL_EVENT_WINDOW_EXPOSED && event.type != SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
        return true;
    }
    if (!app->channel_window.render(paint_channels, app))
        snprintf(app->status, sizeof(app->status), "Could not render Edit Debug Channels: %s", SDL_GetError());
    return true;
}

static void activate_menu(App* app, SDL_Window* window, int height, Action action)
{
    if (!menu_enabled(app, action))
        return;
    if (action >= Action::col_pid && action <= Action::col_memory) {
        auto& visible = app->visible_columns[static_cast<int>(action) - static_cast<int>(Action::col_name)];
        visible = !visible;
        return;
    }
    close_menus(app);
    if (action >= Action::faster && action <= Action::very_slow) {
        app->refresh.set_rate(refresh_rates[static_cast<int>(action) - static_cast<int>(Action::faster)],
                              std::chrono::steady_clock::now());
        if (!app->refresh.paused())
            request_refresh(app);
        return;
    }
    if (action >= Action::low && action <= Action::realtime) {
        constexpr const char* names[] = {"Low", "Below Normal", "Normal", "Above Normal", "High", "Realtime"};
        const auto index = static_cast<int>(action) - static_cast<int>(Action::low);
        if (action == Action::realtime &&
            !confirm_selected(app, window, "Realtime Priority", "Set Realtime",
#ifdef __linux__
                              "Realtime scheduling applies to the main thread and can make the system unresponsive."))
#else
                              "Realtime scheduling can make the system unresponsive."))
#endif
            return;
        if (confirm_process_access(app, Capability::set_process_priority))
            apply_priority(app, priority_values[index], names[index]);
        return;
    }
    switch (action) {
    case Action::new_task: open_run(app, window); break;
    case Action::exit_app: {
        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
        break;
    }
    case Action::always_on_top: toggle_top(app); break;
    case Action::minimize_on_use: app->minimize_on_use = !app->minimize_on_use; break;
    case Action::hide_minimized: toggle_tray(app); break;
    case Action::new_refresh:
        app->status[0] = '\0';
        request_refresh(app);
        break;
    case Action::pause:
        app->refresh.set_paused(!app->refresh.paused(), std::chrono::steady_clock::now());
        if (!app->refresh.paused())
            request_refresh(app);
        break;
    case Action::cpu:
    case Action::per_cpu:
        app->per_cpu_history = action == Action::per_cpu;
        app->history_cpu_row = 0;
        break;
    case Action::theme_system:
    case Action::theme_light:
    case Action::theme_dark:
        app->theme = action == Action::theme_dark ? Theme::dark :
                     action == Action::theme_light ? Theme::light : Theme::system;
        update_theme(app);
        break;
    case Action::kernel_times: app->show_kernel = !app->show_kernel; break;
    case Action::large_icons:
    case Action::small_icons:
    case Action::details:
        app->application_view = action == Action::large_icons ? ApplicationView::large :
                                action == Action::small_icons ? ApplicationView::small : ApplicationView::details;
        app->first_application = 0;
        break;
    case Action::help:
        if (!app->help_dialog.open(window))
            snprintf(app->status, sizeof(app->status), "Could not open Contents: %s", SDL_GetError());
        break;
    case Action::about:
        if (!app->about_dialog.open(window))
            snprintf(app->status, sizeof(app->status), "Could not open About: %s", SDL_GetError());
        break;
    case Action::tile_h:
    case Action::tile_v:
    case Action::cascade:
        if (!applications_arrange(app->window_selection.data(), app->window_selection.size(),
                                  action == Action::cascade ? APPLICATION_CASCADE :
                                  action == Action::tile_h ? APPLICATION_TILE_HORIZONTAL :
                                                             APPLICATION_TILE_VERTICAL))
            snprintf(app->status, sizeof(app->status), "Could not arrange all selected windows.");
        request_refresh(app);
        break;
    case Action::affinity: open_affinity(app, window); break;
    case Action::debug: launch_debugger(app, window); break;
    case Action::debug_channels: open_channels(app, window); break;
    case Action::minimize:
    case Action::maximize: {
        bool ok = true;
        for (const auto& entry : app->window_selection)
            ok &= application_set_window_state(&entry,
                action == Action::minimize ? APPLICATION_MINIMIZE : APPLICATION_MAXIMIZE);
        if (!ok)
            snprintf(app->status, sizeof(app->status), "Could not change all selected window states.");
        request_refresh(app);
        break;
    }
    case Action::switch_to: act_on_application(app, false, true); break;
    case Action::bring: act_on_application(app, false); break;
    case Action::end_task: act_on_application(app, true); break;
    case Action::go_to_process: go_to_process(app, height); break;
    case Action::interface_up:
    case Action::interface_down:
        if (const auto* row = selected_network(app)) {
            const bool up = action == Action::interface_up;
            if (!up) {
                const auto prompt = "Bring " + row->name + " down? This can interrupt network connections.";
                const SDL_MessageBoxButtonData buttons[] = {
                    {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
                    {0, 1, "Bring Down"}
                };
                const SDL_MessageBoxData dialog = {
                    SDL_MESSAGEBOX_WARNING, window, "Disable Network Interface", prompt.c_str(),
                    SDL_arraysize(buttons), buttons, nullptr
                };
                int choice = 0;
                if (!SDL_ShowMessageBox(&dialog, &choice) || choice != 1)
                    break;
            }
            const auto result = opentaskman::platform::set_interface_up(*row, up);
            if (const auto* error = result.error())
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Network Interface", error->detail.c_str(), window);
            else
                request_refresh(app);
        }
        break;
    case Action::copy_service_name:
    case Action::copy_service_pid:
        if (const auto* row = selected_service(app)) {
            const auto text = action == Action::copy_service_pid ? std::to_string(row->pid) : row->name;
            if (!SDL_SetClipboardText(text.c_str()))
                snprintf(app->status, sizeof(app->status), "Could not copy service information: %s", SDL_GetError());
        }
        break;
    case Action::copy_session_id:
    case Action::copy_session_user:
        if (const auto* row = selected_session(app)) {
            const auto* text = action == Action::copy_session_id ? row->id.c_str() :
                               row->user ? row->user->name.c_str() : "";
            if (!SDL_SetClipboardText(text))
                snprintf(app->status, sizeof(app->status), "Could not copy session information: %s", SDL_GetError());
        }
        break;
    case Action::end_process: end_selected(app, window); break;
    case Action::end_tree: end_selected(app, window, true); break;
    default: break;
    }
}

static bool menu_key(App* app, SDL_Window* window, int width, int height, SDL_Keycode key)
{
    const auto root = root_popup(app, width, height);
    if (root.entries.empty())
        return false;
    const auto in_child = app->flyout != Flyout::none && app->flyout_hover >= 0;
    auto& hover = in_child ? app->flyout_hover : app->menu_hover;
    const auto entries = in_child ? child_menu(app->flyout) : root.entries;
    if (key == SDLK_UP || key == SDLK_DOWN) {
        const int count = static_cast<int>(entries.size());
        const int direction = key == SDLK_DOWN ? 1 : -1;
        int candidate = hover < 0 && direction < 0 ? 0 : hover;
        for (int i = 0; i < count; ++i) {
            candidate = (candidate + direction + count) % count;
            if (menu_enabled(app, entries[candidate].action)) {
                hover = candidate;
                break;
            }
        }
        if (!in_child)
            app->flyout = Flyout::none;
        return true;
    }
    if (key == SDLK_LEFT && app->flyout != Flyout::none) {
        app->flyout = Flyout::none;
        app->flyout_hover = -1;
        return true;
    }
    if ((key == SDLK_RETURN || key == SDLK_RIGHT) && hover >= 0) {
        const auto action = entries[hover].action;
        if (!menu_enabled(app, action))
            return true;
        const auto flyout = child_of(action);
        if (flyout != Flyout::none) {
            app->flyout = flyout;
            app->flyout_hover = 0;
        } else if (key == SDLK_RETURN) {
            activate_menu(app, window, height, action);
        }
        return true;
    }
    return false;
}

static void open_keyboard_context(App* app)
{
    close_menus(app);
    if (app->page == PROCESSES && app->selected.pid) {
        refresh_process_access(app);
        app->context_menu = ContextMenu::process;
    } else if (app->page == NETWORKING && selected_network(app)) {
        app->context_menu = ContextMenu::network;
    } else if (app->page == SERVICES && selected_service(app)) {
        app->context_menu = ContextMenu::service;
    } else if (app->page == SESSIONS && selected_session(app)) {
        app->context_menu = ContextMenu::session;
    } else if (app->page == APPLICATIONS) {
        app->context_menu = app->selected_application.id ?
                            ContextMenu::application : ContextMenu::application_background;
    }
    if (app->context_menu != ContextMenu::none) {
        app->context_x = 33;
        app->context_y = HEADER + APP_ROW;
        const auto entries = root_popup(app, 370, 370).entries;
        for (int i = 0; i < static_cast<int>(entries.size()); ++i)
            if (menu_enabled(app, entries[i].action)) {
                app->menu_hover = i;
                break;
            }
    }
}

static void click(App* app, SDL_Window* window, int width, int height, int x, int y, bool double_click)
{
    if (app->process_search_focus &&
        !(app->page == PROCESSES && y >= 59 && y < 78 && x >= 26 && x < width - 21)) {
        app->process_search_focus = false;
        SDL_StopTextInput(window);
    }

    if (y >= 0 && y < 19) {
        for (const auto& item : menu_bar(app->page)) {
            if (x < item.x || x >= item.x + item.width)
                continue;
            const bool same = app->menu == item.id;
            close_menus(app);
            if (!same)
                app->menu = item.id;
            return;
        }
    }
    const auto root = root_popup(app, width, height);
    if (!root.entries.empty()) {
        if (app->flyout != Flyout::none) {
            const auto flyout = child_popup(root, app->flyout, width, height);
            if (const int hit = flyout.hit(x, y); hit >= 0) {
                activate_menu(app, window, height, flyout.entries[hit].action);
                return;
            }
        }
        if (const int hit = root.hit(x, y); hit >= 0) {
            const auto action = root.entries[hit].action;
            if (const auto flyout = child_of(action); flyout != Flyout::none) {
                if (menu_enabled(app, action)) {
                    app->flyout = flyout;
                    app->menu_hover = hit;
                }
            } else {
                activate_menu(app, window, height, action);
            }
            return;
        }
        close_menus(app);
        return;
    }
    if (y >= 24 && y < 45) {
        for (int page = APPLICATIONS; page < PAGE_COUNT; ++page) {
            if (x >= tab_x[page] && x < tab_x[page + 1]) {
                select_page(app, page);
                return;
            }
        }
    }
    if (app->page == SERVICES) {
        const auto columns = service_columns(width);
        if (y >= 57 && y < HEADER && x >= columns[0] && x < columns[2]) {
            app->service_sort = x < columns[1] ? 0 : app->service_sort > 0 ? -1 : 1;
            app->first_service = 0;
            sort_services(app);
        } else {
            select_service_row(app, width, height, x, y);
        }
        return;
    }
    if (app->page == SESSIONS) {
        select_session_row(app, width, height, x, y);
        return;
    }
    if (app->page == NETWORKING) {
        select_network_row(app, width, height, x, y);
        return;
    }
    int bottom = height - FOOTER;
    if (app->page == APPLICATIONS && y >= 57 && y < bottom) {
        const auto* entry = application_at(app, width, height, x, y);
        select_application(app, entry, entry && (SDL_GetModState() & SDL_KMOD_CTRL));
        if (entry && double_click)
            act_on_application(app, false, true);
    } else if (app->page == APPLICATIONS && y >= bottom + 7 && y < bottom + 30) {
        if (x >= width - 331 && x < width - 229)
            act_on_application(app, true);
        else if (x >= width - 225 && x < width - 123)
            act_on_application(app, false, true);
        else if (x >= width - 118 && x < width - 16)
            open_run(app, window);
    } else if (app->page == PROCESSES && y >= bottom + 7 && y < bottom + 30 &&
        x >= width - 133 && x < width - 16) {
        end_selected(app, window);
    } else if (app->page == PROCESSES && y >= bottom + 7 && y < bottom + 30 &&
               x >= 21 && x < 205) {
        app->all_users = !app->all_users;
        app->selected = Process{};
        refresh_process_access(app);
        app->first = 0;
        if (app->snapshot.count)
            SDL_qsort_r(app->snapshot.items, app->snapshot.count, sizeof(Process), display_order, app);
    } else if (app->page == PROCESSES && y >= 59 && y < 78 &&
               x >= 26 && x < width - 21) {
        app->process_search_focus = SDL_StartTextInput(window);
    } else if (app->page == PROCESSES && y >= 82 && y < PROCESS_HEADER) {
        const auto columns = process_columns(app, width);
        int column = BY_NAME;
        for (int candidate = BY_NAME; candidate <= BY_MEMORY; ++candidate)
            if (x >= columns[candidate].x && x < columns[candidate].x + columns[candidate].width)
                column = candidate;
        app->descending = app->sort == column ? !app->descending : column >= BY_CPU;
        app->sort = column;
        if (app->snapshot.count)
            SDL_qsort_r(app->snapshot.items, app->snapshot.count, sizeof(Process), display_order, app);
        app->first = 0;
    } else {
        select_process_row(app, width, height, x, y);
    }
}

static bool render(App* app, opentaskman::gui::CairoFrame& frame, SDL_Window* window)
{
    int width, height;
    if (!SDL_GetWindowSize(window, &width, &height))
        return false;
    return frame.render(width, height, [](void* data, cairo_t* cairo, int w, int h) {
        draw(static_cast<App*>(data), cairo, w, h);
    }, app);
}

static bool check_classic_menus(App* app, SDL_Window* window, opentaskman::gui::CairoFrame& frame)
{
    int width, height;
    if (!SDL_GetWindowSize(window, &width, &height))
        return false;
    app->page = APPLICATIONS;
    click(app, window, width, height, 33, 10, false);
    if (app->menu != 1 || root_popup(app, width, height).x != 0)
        return false;
    click(app, window, width, height, 34, 10, false);
    if (app->menu != 2 || root_popup(app, width, height).x != 34)
        return false;
    click(app, window, width, height, 88, 10, false);
    if (app->menu != 0)
        return false;
    click(app, window, width, height, 89, 10, false);
    if (app->menu != 3 || root_popup(app, width, height).x != 89)
        return false;
    close_menus(app);
    app->refresh.set_paused(true, std::chrono::steady_clock::now());
    app->page = PERFORMANCE;
    click(app, window, width, height, 105, 10, false);
    hover_menu(app, width, height, 108, root_popup(app, width, height).row_top(3) + 5);
    if (app->flyout != Flyout::cpu || !render(app, frame, window))
        return false;
    if (const char* prefix = SDL_getenv("TASKMGR_SCREENSHOT_PREFIX")) {
        char path[4096];
        const int length = snprintf(path, sizeof(path), "%s-view-menu.png", prefix);
        if (length < 0 || static_cast<size_t>(length) >= sizeof(path) || !frame.write_png(path))
            return false;
    }
    const auto history = child_popup(root_popup(app, width, height), Flyout::cpu, width, height);
    click(app, window, width, height, history.x + 24, history.y + 2 + menu_row + 5, false);
    if (!app->per_cpu_history)
        return false;
    click(app, window, width, height, 105, 10, false);
    click(app, window, width, height, 108, root_popup(app, width, height).row_top(4) + 5, false);
    if (!app->show_kernel)
        return false;
    click(app, window, width, height, 105, 10, false);
    hover_menu(app, width, height, 108, 19 + 2 + menu_row + 5);
    if (app->flyout != Flyout::speed)
        return false;
    const auto speed = child_popup(root_popup(app, width, height), Flyout::speed, width, height);
    click(app, window, width, height, speed.x + 24, speed.y + 2 + 2 * menu_row + 5, false);
    if (app->refresh.rate() != RefreshRate::slow)
        return false;

    for (const auto expected : {Theme::dark, Theme::light, Theme::system}) {
        click(app, window, width, height, 105, 10, false);
        hover_menu(app, width, height, 108, root_popup(app, width, height).row_top(6) + 5);
        if (app->flyout != Flyout::theme)
            return false;
        const auto popup = child_popup(root_popup(app, width, height), Flyout::theme, width, height);
        click(app, window, width, height, popup.x + 24, popup.row_top(static_cast<int>(expected)) + 5, false);
        if (app->theme != expected || opentaskman::gui::dark_theme !=
            opentaskman::gui::use_dark_theme(expected, SDL_GetSystemTheme() == SDL_SYSTEM_THEME_DARK) ||
            !render(app, frame, window))
            return false;
        if (expected == Theme::dark)
            if (const char* prefix = SDL_getenv("TASKMGR_SCREENSHOT_PREFIX")) {
                char path[4096];
                const int length = snprintf(path, sizeof(path), "%s-dark.png", prefix);
                if (length < 0 || static_cast<size_t>(length) >= sizeof(path) || !frame.write_png(path))
                    return false;
            }
    }

    select_page(app, PROCESSES);
    if (!app->all_users)
        click(app, window, width, height, 26, height - FOOTER + 16, false);
    if (!app->all_users || !render(app, frame, window))
        return false;
    if (const char* prefix = SDL_getenv("TASKMGR_SCREENSHOT_PREFIX")) {
        char path[4096];
        const int length = snprintf(path, sizeof(path), "%s-all-users.png", prefix);
        if (length < 0 || static_cast<size_t>(length) >= sizeof(path) || !frame.write_png(path))
            return false;
    }
    click(app, window, width, height, 105, 10, false);
    hover_menu(app, width, height, 108, root_popup(app, width, height).row_top(3) + 5);
    if (app->flyout != Flyout::columns)
        return false;
    const auto columns = child_popup(root_popup(app, width, height), Flyout::columns, width, height);
    click(app, window, width, height, columns.x + 24, columns.y + 2 + 2 * menu_row + 5, false);
    if (app->visible_columns[BY_CPU] || process_columns(app, width)[BY_CPU].width != 0)
        return false;
    select_page(app, APPLICATIONS);
    open_context_menu(app, width, height, width - 18, height - 90);
    if (app->context_menu != ContextMenu::application_background)
        return false;
    const auto context = root_popup(app, width, height);
    click(app, window, width, height, context.x + 20, context.row_top(2) + 5, false);
    if (app->application_view != ApplicationView::large || !render(app, frame, window))
        return false;

    select_page(app, PROCESSES);
    app->all_users = true;
    app->first = 0;
    open_context_menu(app, width, height, 88, PROCESS_HEADER + 5);
    if (app->context_menu != ContextMenu::process || !render(app, frame, window))
        return false;
    if (const char* prefix = SDL_getenv("TASKMGR_SCREENSHOT_PREFIX")) {
        char path[4096];
        const int length = snprintf(path, sizeof(path), "%s-process-menu.png", prefix);
        if (length < 0 || static_cast<size_t>(length) >= sizeof(path) || !frame.write_png(path))
            return false;
    }
    return true;
}

static bool check_sessions_menu(App* app, SDL_Window* window, opentaskman::gui::CairoFrame& frame)
{
    using opentaskman::core::Result;
    using opentaskman::core::UserInfo;
    using opentaskman::platform::SessionSample;
    app->sessions = Result<SessionSample>::success({
        {{"test-1", UserInfo{"fixture", "Fixture"}}, {"test-2", UserInfo{"fixture", "Fixture"}}},
        std::chrono::steady_clock::now()
    });
    int width, height;
    if (!SDL_GetWindowSize(window, &width, &height))
        return false;
    select_page(app, SESSIONS);
    click(app, window, width, height, 30, HEADER + 5, false);
    if (app->selected_session_id != "test-1")
        return false;
    move_session_selection(app, height, SDLK_DOWN);
    if (app->selected_session_id != "test-2")
        return false;
    open_context_menu(app, width, height, 30, HEADER + 5);
    if (app->context_menu != ContextMenu::session || app->selected_session_id != "test-1" ||
        !render(app, frame, window))
        return false;
    const auto menu = root_popup(app, width, height);
    click(app, window, width, height, menu.x + 20, menu.row_top(1) + 5, false);
    char* clipboard = SDL_GetClipboardText();
    const bool copied = clipboard && strcmp(clipboard, "test-1") == 0;
    SDL_free(clipboard);
    return copied && app->context_menu == ContextMenu::none;
}

static bool edit_process_search(App* app, const SDL_Event& event)
{
    if (app->page != PROCESSES || !app->process_search_focus)
        return false;
    if (event.type == SDL_EVENT_TEXT_INPUT) {
        if (app->process_query.size() + strlen(event.text.text) > 256)
            return false;
        app->process_query += event.text.text;
    } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_BACKSPACE) {
        if (app->process_query.empty())
            return false;
        const char* begin = app->process_query.data();
        const char* end = begin + app->process_query.size();
        SDL_StepBackUTF8(begin, &end);
        app->process_query.resize(static_cast<std::size_t>(end - begin));
    } else {
        return false;
    }
    app->first = 0;
    app->selected = {};
    refresh_process_access(app);
    return true;
}

static bool check_process_search(App* app, SDL_Window* window, opentaskman::gui::CairoFrame& frame)
{
    if (!app->snapshot.count)
        return false;
    select_page(app, PROCESSES);
    app->all_users = true;
    int width, height;
    if (!SDL_GetWindowSize(window, &width, &height))
        return false;
    click(app, window, width, height, width - 25, 68, false);
    if (!app->process_search_focus)
        return false;
    const auto sample_name = std::string(app->snapshot.items[0].name).substr(0, 3);
    std::string query;
    for (unsigned char ch : sample_name) {
        if (ch >= 128)
            break;
        query += static_cast<char>(SDL_toupper(ch));
    }
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_INPUT;
    const std::string typed = query + "!";
    event.text.text = typed.c_str();
    if (!edit_process_search(app, event) || app->process_query != typed)
        return false;
    event = {};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.key = SDLK_BACKSPACE;
    if (!edit_process_search(app, event) || app->process_query != query || !render(app, frame, window))
        return false;
    const auto rows = matching_processes(app);
    if (rows.empty() || !select_process_row(app, width, height, 30, PROCESS_HEADER + 2) ||
        app->selected.pid != rows.front()->pid)
        return false;
    SDL_StopTextInput(window);
    app->process_search_focus = false;
    app->process_query = "OpenTaskMan test filter that cannot match a process";
    const bool empty = matching_processes(app).empty() &&
                       !select_process_row(app, width, height, 30, PROCESS_HEADER + 2);
    app->process_query.clear();
    return empty;
}

static bool check_services_menu(App* app, SDL_Window* window, opentaskman::gui::CairoFrame& frame)
{
    app->services = opentaskman::platform::Services::success({
        {"first", 42, {}, "Running", "system"}, {"second", 0, {}, "Active", "system"}
    });
    app->service_sort = 0;
    int width, height;
    if (!SDL_GetWindowSize(window, &width, &height))
        return false;
    select_page(app, SERVICES);
    click(app, window, width, height, 30, HEADER + 5, false);
    if (!selected_service(app) || selected_service(app)->name != "first")
        return false;
    move_service_selection(app, height, SDLK_DOWN);
    open_keyboard_context(app);
    if (app->context_menu != ContextMenu::service || menu_enabled(app, Action::copy_service_pid))
        return false;
    open_context_menu(app, width, height, 30, HEADER + 5);
    if (app->context_menu != ContextMenu::service || !menu_enabled(app, Action::copy_service_pid) ||
        !render(app, frame, window))
        return false;
    const auto menu = root_popup(app, width, height);
    click(app, window, width, height, menu.x + 20, menu.row_top(1) + 5, false);
    char* clipboard = SDL_GetClipboardText();
    const bool copied = clipboard && strcmp(clipboard, "42") == 0;
    SDL_free(clipboard);
    return copied && app->context_menu == ContextMenu::none;
}

#ifdef __linux__
static bool check_wine_channel_menu(App* app, SDL_Window* window, const char* pid_text)
{
    char* end = nullptr;
    const auto pid = SDL_strtoul(pid_text, &end, 10);
    if (!pid || *end)
        return false;
    for (size_t i = 0; i < app->snapshot.count; ++i)
        if (app->snapshot.items[i].pid == pid) {
            app->selected = app->snapshot.items[i];
            break;
        }
    if (app->selected.pid != pid)
        return false;

    app->page = PROCESSES;
    refresh_process_access(app);
    if (!menu_enabled(app, Action::debug_channels))
        return false;
    int width, height;
    if (!SDL_GetWindowSize(window, &width, &height))
        return false;
    activate_menu(app, window, height, Action::debug_channels);
    const auto wait_for_channels = [&] {
        const auto deadline = SDL_GetTicks() + 5000;
        while (app->channel_job.valid() && SDL_GetTicks() < deadline) {
            update_channels(app);
            SDL_Delay(5);
        }
        if (!app->channel_error.empty())
            SDL_Log("Wine channel smoke test: %s", app->channel_error.c_str());
        return !app->channel_job.valid() && app->channel_error.empty();
    };
    if (!app->channel_window.native() || !wait_for_channels())
        return false;
    const auto row = std::ranges::find(app->channels, "otm_fixture",
                                      &opentaskman::platform::DebugChannel::name);
    if (row == app->channels.end() || !row->editable)
        return false;
    app->selected_channel = static_cast<int>(row - app->channels.begin());
    app->selected_debug_class = 0;
    const bool before = row->enabled(DebugClass::trace);
    toggle_debug_class(app);
    if (!wait_for_channels() || row->enabled(DebugClass::trace) == before)
        return false;
    toggle_debug_class(app);
    const bool restored = wait_for_channels() && row->enabled(DebugClass::trace) == before;
    app->channel_window.close();
    return restored;
}
#endif

static int run(SDL_Window* window, SDL_Renderer* renderer, bool smoke)
{
    SDL_SetWindowMinimumSize(window, 384, 370);
    App app{};
    update_theme(&app);
    app.sort = BY_PID;
    app.window = window;
    opentaskman::gui::CairoFrame frame{*renderer};
    using namespace std::chrono_literals;
    opentaskman::gui::SnapshotWorker worker{opentaskman::gui::make_system_collector()};
    app.worker = &worker;
    bool sampled = true;
    if (smoke) {
        for (int i = 0; i < 2; ++i) {
            if (i)
                SDL_Delay(100);
            worker.request({.applications = true, .networking = true, .sessions = true,
                            .services = SDL_getenv("TASKMGR_EXPECT_SERVICES") != nullptr});
            auto report = worker.wait_next(5s);
            sampled = report && apply_snapshot(&app, *report) && sampled;
        }
        if (const char* expected = SDL_getenv("TASKMGR_EXPECT_APPLICATION")) {
            bool found = false;
            for (size_t i = 0; i < app.applications.count; ++i)
                found |= strcmp(expected, app.applications.items[i].title) == 0;
            if (!found)
                SDL_Log("Expected application not listed: %s", expected);
            sampled = sampled && found;
        }
        if (SDL_getenv("TASKMGR_EXPECT_NETWORK") &&
            (!app.networking.loaded() || app.networking.rows().empty() || app.networking.error())) {
            SDL_Log("Networking check failed: %s", app.networking.error() ?
                    app.networking.error()->detail.c_str() : "No network interfaces were reported.");
            sampled = false;
        }
        if (SDL_getenv("TASKMGR_EXPECT_SESSIONS") && (!app.sessions || !app.sessions->value())) {
            const auto* error = app.sessions ? app.sessions->error() : nullptr;
            SDL_Log("Users check failed: %s", error ? error->detail.c_str() : "No session sample was collected.");
            sampled = false;
        }
        if (SDL_getenv("TASKMGR_EXPECT_SERVICES") && (!app.services || !app.services->value())) {
            const auto* error = app.services ? app.services->error() : nullptr;
            SDL_Log("Services check failed: %s", error ? error->detail.c_str() : "No service sample was collected.");
            sampled = false;
        }
        if (const char* name = SDL_getenv("TASKMGR_EXPECT_SERVICE_NAME")) {
            const auto* rows = app.services ? app.services->value() : nullptr;
            if (!rows || std::ranges::find(*rows, name, &opentaskman::platform::Service::name) == rows->end()) {
                SDL_Log("Expected active service not listed: %s", name);
                sampled = false;
            }
        }
        if (!app.services) {
            app.services = opentaskman::platform::Services::success({
                {"background", 0, "A service without a PID", "Active", "system"},
                {"second", 20, "Second service", "Running", "system"},
                {"first", 10, "First service", "Running", "system"},
            });
            app.service_sort = 1;
            sort_services(&app);
            const auto& rows = *app.services->value();
            sampled = sampled && rows[0].pid == 10 && rows[1].pid == 20 && rows[2].pid == 0;
        }
        const bool expect_performance = SDL_getenv("TASKMGR_EXPECT_PERFORMANCE") != nullptr;
        if (expect_performance || SDL_getenv("TASKMGR_EXPECT_CPU_CORES")) {
            const auto& points = app.performance.points();
            const bool has_core_rate = !points.empty() &&
                std::any_of(points.back().cores.begin(), points.back().cores.end(),
                            [](const auto& entry) { return entry.second.has_value(); });
            sampled = sampled && has_core_rate;
            if (expect_performance)
                sampled = sampled && points.size() >= 2 && points.back().cpu && points.back().memory &&
                          app.performance.latest().swap.total_bytes && app.performance.latest().swap.used_bytes;
        }
        sampled = sampled && app.snapshot.count > 0 && (app.networking.loaded() || app.networking.error()) &&
                  app.sessions.has_value();
    } else {
        request_refresh(&app);
    }

    bool ok = render(&app, frame, window);
    if (smoke && ok) {
        const char* prefix = SDL_getenv("TASKMGR_SCREENSHOT_PREFIX");
        for (int page = APPLICATIONS; ok && page < PAGE_COUNT; ++page) {
            if (page != APPLICATIONS) {
                app.page = page;
                ok = render(&app, frame, window);
            }
            if (ok && prefix) {
                char path[4096];
                const int screenshot = page == SERVICES ? PAGE_COUNT - 1 : page > SERVICES ? page - 1 : page;
                int length = snprintf(path, sizeof(path), "%s-%d.png", prefix, screenshot);
                ok = length >= 0 && static_cast<size_t>(length) < sizeof(path) && frame.write_png(path);
            }
        }
    }
    if (smoke && ok) {
        app.page = PERFORMANCE;
        app.per_cpu_history = true;
        ok = render(&app, frame, window);
        if (ok) {
            if (const char* prefix = SDL_getenv("TASKMGR_SCREENSHOT_PREFIX")) {
                char path[4096];
                const int length = snprintf(path, sizeof(path), "%s-cores.png", prefix);
                ok = length >= 0 && static_cast<size_t>(length) < sizeof(path) && frame.write_png(path);
            }
        }
    }
    if (smoke && ok) {
        const char* prefix = SDL_getenv("TASKMGR_SCREENSHOT_PREFIX");
        auto save_dialog = [&](const auto& dialog, const char* suffix) {
            if (!prefix)
                return true;
            char path[4096];
            const int length = snprintf(path, sizeof(path), "%s-%s.png", prefix, suffix);
            return length >= 0 && static_cast<size_t>(length) < sizeof(path) && dialog.write_png(path);
        };
        ok = app.run_dialog.open(window, true) && save_dialog(app.run_dialog, "new-task");
        app.run_dialog.close();
        if (ok)
            ok = app.about_dialog.open(window, true) && save_dialog(app.about_dialog, "about");
        app.about_dialog.close();
        if (ok)
            ok = app.help_dialog.open(window, true) && save_dialog(app.help_dialog, "contents");
        app.help_dialog.close();
        if (ok) {
            app.channel_caption = "Wine debug channel fixture";
            app.channels = {{"fixture", 0x8a, true}, {"fixed", 0x03, false}};
            app.selected_channel = 0;
            ok = app.channel_window.open(window, "Edit Debug Channels", channel_width, channel_height, true) &&
                 app.channel_window.render(paint_channels, &app) && save_dialog(app.channel_window, "debug-channels");
            if (ok) {
                SDL_Event key{};
                key.type = SDL_EVENT_KEY_DOWN;
                key.key.windowID = SDL_GetWindowID(app.channel_window.native());
                key.key.key = SDLK_RIGHT;
                ok = handle_channels(&app, key) && app.selected_debug_class == 1;
                key.key.key = SDLK_DOWN;
                ok = ok && handle_channels(&app, key) && app.selected_channel == 1;
                SDL_Event mouse{};
                mouse.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
                mouse.button.windowID = key.key.windowID;
                mouse.button.button = SDL_BUTTON_LEFT;
                mouse.button.x = check_start + 3 * check_column_width + 25;
                mouse.button.y = channel_top + channel_row_height + 7;
                ok = ok && handle_channels(&app, mouse) && app.selected_debug_class == 3 &&
                     app.channels[1].flags == 0x03;
                key.key.key = SDLK_ESCAPE;
                ok = ok && handle_channels(&app, key) && !app.channel_window.native();
            }
            app.channel_window.close();
        }
    }
    if (smoke && ok)
        ok = check_classic_menus(&app, window, frame) && check_sessions_menu(&app, window, frame) &&
             check_process_search(&app, window, frame) && check_services_menu(&app, window, frame);
#ifdef __linux__
    if (smoke && ok)
        if (const char* wine_pid = SDL_getenv("TASKMGR_WINE_LINUX_PID"))
            ok = check_wine_channel_menu(&app, window, wine_pid);
#endif
    bool running = !smoke;
    while (running && ok) {
        SDL_Event event;
        bool redraw = false;
        if (SDL_WaitEventTimeout(&event, 100) &&
            !app.run_dialog.handle(event) && !app.about_dialog.handle(event) && !app.help_dialog.handle(event) && !handle_affinity(&app, event) &&
            !handle_channels(&app, event)) {
            const bool dialog_open = app.run_dialog.active() || app.about_dialog.active() || app.help_dialog.active() || app.affinity_dialog.native() || app.channel_window.native();
            int width, height;
            SDL_GetWindowSize(window, &width, &height);
            switch (event.type) {
            case SDL_EVENT_QUIT:
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED: running = false; break;
            case SDL_EVENT_WINDOW_MINIMIZED:
                if (!dialog_open && app.tray)
                    SDL_HideWindow(window);
                break;
            case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            case SDL_EVENT_WINDOW_FOCUS_LOST:
            case SDL_EVENT_MOUSE_BUTTON_UP:
            case SDL_EVENT_MOUSE_MOTION: {
                const auto scroll = list_scroll(&app, width, height);
                if (!dialog_open && app.main_scrollbar.handle(event, scroll.bar, *scroll.first))
                    redraw = true;
                if (!dialog_open && event.type == SDL_EVENT_MOUSE_MOTION && app.main_scrollbar.grab < 0)
                    redraw |= hover_menu(&app, width, height, static_cast<int>(event.motion.x),
                                         static_cast<int>(event.motion.y));
                break;
            }
            case SDL_EVENT_SYSTEM_THEME_CHANGED:
                update_theme(&app);
                app.help_dialog.redraw();
                if (app.affinity_dialog.native())
                    redraw_affinity(&app);
                if (app.channel_window.native() && !app.channel_window.render(paint_channels, &app))
                    snprintf(app.status, sizeof(app.status), "Could not render Edit Debug Channels: %s", SDL_GetError());
                redraw = true;
                break;
            case SDL_EVENT_WINDOW_EXPOSED:
            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: redraw = true; break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (!dialog_open && event.button.button == SDL_BUTTON_LEFT) {
                    const auto scroll = list_scroll(&app, width, height);
                    if (!app.menu && app.context_menu == ContextMenu::none &&
                        app.main_scrollbar.handle(event, scroll.bar, *scroll.first)) {
                        redraw = true;
                        break;
                    }
                    click(&app, window, width, height, (int)event.button.x, (int)event.button.y,
                          event.button.clicks >= 2);
                    redraw = true;
                } else if (!dialog_open && event.button.button == SDL_BUTTON_RIGHT) {
                    open_context_menu(&app, width, height, static_cast<int>(event.button.x),
                                      static_cast<int>(event.button.y));
                    redraw = true;
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                if (dialog_open)
                    break;
                if (app.page == APPLICATIONS) {
                    app.first_application -= event.wheel.y > 0 ? 3 : event.wheel.y < 0 ? -3 : 0;
                    clamp_application_scroll(&app, width, height);
                    redraw = true;
                } else if (app.page == PERFORMANCE && app.per_cpu_history) {
                    app.history_cpu_row = SDL_clamp(app.history_cpu_row +
                        (event.wheel.y < 0 ? 1 : event.wheel.y > 0 ? -1 : 0), 0,
                        cpu_history_layout(&app, width, height).last_scroll_row());
                    redraw = true;
                } else if (app.page == SERVICES) {
                    scroll_services(&app, height, event.wheel.y > 0 ? -3 : event.wheel.y < 0 ? 3 : 0);
                } else if (app.page == SESSIONS) {
                    scroll_sessions(&app, height, event.wheel.y > 0 ? -3 : event.wheel.y < 0 ? 3 : 0);
                    redraw = true;
                } else if (app.page == NETWORKING) {
                    app.first_network -= event.wheel.y > 0 ? 3 : event.wheel.y < 0 ? -3 : 0;
                    clamp_network_scroll(&app, height);
                    redraw = true;
                } else if (app.page == PROCESSES) {
                    app.first -= event.wheel.y > 0 ? 3 : event.wheel.y < 0 ? -3 : 0;
                    clamp_scroll(&app, height);
                    redraw = true;
                }
                break;
            case SDL_EVENT_TEXT_INPUT:
                if (!dialog_open)
                    redraw |= edit_process_search(&app, event);
                break;
            case SDL_EVENT_KEY_DOWN:
                if (dialog_open)
                    break;
                if (edit_process_search(&app, event)) {
                    redraw = true;
                } else if (app.process_search_focus &&
                           (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_RETURN)) {
                    app.process_search_focus = false;
                    SDL_StopTextInput(window);
                    redraw = true;
                } else if (app.page == PROCESSES && event.key.key == SDLK_F &&
                           (event.key.mod & SDL_KMOD_CTRL)) {
                    app.process_search_focus = SDL_StartTextInput(window);
                    redraw = true;
                } else if (event.key.key == SDLK_ESCAPE && (app.context_menu != ContextMenu::none || app.menu)) {
                    if (app.flyout != Flyout::none)
                        app.flyout = Flyout::none;
                    else
                        close_menus(&app);
                    redraw = true;
                } else if (event.key.key == SDLK_APPLICATION ||
                           (event.key.key == SDLK_F10 && (event.key.mod & SDL_KMOD_SHIFT))) {
                    open_keyboard_context(&app);
                    redraw = true;
                } else if (menu_key(&app, window, width, height, event.key.key)) {
                    redraw = true;
                } else if (event.key.key == SDLK_TAB && (event.key.mod & SDL_KMOD_CTRL)) {
                    const int count = PAGE_COUNT;
                    const int direction = event.key.mod & SDL_KMOD_SHIFT ? -1 : 1;
                    if (app.process_search_focus) {
                        app.process_search_focus = false;
                        SDL_StopTextInput(window);
                    }
                    select_page(&app, (app.page + direction + count) % count);
                    redraw = true;
                } else if (event.key.key == SDLK_F5) {
                    app.status[0] = '\0';
                    request_refresh(&app);
                    redraw = true;
                } else if ((app.page == SESSIONS || app.page == SERVICES) && !app.menu && app.context_menu == ContextMenu::none &&
                           (event.key.key == SDLK_UP || event.key.key == SDLK_DOWN ||
                            event.key.key == SDLK_HOME || event.key.key == SDLK_END)) {
                    if (app.page == SERVICES)
                        move_service_selection(&app, height, event.key.key);
                    else
                        move_session_selection(&app, height, event.key.key);
                    redraw = true;
                } else if (event.key.key == SDLK_PAGEUP || event.key.key == SDLK_PAGEDOWN) {
                    int direction = event.key.key == SDLK_PAGEUP ? -1 : 1;
                    if (app.page == APPLICATIONS) {
                        app.first_application += direction * visible_applications(&app, width, height);
                        clamp_application_scroll(&app, width, height);
                    } else if (app.page == PERFORMANCE && app.per_cpu_history) {
                        const auto layout = cpu_history_layout(&app, width, height);
                        app.history_cpu_row = SDL_clamp(app.history_cpu_row +
                            direction * layout.rows, 0, layout.last_scroll_row());
                    } else if (app.page == SERVICES) {
                        scroll_services(&app, height, direction * visible_session_rows(height));
                    } else if (app.page == SESSIONS) {
                        scroll_sessions(&app, height, direction * visible_session_rows(height));
                    } else if (app.page == NETWORKING) {
                        app.first_network += direction * visible_network_rows(height);
                        clamp_network_scroll(&app, height);
                    } else if (app.page == PROCESSES) {
                        app.first += direction * visible_rows(height);
                        clamp_scroll(&app, height);
                    }
                    redraw = true;
                } else if (event.key.key == SDLK_DELETE && !event.key.repeat) {
                    if (app.page == APPLICATIONS)
                        act_on_application(&app, true);
                    else
                        end_selected(&app, window);
                    redraw = true;
                } else if (app.page == APPLICATIONS && event.key.key == SDLK_RETURN &&
                           !event.key.repeat) {
                    act_on_application(&app, false, true);
                    redraw = true;
                }
                break;
            }
        }
        redraw |= update_channels(&app);
        if (app.run_dialog.update()) {
            app.status[0] = '\0';
            request_refresh(&app);
            redraw = true;
        }
        if (running && app.refresh.due(std::chrono::steady_clock::now()))
            request_refresh(&app);
        if (running) {
            if (auto report = worker.take()) {
                apply_snapshot(&app, *report);
                redraw = true;
            }
        }
        if (running && redraw)
            ok = render(&app, frame, window);
    }
    if (!ok)
        SDL_Log("Rendering failed: %s", SDL_GetError());
    if (app.tray)
        SDL_DestroyTray(app.tray);
    snapshot_free(&app.snapshot);
    applications_free(&app.applications);
    return ok && (!smoke || sampled) ? 0 : 1;
}

int main(int argc, char** argv)
{
    const bool smoke = argc == 2 && strcmp(argv[1], "--smoke-test") == 0;
    SDL_SetAppMetadata("OpenTaskMan", nullptr, "org.opentaskman.OpenTaskMan");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL initialization failed: %s", SDL_GetError());
        return 1;
    }

    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    if (!SDL_CreateWindowAndRenderer("OpenTaskMan", 394, 510,
            SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
            (smoke ? SDL_WINDOW_HIDDEN : 0), &window, &renderer)) {
        SDL_Log("Window initialization failed: %s", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    const int status = run(window, renderer, smoke);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return status;
}
