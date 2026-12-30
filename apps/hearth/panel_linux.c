#define _POSIX_C_SOURCE 200809L

#include "x11_identity.h"
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>

static atomic_bool busy;
static atomic_uint_fast64_t prepared;

static xcb_window_t find_panel(xcb_connection_t *conn, xcb_window_t root, uint64_t generation) {
    char host[X11_HOST_BYTES] = {0};
    if (gethostname(host, sizeof(host) - 1) != 0) return XCB_NONE;
    char name[64];
    int length = snprintf(name, sizeof(name), "Hearth sharing %" PRIu64, generation);
    xcb_atom_t pid = x11_atom(conn, "_NET_WM_PID");
    xcb_query_tree_reply_t *tree = xcb_query_tree_reply(conn, xcb_query_tree(conn, root), NULL);
    if (!tree) return XCB_NONE;
    xcb_window_t *children = xcb_query_tree_children(tree);
    xcb_window_t found = XCB_NONE;
    for (int i = xcb_query_tree_children_length(tree); i > 0; i--) {
        xcb_window_t child = children[i - 1];
        if (!x11_window_is_ours(conn, child, pid, host)) continue;
        xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, child, XCB_ATOM_WM_NAME,
                                                          XCB_ATOM_STRING, 0, sizeof(name) / 4);
        xcb_get_property_reply_t *reply = xcb_get_property_reply(conn, cookie, NULL);
        if (!reply) continue;
        if (xcb_get_property_value_length(reply) == length &&
            !memcmp(xcb_get_property_value(reply), name, length)) found = child;
        free(reply);
        if (found) break;
    }
    free(tree);
    return found;
}

static bool set_hint(xcb_connection_t *conn, xcb_window_t panel, const char *name,
                     xcb_atom_t type, uint32_t count, const uint32_t *values) {
    xcb_atom_t atom = x11_atom(conn, name);
    if (!atom) return false;
    xcb_void_cookie_t cookie = xcb_change_property_checked(conn, XCB_PROP_MODE_REPLACE, panel,
        atom, type ? type : atom, 32, count, values);
    xcb_generic_error_t *error = xcb_request_check(conn, cookie);
    bool ok = !error && !xcb_connection_has_error(conn);
    free(error);
    return ok;
}

static bool prepare(xcb_connection_t *conn, int screen, uint64_t generation) {
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(conn));
    while (screen-- > 0 && it.rem) xcb_screen_next(&it);
    if (!it.rem) return false;
    xcb_window_t panel = find_panel(conn, it.data->root, generation);
    if (!panel) return false;
    uint32_t no_focus = 0;
    uint32_t undecorated[] = {2, 0, 0, 0, 0};
    uint32_t states[] = {
        x11_atom(conn, "_NET_WM_STATE_ABOVE"),
        x11_atom(conn, "_NET_WM_STATE_SKIP_TASKBAR"),
        x11_atom(conn, "_NET_WM_STATE_SKIP_PAGER"),
        x11_atom(conn, "_NET_WM_STATE_STICKY")
    };
    return set_hint(conn, panel, "_NET_WM_USER_TIME", XCB_ATOM_CARDINAL, 1, &no_focus)
        && set_hint(conn, panel, "_MOTIF_WM_HINTS", XCB_NONE, 5, undecorated)
        && set_hint(conn, panel, "_NET_WM_STATE", XCB_ATOM_ATOM, 4, states);
}

static void *configure_panel(void *arg) {
    uint64_t generation = (uintptr_t)arg;
    int screen = 0;
    xcb_connection_t *conn = xcb_connect(NULL, &screen);
    if (conn && !xcb_connection_has_error(conn) && prepare(conn, screen, generation)) {
        atomic_store(&prepared, generation);
    }
    if (conn) xcb_disconnect(conn);
    atomic_store(&busy, false);
    return NULL;
}

int32_t hearth_panel_start(uint64_t generation) {
    if (atomic_exchange(&busy, true)) return -1;
    pthread_t worker;
    if (pthread_create(&worker, NULL, configure_panel, (void *)(uintptr_t)generation)) {
        atomic_store(&busy, false);
        return -1;
    }
    pthread_detach(worker);
    return 0;
}

int32_t hearth_panel_status(uint64_t generation) {
    if (atomic_load(&busy)) return 0;
    return atomic_load(&prepared) == generation ? 1 : -1;
}
