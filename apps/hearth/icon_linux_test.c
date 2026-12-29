#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

uint64_t hearth_set_window_icon(const uint32_t *words, size_t count);

static int failures = 0;

static void check(int ok, const char *name) {
    if (ok) {
        printf("ok %s\n", name);
    } else {
        printf("not ok %s\n", name);
        failures++;
    }
}

static xcb_atom_t make_atom(xcb_connection_t *conn, const char *name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(conn, cookie, NULL);
    if (!reply) return XCB_ATOM_NONE;
    xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

static xcb_window_t test_window(xcb_connection_t *conn, xcb_screen_t *screen, uint32_t pid, const char *machine, const char *wm_class) {
    xcb_window_t window = xcb_generate_id(conn);
    xcb_create_window(conn, XCB_COPY_FROM_PARENT, window, screen->root, 0, 0, 20, 20, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, 0, NULL);
    xcb_atom_t pid_atom = make_atom(conn, "_NET_WM_PID");
    xcb_change_property(conn, XCB_PROP_MODE_REPLACE, window, pid_atom, XCB_ATOM_CARDINAL, 32, 1, &pid);
    xcb_change_property(conn, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_CLIENT_MACHINE, XCB_ATOM_STRING, 8,
        (uint32_t)strlen(machine), machine);
    if (wm_class) {
        size_t first = strlen(wm_class);
        size_t total = first + 1u + strlen(wm_class + first + 1u) + 1u;
        xcb_change_property(conn, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8,
            (uint32_t)total, wm_class);
    }
    return window;
}

static xcb_get_property_reply_t *read_icon(xcb_connection_t *conn, xcb_window_t window) {
    xcb_atom_t icon = make_atom(conn, "_NET_WM_ICON");
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, window, icon, XCB_ATOM_CARDINAL, 0, 2000000);
    return xcb_get_property_reply(conn, cookie, NULL);
}

static int property_equals(xcb_connection_t *conn, xcb_window_t window, const uint32_t *words, size_t count) {
    xcb_get_property_reply_t *reply = read_icon(conn, window);
    if (!reply) return 0;
    uint32_t actual = (uint32_t)xcb_get_property_value_length(reply);
    int ok = reply->format == 32 && reply->type == XCB_ATOM_CARDINAL && actual == count * 4u
        && (count == 0 || memcmp(xcb_get_property_value(reply), words, count * 4u) == 0);
    free(reply);
    return ok;
}

static int property_missing(xcb_connection_t *conn, xcb_window_t window) {
    xcb_get_property_reply_t *reply = read_icon(conn, window);
    if (!reply) return 0;
    int ok = xcb_get_property_value_length(reply) == 0;
    free(reply);
    return ok;
}

static xcb_window_t find_pid_window(xcb_connection_t *conn, xcb_window_t parent, xcb_atom_t pid_atom, uint32_t pid, int depth) {
    if (depth <= 0) return XCB_WINDOW_NONE;
    xcb_query_tree_cookie_t cookie = xcb_query_tree(conn, parent);
    xcb_query_tree_reply_t *reply = xcb_query_tree_reply(conn, cookie, NULL);
    if (!reply) return XCB_WINDOW_NONE;
    xcb_window_t *children = xcb_query_tree_children(reply);
    int count = xcb_query_tree_children_length(reply);
    xcb_window_t found = XCB_WINDOW_NONE;
    for (int i = 0; i < count && found == XCB_WINDOW_NONE; i++) {
        xcb_window_t child = children[i];
        xcb_get_property_cookie_t pc = xcb_get_property(conn, 0, child, pid_atom, XCB_ATOM_CARDINAL, 0, 1);
        xcb_get_property_reply_t *pr = xcb_get_property_reply(conn, pc, NULL);
        uint32_t value = 0;
        if (pr && xcb_get_property_value_length(pr) >= 4) memcpy(&value, xcb_get_property_value(pr), 4);
        free(pr);
        if (value == pid) {
            found = child;
        } else {
            found = find_pid_window(conn, child, pid_atom, pid, depth - 1);
        }
    }
    free(reply);
    return found;
}

static int query_window(uint32_t pid) {
    const char *display = getenv("DISPLAY");
    if (!display || display[0] == '\0') return 1;
    int screen_number = 0;
    xcb_connection_t *conn = xcb_connect(display, &screen_number);
    if (!conn || xcb_connection_has_error(conn)) {
        if (conn) xcb_disconnect(conn);
        return 1;
    }
    xcb_screen_iterator_t iterator = xcb_setup_roots_iterator(xcb_get_setup(conn));
    for (int i = 0; i < screen_number && iterator.rem > 0; i++) xcb_screen_next(&iterator);
    if (iterator.rem <= 0) {
        xcb_disconnect(conn);
        return 1;
    }
    xcb_atom_t pid_atom = make_atom(conn, "_NET_WM_PID");
    xcb_window_t window = find_pid_window(conn, iterator.data->root, pid_atom, pid, 3);
    if (window == XCB_WINDOW_NONE) {
        xcb_disconnect(conn);
        return 1;
    }
    xcb_get_property_reply_t *reply = read_icon(conn, window);
    if (!reply || reply->format != 32 || reply->type != XCB_ATOM_CARDINAL) {
        free(reply);
        xcb_disconnect(conn);
        return 1;
    }
    uint32_t *words = (uint32_t *)xcb_get_property_value(reply);
    uint32_t count = (uint32_t)xcb_get_property_value_length(reply) / 4u;
    const uint32_t sizes[] = {16, 24, 32, 48, 64, 128, 256};
    uint64_t at = 0;
    int ok = 1;
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        if (at + 2 > count || words[at] != sizes[i] || words[at + 1] != sizes[i]) {
            ok = 0;
            break;
        }
        at += 2u + (uint64_t)sizes[i] * (uint64_t)sizes[i];
    }
    if (at != count || count != 90190u) ok = 0;
    int opaque = 0;
    for (uint32_t i = 0; i < count; i++) {
        if ((words[i] >> 24) != 0) opaque = 1;
    }
    if (!opaque) ok = 0;
    if (ok) printf("ok window icon has 7 sizes and %u words\n", count);
    free(reply);
    xcb_disconnect(conn);
    return ok ? 0 : 1;
}

static int run_tests(void) {
    const char *saved_display = getenv("DISPLAY");
    char *display_copy = saved_display ? strdup(saved_display) : NULL;
    const uint32_t small[] = {2, 2, 0x11223344u, 0x55667788u, 0x99AABBCCu, 0xDDEEFF11u};
    const uint32_t tiny[] = {1, 1, 0xFF00FF00u};

    unsetenv("DISPLAY");
    check(hearth_set_window_icon(small, 6) == 0, "no DISPLAY fails cleanly");
    if (display_copy) setenv("DISPLAY", display_copy, 1);

    check(hearth_set_window_icon(NULL, 6) == 0, "null words fails cleanly");
    check(hearth_set_window_icon(small, 0) == 0, "empty stream fails cleanly");
    check(hearth_set_window_icon(small, 1) == 0, "truncated header fails cleanly");
    check(hearth_set_window_icon(small, 4) == 0, "truncated pixels fail cleanly");

    const char *display = getenv("DISPLAY");
    if (!display || display[0] == '\0') {
        printf("not ok DISPLAY is required for X11 tests\n");
        free(display_copy);
        return 1;
    }
    int screen_number = 0;
    xcb_connection_t *conn = xcb_connect(display, &screen_number);
    if (!conn || xcb_connection_has_error(conn)) {
        printf("not ok X11 connection failed\n");
        if (conn) xcb_disconnect(conn);
        free(display_copy);
        return 1;
    }
    xcb_screen_iterator_t iterator = xcb_setup_roots_iterator(xcb_get_setup(conn));
    for (int i = 0; i < screen_number && iterator.rem > 0; i++) xcb_screen_next(&iterator);
    xcb_screen_t *screen = iterator.data;
    uint32_t me = (uint32_t)getpid();
    uint32_t other = me + 7777u;
    char host[256] = {0};
    if (gethostname(host, sizeof(host) - 1) != 0) {
        printf("not ok read the host name\n");
        xcb_disconnect(conn);
        free(display_copy);
        return 1;
    }
    xcb_window_t decoy = test_window(conn, screen, other, host, "hearth\0Hearth\0");
    xcb_window_t remote = test_window(conn, screen, me, "another-machine", "hearth\0Hearth\0");
    xcb_flush(conn);

    check(hearth_set_window_icon(small, 6) == 0, "another process window is not matched");
    check(property_missing(conn, decoy), "decoy window has no icon");

    check(property_missing(conn, remote), "same pid on another machine has no icon");

    xcb_window_t own = test_window(conn, screen, me, host, "hearth\0Hearth\0");
    xcb_flush(conn);
    check(hearth_set_window_icon(small, 6) == 1, "window with this pid receives the icon");
    check(property_equals(conn, own, small, 6), "property matches the packed words");
    check(property_missing(conn, decoy), "decoy still has no icon");

    const uint32_t zero_width[] = {0, 2, 0u, 0u};
    const uint32_t huge_side[] = {4097, 1, 0u};
    const uint32_t bad_tail[] = {2, 2, 0u};
    check(hearth_set_window_icon(zero_width, 4) == 0, "zero width is rejected");
    check(hearth_set_window_icon(huge_side, 3) == 0, "oversized side is rejected");
    check(hearth_set_window_icon(bad_tail, 3) == 0, "truncated image tail is rejected");
    check(property_equals(conn, own, small, 6), "rejected input leaves the icon unchanged");

    xcb_atom_t client_list = make_atom(conn, "_NET_CLIENT_LIST");
    xcb_window_t listed[] = {decoy, remote, own};
    xcb_change_property(conn, XCB_PROP_MODE_REPLACE, screen->root, client_list, XCB_ATOM_WINDOW, 32, 3, listed);
    xcb_flush(conn);
    check(hearth_set_window_icon(tiny, 3) == 1, "client list lookup finds this pid window");
    check(property_equals(conn, own, tiny, 3), "client list path updates the icon");
    check(property_missing(conn, decoy), "client list path leaves the decoy alone");
    check(property_missing(conn, remote), "client list path leaves another machine alone");

    const size_t small_span = 2u + 16u * 16u;
    const size_t huge_pixels = 2048u * 2048u;
    const size_t huge_span = 2u + huge_pixels;
    size_t total = small_span + huge_span;
    uint32_t *buffer = calloc(total, sizeof(uint32_t));
    uint32_t *expected = calloc(small_span, sizeof(uint32_t));
    if (!buffer || !expected) {
        printf("not ok allocate prefix buffer\n");
        free(buffer);
        free(expected);
        xcb_disconnect(conn);
        free(display_copy);
        return 1;
    }
    expected[0] = 16;
    expected[1] = 16;
    buffer[0] = 16;
    buffer[1] = 16;
    for (uint32_t i = 0; i < 16u * 16u; i++) {
        uint32_t word = 0xFF000000u | i;
        buffer[2 + i] = word;
        expected[2 + i] = word;
    }
    buffer[small_span] = 2048;
    buffer[small_span + 1] = 2048;

    check(hearth_set_window_icon(buffer, total) == 1, "request size limit keeps the fitting prefix");
    check(property_equals(conn, own, expected, small_span), "prefix property drops the oversized trailing image");

    memset(buffer, 0, total * sizeof(uint32_t));
    buffer[0] = 2048;
    buffer[1] = 2048;
    buffer[huge_span] = 16;
    buffer[huge_span + 1] = 16;
    check(hearth_set_window_icon(buffer, total) == 0, "oversized leading image fails cleanly");
    check(property_equals(conn, own, expected, small_span), "failed oversized request leaves the icon unchanged");

    free(expected);
    free(buffer);
    xcb_destroy_window(conn, own);
    xcb_flush(conn);
    check(hearth_set_window_icon(small, 6) == 0, "closed window still in the client list fails cleanly");
    check(property_missing(conn, remote), "closing the window does not move the icon to another one");
    setenv("DISPLAY", ":65000", 1);
    check(hearth_set_window_icon(small, 6) == 0, "missing X server fails cleanly");
    if (display_copy) setenv("DISPLAY", display_copy, 1);
    xcb_destroy_window(conn, remote);
    xcb_destroy_window(conn, decoy);
    xcb_flush(conn);
    xcb_disconnect(conn);
    free(display_copy);
    if (failures == 0) printf("passed\n");
    return failures == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "query") == 0) {
        return query_window((uint32_t)strtoul(argv[2], NULL, 10));
    }
    if (argc < 2 || strcmp(argv[1], "all") != 0) {
        fprintf(stderr, "usage: icon_linux_test all | query PID\n");
        return 2;
    }
    return run_tests();
}
