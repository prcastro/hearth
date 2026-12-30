#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

enum { X11_HOST_WORDS = 64, X11_HOST_BYTES = X11_HOST_WORDS * 4 };

static xcb_atom_t x11_atom(xcb_connection_t *conn, const char *name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(conn, cookie, NULL);
    if (!reply) return XCB_ATOM_NONE;
    xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

static uint32_t x11_window_pid(xcb_connection_t *conn, xcb_window_t window, xcb_atom_t pid_atom) {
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

static int x11_window_on_host(xcb_connection_t *conn, xcb_window_t window, const char *host) {
    size_t host_len = strlen(host);
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, window, XCB_ATOM_WM_CLIENT_MACHINE, XCB_ATOM_STRING, 0, X11_HOST_WORDS);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(conn, cookie, NULL);
    if (!reply) return 0;
    int same = host_len > 0
        && (size_t)xcb_get_property_value_length(reply) == host_len
        && memcmp(xcb_get_property_value(reply), host, host_len) == 0;
    free(reply);
    return same;
}

static int x11_window_is_ours(xcb_connection_t *conn, xcb_window_t window, xcb_atom_t pid_atom, const char *host) {
    return x11_window_pid(conn, window, pid_atom) == (uint32_t)getpid() && x11_window_on_host(conn, window, host);
}
