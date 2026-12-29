#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

enum { ICON_HOST_WORDS = 64, ICON_HOST_BYTES = ICON_HOST_WORDS * 4 };

static xcb_atom_t icon_atom(xcb_connection_t *conn, const char *name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(conn, cookie, NULL);
    if (!reply) return XCB_ATOM_NONE;
    xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

static uint32_t icon_window_pid(xcb_connection_t *conn, xcb_window_t window, xcb_atom_t pid_atom) {
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, window, pid_atom, XCB_ATOM_CARDINAL, 0, 1);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(conn, cookie, NULL);
    if (!reply) return 0;
    uint32_t pid = 0;
    if (xcb_get_property_value_length(reply) >= 4) {
        memcpy(&pid, xcb_get_property_value(reply), 4);
    }
    free(reply);
    return pid;
}

static int icon_window_on_host(xcb_connection_t *conn, xcb_window_t window, const char *host) {
    size_t host_len = strlen(host);
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, window, XCB_ATOM_WM_CLIENT_MACHINE, XCB_ATOM_STRING, 0, ICON_HOST_WORDS);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(conn, cookie, NULL);
    if (!reply) return 0;
    int same = host_len > 0
        && (size_t)xcb_get_property_value_length(reply) == host_len
        && memcmp(xcb_get_property_value(reply), host, host_len) == 0;
    free(reply);
    return same;
}

static int icon_window_is_ours(xcb_connection_t *conn, xcb_window_t window, xcb_atom_t pid_atom, const char *host) {
    return icon_window_pid(conn, window, pid_atom) == (uint32_t)getpid() && icon_window_on_host(conn, window, host);
}

static xcb_window_t icon_find_window(xcb_connection_t *conn, xcb_window_t parent, xcb_atom_t pid_atom, const char *host, int depth) {
    if (depth <= 0) return XCB_WINDOW_NONE;
    xcb_query_tree_cookie_t cookie = xcb_query_tree(conn, parent);
    xcb_query_tree_reply_t *reply = xcb_query_tree_reply(conn, cookie, NULL);
    if (!reply) return XCB_WINDOW_NONE;
    xcb_window_t *children = xcb_query_tree_children(reply);
    int count = xcb_query_tree_children_length(reply);
    xcb_window_t found = XCB_WINDOW_NONE;
    for (int i = 0; i < count && found == XCB_WINDOW_NONE; i++) {
        xcb_window_t child = children[i];
        if (icon_window_is_ours(conn, child, pid_atom, host)) {
            found = child;
        } else {
            found = icon_find_window(conn, child, pid_atom, host, depth - 1);
        }
    }
    free(reply);
    return found;
}

static xcb_window_t icon_own_window(xcb_connection_t *conn, xcb_window_t root, xcb_atom_t client_list, xcb_atom_t pid_atom, const char *host) {
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, root, client_list, XCB_ATOM_WINDOW, 0, 4096);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(conn, cookie, NULL);
    xcb_window_t found = XCB_WINDOW_NONE;
    if (reply) {
        int count = xcb_get_property_value_length(reply) / 4;
        if (count > 0) {
            xcb_window_t *windows = (xcb_window_t *)xcb_get_property_value(reply);
            for (int i = 0; i < count; i++) {
                if (icon_window_is_ours(conn, windows[i], pid_atom, host)) {
                    found = windows[i];
                    break;
                }
            }
        }
        free(reply);
    }
    if (found == XCB_WINDOW_NONE) {
        found = icon_find_window(conn, root, pid_atom, host, 3);
    }
    return found;
}

static int icon_stream_valid(const uint32_t *words, size_t count) {
    size_t at = 0;
    while (at < count) {
        if (count - at < 2) return 0;
        uint32_t width = words[at];
        uint32_t height = words[at + 1];
        if (width == 0 || height == 0 || width > 4096u || height > 4096u) return 0;
        uint64_t pixels = (uint64_t)width * (uint64_t)height;
        if (pixels > (uint64_t)(count - at - 2)) return 0;
        at += 2 + (size_t)pixels;
    }
    return at == count;
}

static size_t icon_prefix_within(const uint32_t *words, size_t count, uint64_t budget) {
    uint64_t used = 0;
    size_t at = 0;
    while (at < count) {
        uint32_t width = words[at];
        uint32_t height = words[at + 1];
        uint64_t span = 2u + (uint64_t)width * (uint64_t)height;
        if (used + span > budget) break;
        used += span;
        at += (size_t)span;
    }
    return at;
}

uint64_t hearth_set_window_icon(const uint32_t *words, size_t count) {
    if (!words || count == 0 || !icon_stream_valid(words, count)) return 0;
    const char *display = getenv("DISPLAY");
    if (!display || display[0] == '\0') return 0;
    char host[ICON_HOST_BYTES] = {0};
    if (gethostname(host, sizeof(host) - 1) != 0) return 0;
    int screen_number = 0;
    xcb_connection_t *conn = xcb_connect(display, &screen_number);
    if (!conn || xcb_connection_has_error(conn)) {
        if (conn) xcb_disconnect(conn);
        return 0;
    }
    xcb_screen_iterator_t iterator = xcb_setup_roots_iterator(xcb_get_setup(conn));
    for (int i = 0; i < screen_number && iterator.rem > 0; i++) {
        xcb_screen_next(&iterator);
    }
    if (iterator.rem <= 0) {
        xcb_disconnect(conn);
        return 0;
    }
    xcb_window_t root = iterator.data->root;
    xcb_atom_t client_list = icon_atom(conn, "_NET_CLIENT_LIST");
    xcb_atom_t pid_atom = icon_atom(conn, "_NET_WM_PID");
    xcb_atom_t icon = icon_atom(conn, "_NET_WM_ICON");
    if (pid_atom == XCB_ATOM_NONE || icon == XCB_ATOM_NONE) {
        xcb_disconnect(conn);
        return 0;
    }
    xcb_window_t window = icon_own_window(conn, root, client_list, pid_atom, host);
    if (window == XCB_WINDOW_NONE) {
        xcb_disconnect(conn);
        return 0;
    }
    uint32_t max_words = xcb_get_maximum_request_length(conn);
    uint64_t budget = max_words > 16u ? (uint64_t)(max_words - 16u) : 0u;
    size_t limit = count;
    if ((uint64_t)limit > budget) {
        limit = icon_prefix_within(words, count, budget);
    }
    if (limit == 0) {
        xcb_disconnect(conn);
        return 0;
    }
    xcb_void_cookie_t cookie = xcb_change_property_checked(
        conn, XCB_PROP_MODE_REPLACE, window, icon, XCB_ATOM_CARDINAL, 32, (uint32_t)limit, words
    );
    xcb_generic_error_t *error = xcb_request_check(conn, cookie);
    uint64_t applied = !error && !xcb_connection_has_error(conn);
    free(error);
    xcb_disconnect(conn);
    return applied;
}
