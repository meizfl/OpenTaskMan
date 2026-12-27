#define WIN32_LEAN_AND_MEAN
#include "applications.h"

#include <windows.h>
#include <stdlib.h>
#include <limits.h>
#include <dwmapi.h>

static BOOL CALLBACK collect_window(HWND window, LPARAM parameter)
{
    ApplicationList *list = (ApplicationList *)parameter;
    HWND owner = GetWindow(window, GW_OWNER);
    LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!IsWindowVisible(window) || (style & WS_EX_TOOLWINDOW) ||
        (owner && !(style & WS_EX_APPWINDOW)) || window == GetShellWindow())
        return TRUE;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
        cloaked)
        return TRUE;

    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId())
        return TRUE;
    WCHAR title[512];
    if (!GetWindowTextW(window, title, 512))
        return TRUE;
    const LONG_PTR window_style = GetWindowLongPtrW(window, GWL_STYLE);
    Application application = {
        .id = (uintptr_t)window, .pid = pid, .hung = IsHungAppWindow(window) != 0,
        .can_switch = true, .can_close = true,
        .can_arrange = (window_style & WS_THICKFRAME) != 0,
        .can_minimize = (window_style & WS_MINIMIZEBOX) != 0,
        .can_maximize = (window_style & WS_MAXIMIZEBOX) != 0
    };
    if (!WideCharToMultiByte(CP_UTF8, 0, title, -1, application.title,
                             sizeof(application.title), NULL, NULL))
        return TRUE;
    return applications_add(list, &application);
}

void applications_read(ApplicationList *list)
{
    list->available = EnumWindows(collect_window, (LPARAM)list) != 0;
}

bool application_action(const Application *application, bool close_window)
{
    HWND window = (HWND)application->id;
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(window, &pid) || pid != application->pid)
        return false;
    if (close_window)
        return PostMessageW(window, WM_CLOSE, 0, 0) != 0;
    if (IsIconic(window))
        ShowWindowAsync(window, SW_RESTORE);
    return SetForegroundWindow(window) != 0;
}


bool application_set_window_state(const Application *application, ApplicationWindowState state)
{
    HWND window = (HWND)application->id;
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(window, &pid) || pid != application->pid)
        return false;
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    if (state == APPLICATION_MINIMIZE && (style & WS_MINIMIZEBOX))
        return IsIconic(window) || ShowWindowAsync(window, SW_MINIMIZE) != 0;
    if (state == APPLICATION_MAXIMIZE && (style & WS_MAXIMIZEBOX))
        return IsZoomed(window) || ShowWindowAsync(window, SW_MAXIMIZE) != 0;
    return false;
}

bool applications_arrange(const Application *items, size_t count, WindowArrangement layout)
{
    if (!count || count > UINT_MAX || count > SIZE_MAX / sizeof(HWND))
        return false;
    HWND *windows = calloc(count, sizeof(*windows));
    if (!windows)
        return false;
    size_t i;
    for (i = 0; i < count; ++i) {
        const HWND window = (HWND)items[i].id;
        DWORD pid = 0;
        if (!items[i].can_arrange || !GetWindowThreadProcessId(window, &pid) ||
            pid != items[i].pid || !IsWindowVisible(window))
            break;
        windows[i] = window;
    }
    bool ok = false;
    if (i == count) {
        RECT work;
        const HMONITOR monitor = MonitorFromWindow(windows[0], MONITOR_DEFAULTTONEAREST);
        MONITORINFO info = {.cbSize = sizeof(info)};
        if (GetMonitorInfoW(monitor, &info)) {
            work = info.rcWork;
            const WORD arranged = layout == APPLICATION_CASCADE
                ? CascadeWindows(NULL, 0, &work, (UINT)count, windows)
                : TileWindows(NULL, layout == APPLICATION_TILE_HORIZONTAL ? MDITILE_HORIZONTAL :
                              MDITILE_VERTICAL, &work, (UINT)count, windows);
            ok = arranged == count;
        }
    }
    free(windows);
    return ok;
}
