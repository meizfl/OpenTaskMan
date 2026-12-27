#include "applications.h"

#include "taskmgr-plasma-client.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

void applications_read_x11(ApplicationList *list);
bool application_action_x11(const Application *application, bool close_window);

typedef struct PlasmaWindow {
    struct PlasmaWindow *next;
    struct org_kde_plasma_window *proxy;
    Application application;
    uint32_t state;
    bool transient;
    bool closed;
} PlasmaWindow;

typedef struct {
    struct wl_display *display;
    struct wl_registry *registry;
    struct org_kde_plasma_window_management *manager;
    PlasmaWindow *windows;
    bool failed;
} Plasma;

static int window_event(const void *implementation, void *target, uint32_t opcode,
                        const struct wl_message *message, union wl_argument *args)
{
    (void)implementation;
    (void)opcode;
    PlasmaWindow *window = wl_proxy_get_user_data(target);
    if (strcmp(message->name, "title_changed") == 0)
        snprintf(window->application.title, sizeof(window->application.title), "%s", args[0].s);
    else if (strcmp(message->name, "state_changed") == 0)
        window->state = args[0].u;
    else if (strcmp(message->name, "pid_changed") == 0)
        window->application.pid = args[0].u;
    else if (strcmp(message->name, "parent_window") == 0)
        window->transient = args[0].o != NULL;
    else if (strcmp(message->name, "unmapped") == 0)
        window->closed = true;
    return 0;
}

static int manager_event(const void *implementation, void *target, uint32_t opcode,
                         const struct wl_message *message, union wl_argument *args)
{
    (void)implementation;
    (void)opcode;
    if (strcmp(message->name, "window_with_uuid") != 0)
        return 0;
    Plasma *plasma = wl_proxy_get_user_data(target);
    PlasmaWindow *window = calloc(1, sizeof(*window));
    if (!window) {
        plasma->failed = true;
        return 0;
    }
    window->proxy = org_kde_plasma_window_management_get_window_by_uuid(plasma->manager, args[1].s);
    if (!window->proxy) {
        plasma->failed = true;
        free(window);
        return 0;
    }
    window->application.id = args[0].u;
    window->application.backend = APPLICATION_PLASMA;
    snprintf(window->application.key, sizeof(window->application.key), "%s", args[1].s);
    window->next = plasma->windows;
    plasma->windows = window;
    if (wl_proxy_add_dispatcher((struct wl_proxy *)window->proxy, window_event, NULL, window) < 0)
        plasma->failed = true;
    return 0;
}

static void global(void *data, struct wl_registry *registry, uint32_t name,
                   const char *interface, uint32_t version)
{
    Plasma *plasma = data;
    if (strcmp(interface, org_kde_plasma_window_management_interface.name) != 0 ||
        version < 17 || plasma->manager)
        return;
    plasma->manager = wl_registry_bind(registry, name, &org_kde_plasma_window_management_interface, 17);
    if (!plasma->manager ||
        wl_proxy_add_dispatcher((struct wl_proxy *)plasma->manager, manager_event, NULL, plasma) < 0)
        plasma->failed = true;
}

static void global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data;
    (void)registry;
    (void)name;
}

static bool read_plasma(Plasma *plasma)
{
    static const struct wl_registry_listener listener = {global, global_remove};
    const char *display = getenv("WAYLAND_DISPLAY");
    if (!display || !*display)
        return false;
    plasma->display = wl_display_connect(NULL);
    if (!plasma->display)
        return false;
    plasma->registry = wl_display_get_registry(plasma->display);
    return plasma->registry && wl_registry_add_listener(plasma->registry, &listener, plasma) == 0 &&
           wl_display_roundtrip(plasma->display) >= 0 && plasma->manager && !plasma->failed &&
           wl_display_roundtrip(plasma->display) >= 0 && !plasma->failed &&
           wl_display_roundtrip(plasma->display) >= 0 && !plasma->failed;
}

static void free_plasma(Plasma *plasma)
{
    while (plasma->windows) {
        PlasmaWindow *window = plasma->windows;
        plasma->windows = window->next;
        wl_proxy_destroy((struct wl_proxy *)window->proxy);
        free(window);
    }
    if (plasma->manager)
        org_kde_plasma_window_management_destroy(plasma->manager);
    if (plasma->registry)
        wl_registry_destroy(plasma->registry);
    if (plasma->display)
        wl_display_disconnect(plasma->display);
}

void applications_read(ApplicationList *list)
{
    Plasma plasma = {0};
    if (read_plasma(&plasma)) {
        list->available = true;
        for (PlasmaWindow *window = plasma.windows; window; window = window->next) {
            Application *app = &window->application;
            if (window->closed || window->transient || !app->title[0] ||
                app->pid == (uint32_t)getpid() ||
                (window->state & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_SKIPTASKBAR))
                continue;
            app->can_switch = true;
            app->can_minimize = (window->state & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MINIMIZABLE) != 0;
            app->can_maximize = (window->state & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MAXIMIZABLE) != 0;
            app->can_close = (window->state & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_CLOSEABLE) != 0;
            if (!applications_add(list, app))
                break;
        }
    }
    free_plasma(&plasma);
    if (!list->available)
        applications_read_x11(list);
}

static bool plasma_action(const Application *application, bool close_window, uint32_t state,
                          uint32_t allowed)
{
    Plasma plasma = {0};
    bool ok = false;
    if (read_plasma(&plasma)) {
        for (PlasmaWindow *window = plasma.windows; window; window = window->next) {
            if (window->closed || !application_same(&window->application, application))
                continue;
            if (allowed && !(window->state & allowed))
                break;
            if (close_window)
                org_kde_plasma_window_close(window->proxy);
            else
                org_kde_plasma_window_set_state(window->proxy, state, state);
            ok = wl_display_roundtrip(plasma.display) >= 0;
            break;
        }
    }
    free_plasma(&plasma);
    return ok;
}

bool application_action(const Application *application, bool close_window)
{
    if (application->backend == APPLICATION_X11)
        return application_action_x11(application, close_window);
    return plasma_action(application, close_window, ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_ACTIVE,
                        close_window ? ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_CLOSEABLE : 0);
}

bool application_state_x11(const Application *app, ApplicationWindowState state);
bool applications_arrange_x11(const Application *items, size_t count, WindowArrangement layout);

bool applications_arrange(const Application *items, size_t count, WindowArrangement layout)
{
    return applications_arrange_x11(items, count, layout);
}

bool application_set_window_state(const Application *application, ApplicationWindowState state)
{
    if (application->backend == APPLICATION_X11)
        return application_state_x11(application, state);
    if (application->backend != APPLICATION_PLASMA)
        return false;
    if (state == APPLICATION_MINIMIZE)
        return plasma_action(application, false, ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MINIMIZED,
                            ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MINIMIZABLE);
    if (state == APPLICATION_MAXIMIZE)
        return plasma_action(application, false, ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MAXIMIZED,
                            ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MAXIMIZABLE);
    return false;
}
