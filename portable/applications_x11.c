#include "window_layout.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

typedef struct {
    xcb_connection_t *connection;
    xcb_window_t root;
} X11;

static xcb_atom_t atom(X11 *x11, const char *name)
{
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(x11->connection, 1, strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(x11->connection, cookie, NULL);
    xcb_atom_t result = reply ? reply->atom : XCB_ATOM_NONE;
    free(reply);
    return result;
}

static xcb_get_property_reply_t *property(X11 *x11, xcb_window_t window, xcb_atom_t name,
                                          xcb_atom_t type, uint32_t length)
{
    if (!name)
        return NULL;
    xcb_get_property_cookie_t cookie = xcb_get_property(x11->connection, 0, window, name,
                                                       type, 0, length);
    return xcb_get_property_reply(x11->connection, cookie, NULL);
}

static bool open_x11(X11 *x11)
{
    int screen_number;
    x11->connection = xcb_connect(NULL, &screen_number);
    if (xcb_connection_has_error(x11->connection))
        return false;
    xcb_screen_iterator_t screens = xcb_setup_roots_iterator(xcb_get_setup(x11->connection));
    while (screen_number-- > 0 && screens.rem)
        xcb_screen_next(&screens);
    if (!screens.rem)
        return false;
    x11->root = screens.data->root;
    return true;
}

static uint32_t owner_pid(X11 *x11, xcb_window_t window, xcb_atom_t pid_atom)
{
    xcb_get_property_reply_t *reply = property(x11, window, pid_atom, XCB_ATOM_CARDINAL, 1);
    uint32_t result = 0;
    if (reply && reply->format == 32 && reply->value_len)
        memcpy(&result, xcb_get_property_value(reply), sizeof(result));
    free(reply);
    return result;
}

static bool supports(X11 *x11, xcb_atom_t request);

void applications_read_x11(ApplicationList *list)
{
    X11 x11;
    if (!open_x11(&x11)) {
        xcb_disconnect(x11.connection);
        return;
    }
    xcb_get_property_reply_t *clients = property(&x11, x11.root, atom(&x11, "_NET_CLIENT_LIST"),
                                                 XCB_ATOM_WINDOW, 65536);
    if (clients && clients->format == 32) {
        list->available = true;
        xcb_atom_t pid_atom = atom(&x11, "_NET_WM_PID");
        xcb_atom_t name = atom(&x11, "_NET_WM_NAME");
        xcb_atom_t state = atom(&x11, "_NET_WM_STATE");
        xcb_atom_t skip = atom(&x11, "_NET_WM_STATE_SKIP_TASKBAR");
        xcb_atom_t active = atom(&x11, "_NET_ACTIVE_WINDOW");
        xcb_atom_t close = atom(&x11, "_NET_CLOSE_WINDOW");
        const bool can_arrange = supports(&x11, atom(&x11, "_NET_MOVERESIZE_WINDOW"));
        const bool can_maximize = supports(&x11, atom(&x11, "_NET_WM_STATE_MAXIMIZED_VERT")) &&
                                  supports(&x11, atom(&x11, "_NET_WM_STATE_MAXIMIZED_HORZ"));
        const xcb_window_t *windows = xcb_get_property_value(clients);
        for (uint32_t i = 0; i < clients->value_len; ++i) {
            xcb_get_property_reply_t *states = property(&x11, windows[i], state, XCB_ATOM_ATOM, 64);
            bool hidden = false;
            if (states && states->format == 32) {
                const xcb_atom_t *values = xcb_get_property_value(states);
                for (uint32_t j = 0; j < states->value_len; ++j)
                    hidden |= values[j] == skip;
            }
            free(states);
            if (hidden)
                continue;
            Application app = {
                .id = windows[i], .pid = owner_pid(&x11, windows[i], pid_atom),
                .backend = APPLICATION_X11, .can_switch = active != XCB_ATOM_NONE,
                .can_close = close != XCB_ATOM_NONE, .can_arrange = can_arrange,
                .can_maximize = can_maximize, .can_minimize = true
            };
            if (app.pid == (uint32_t)getpid())
                continue;
            xcb_get_property_reply_t *title = property(&x11, windows[i], name, XCB_GET_PROPERTY_TYPE_ANY, 128);
            if (!title || !title->value_len) {
                free(title);
                title = property(&x11, windows[i], XCB_ATOM_WM_NAME, XCB_GET_PROPERTY_TYPE_ANY, 128);
            }
            if (title && title->format == 8 && title->value_len) {
                snprintf(app.title, sizeof(app.title), "%.*s", (int)title->value_len,
                         (const char *)xcb_get_property_value(title));
                if (!app.pid)
                    app.can_switch = app.can_close = app.can_arrange =
                        app.can_minimize = app.can_maximize = false;
            }
            free(title);
            if (app.title[0] && !applications_add(list, &app))
                break;
        }
    }
    free(clients);
    xcb_disconnect(x11.connection);
}

bool application_action_x11(const Application *app, bool close_window)
{
    X11 x11;
    bool ok = false;
    if (open_x11(&x11) && app->pid &&
        owner_pid(&x11, (xcb_window_t)app->id, atom(&x11, "_NET_WM_PID")) == app->pid) {
        xcb_atom_t request = atom(&x11, close_window ? "_NET_CLOSE_WINDOW" : "_NET_ACTIVE_WINDOW");
        if (request) {
            xcb_client_message_event_t event = {
                .response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = (xcb_window_t)app->id,
                .type = request, .data.data32 = {close_window ? 0 : 2, close_window ? 2 : 0, 0, 0, 0}
            };
            xcb_void_cookie_t cookie = xcb_send_event_checked(x11.connection, 0, x11.root,
                XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
                (const char *)&event);
            xcb_generic_error_t *error = xcb_request_check(x11.connection, cookie);
            ok = error == NULL;
            free(error);
        }
    }
    xcb_disconnect(x11.connection);
    return ok;
}

static bool supports(X11 *x11, xcb_atom_t request)
{
    if (!request)
        return false;
    xcb_get_property_reply_t *reply = property(x11, x11->root, atom(x11, "_NET_SUPPORTED"),
                                               XCB_ATOM_ATOM, 4096);
    bool found = false;
    if (reply && reply->format == 32) {
        const xcb_atom_t *values = xcb_get_property_value(reply);
        for (uint32_t i = 0; i < reply->value_len; ++i)
            found |= values[i] == request;
    }
    free(reply);
    return found;
}

static bool send_request(X11 *x11, xcb_window_t window, xcb_atom_t request,
                         const uint32_t data[5])
{
    if (!request)
        return false;
    xcb_client_message_event_t event = {
        .response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = window, .type = request
    };
    memcpy(event.data.data32, data, sizeof(event.data.data32));
    xcb_void_cookie_t cookie = xcb_send_event_checked(x11->connection, 0, x11->root,
        XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,
        (const char *)&event);
    xcb_generic_error_t *error = xcb_request_check(x11->connection, cookie);
    const bool ok = error == NULL;
    free(error);
    return ok;
}

static bool maximize(X11 *x11, xcb_window_t window, bool enabled)
{
    return send_request(x11, window, atom(x11, "_NET_WM_STATE"),
        (uint32_t[]){enabled, atom(x11, "_NET_WM_STATE_MAXIMIZED_VERT"),
                     atom(x11, "_NET_WM_STATE_MAXIMIZED_HORZ"), 2, 0});
}

bool application_state_x11(const Application *app, ApplicationWindowState state)
{
    X11 x11;
    bool ok = false;
    if (open_x11(&x11) && app->pid &&
        owner_pid(&x11, (xcb_window_t)app->id, atom(&x11, "_NET_WM_PID")) == app->pid) {
        ok = state == APPLICATION_MAXIMIZE ? maximize(&x11, (xcb_window_t)app->id, true) :
            send_request(&x11, (xcb_window_t)app->id, atom(&x11, "WM_CHANGE_STATE"),
                         (uint32_t[]){3, 0, 0, 0, 0}); /* ICCCM IconicState */
    }
    xcb_disconnect(x11.connection);
    return ok;
}

bool applications_arrange_x11(const Application *items, size_t count, WindowArrangement layout)
{
    if (!count || count > UINT16_MAX)
        return false;
    X11 x11;
    bool ok = false;
    if (!open_x11(&x11))
        goto done;
    const xcb_atom_t move = atom(&x11, "_NET_MOVERESIZE_WINDOW");
    const xcb_atom_t pid_atom = atom(&x11, "_NET_WM_PID");
    if (!supports(&x11, move))
        goto done;
    for (size_t i = 0; i < count; ++i)
        if (items[i].backend != APPLICATION_X11 || !items[i].can_arrange || !items[i].pid ||
            owner_pid(&x11, (xcb_window_t)items[i].id, pid_atom) != items[i].pid)
            goto done;

    const uint32_t desktop = owner_pid(&x11, x11.root, atom(&x11, "_NET_CURRENT_DESKTOP"));
    xcb_get_property_reply_t *area = property(&x11, x11.root, atom(&x11, "_NET_WORKAREA"),
                                              XCB_ATOM_CARDINAL, 4096);
    if (!area || area->format != 32 || desktop >= area->value_len / 4) {
        free(area);
        goto done;
    }
    const uint32_t *rect = (const uint32_t *)xcb_get_property_value(area) + 4 * desktop;
    const uint32_t x = rect[0], y = rect[1], w = rect[2], h = rect[3];
    free(area);
    if (!w || !h || w > UINT16_MAX || h > UINT16_MAX)
        goto done;
    ok = true;
    for (size_t i = 0; i < count; ++i) {
        const WindowRect tile = window_layout_rect((WindowRect){x, y, w, h}, i, count, layout);
        const xcb_window_t window = (xcb_window_t)items[i].id;
        xcb_get_property_reply_t *frame = property(&x11, window, atom(&x11, "_NET_FRAME_EXTENTS"),
                                                   XCB_ATOM_CARDINAL, 4);
        uint64_t border_x = 0, border_y = 0;
        if (frame && frame->format == 32 && frame->value_len == 4) {
            const uint32_t *extents = xcb_get_property_value(frame);
            border_x = (uint64_t)extents[0] + extents[1];
            border_y = (uint64_t)extents[2] + extents[3];
        }
        free(frame);
        if (tile.width <= border_x || tile.height <= border_y) {
            ok = false;
            continue;
        }
        maximize(&x11, window, false);
        ok &= send_request(&x11, window, move,
            (uint32_t[]){1 | (15 << 8) | (2 << 12), tile.x, tile.y,
                         tile.width - (uint32_t)border_x, tile.height - (uint32_t)border_y});
    }
done:
    xcb_disconnect(x11.connection);
    return ok;
}
