#ifndef TASKMGR_APPLICATIONS_H
#define TASKMGR_APPLICATIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    APPLICATION_NATIVE,
    APPLICATION_X11,
    APPLICATION_PLASMA
} ApplicationBackend;

typedef enum {
    APPLICATION_MINIMIZE,
    APPLICATION_MAXIMIZE
} ApplicationWindowState;

typedef enum {
    APPLICATION_TILE_HORIZONTAL,
    APPLICATION_TILE_VERTICAL,
    APPLICATION_CASCADE
} WindowArrangement;

typedef struct {
    uintptr_t id;
    uint32_t pid;
    ApplicationBackend backend;
    bool hung;
    bool can_switch;
    bool can_close;
    bool can_minimize;
    bool can_maximize;
    bool can_arrange;
    char key[64];
    char title[512];
} Application;

typedef struct {
    Application *items;
    size_t count;
    bool available;
} ApplicationList;

bool applications_add(ApplicationList *list, const Application *application);
void applications_free(ApplicationList *list);
bool application_same(const Application *a, const Application *b);
void applications_read(ApplicationList *list);
bool application_action(const Application *application, bool close_window);
bool application_set_window_state(const Application *application, ApplicationWindowState state);

bool applications_arrange(const Application *items, size_t count, WindowArrangement layout);

#ifdef __cplusplus
}
#endif

#endif
