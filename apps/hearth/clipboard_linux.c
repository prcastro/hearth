#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <xcb/xcb.h>

#define HEARTH_CLIPBOARD_MAX (64ull * 1024ull * 1024ull)
#define HEARTH_CLIPBOARD_IDLE_NS 2000000000ull
#define HEARTH_CLIPBOARD_HARD_NS 5000000000ull
#define HEARTH_CLIPBOARD_TOO_LARGE 2

#define HEARTH_TOKEN_SLOTS 8u

typedef struct {
    uint64_t token;
    uint8_t *data;
    size_t len;
} TokenSlot;

static pthread_mutex_t token_mu = PTHREAD_MUTEX_INITIALIZER;
static TokenSlot token_slots[HEARTH_TOKEN_SLOTS];
static uint64_t next_token = 1u;

static uint64_t token_store(uint8_t *data, size_t len) {
    pthread_mutex_lock(&token_mu);
    unsigned int slot = HEARTH_TOKEN_SLOTS;
    for (unsigned int i = 0u; i < HEARTH_TOKEN_SLOTS; i++) {
        if (token_slots[i].token == 0u) {
            slot = i;
            break;
        }
    }
    uint64_t token = 0u;
    if (slot < HEARTH_TOKEN_SLOTS) {
        token = next_token++;
        if (token == 0u) token = next_token++;
        token_slots[slot].token = token;
        token_slots[slot].data = data;
        token_slots[slot].len = len;
    }
    pthread_mutex_unlock(&token_mu);
    return token;
}

uint64_t hearth_clipboard_image_copy(uint64_t token, uint8_t *out, size_t out_cap) {
    if (token == 0u || !out || out_cap == 0u) return 0u;
    uint64_t copied = 0u;
    pthread_mutex_lock(&token_mu);
    for (unsigned int i = 0u; i < HEARTH_TOKEN_SLOTS; i++) {
        if (token_slots[i].token == token) {
            if (out_cap >= token_slots[i].len) {
                memcpy(out, token_slots[i].data, token_slots[i].len);
                copied = (uint64_t)token_slots[i].len;
            }
            break;
        }
    }
    pthread_mutex_unlock(&token_mu);
    return copied;
}

void hearth_clipboard_image_free(uint64_t token) {
    if (token == 0u) return;
    uint8_t *data = NULL;
    pthread_mutex_lock(&token_mu);
    for (unsigned int i = 0u; i < HEARTH_TOKEN_SLOTS; i++) {
        if (token_slots[i].token == token) {
            data = token_slots[i].data;
            token_slots[i].token = 0u;
            token_slots[i].data = NULL;
            token_slots[i].len = 0u;
            break;
        }
    }
    pthread_mutex_unlock(&token_mu);
    free(data);
}

static uint64_t mono_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static uint64_t deadline_add(uint64_t base, uint64_t delta) {
    return base > UINT64_MAX - delta ? UINT64_MAX : base + delta;
}

enum {
    X11_NOTHING = 0,
    X11_FOUND = 1,
    X11_REFUSED = 3,
};

typedef struct {
    xcb_connection_t *conn;
    xcb_window_t win;
    xcb_atom_t clipboard;
    xcb_atom_t incr_atom;
    xcb_atom_t prop;
    uint8_t *data;
    size_t len;
    bool incremental;
    bool done;
    bool ok;
    bool too_large;
} X11Read;

static int x11_property_size(xcb_connection_t *conn, xcb_window_t win, xcb_atom_t prop, xcb_atom_t incr, bool *is_incr, uint64_t *size_out) {
    *is_incr = false;
    *size_out = 0u;
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, win, prop, XCB_GET_PROPERTY_TYPE_ANY, 0u, 0u);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(conn, cookie, NULL);
    if (!reply) return -1;
    int result = 0;
    if (incr != XCB_ATOM_NONE && reply->type == incr) {
        *is_incr = true;
    } else if (reply->format != 8u) {
        result = -1;
    } else {
        *size_out = reply->bytes_after;
    }
    free(reply);
    return result;
}

static int x11_append(X11Read *state, const uint8_t *bytes, size_t n) {
    if (n == 0u) return 0;
    if ((uint64_t)n > HEARTH_CLIPBOARD_MAX - state->len) return HEARTH_CLIPBOARD_TOO_LARGE;
    size_t need = state->len + n;
    uint8_t *next = realloc(state->data, need);
    if (!next) return -1;
    state->data = next;
    memcpy(state->data + state->len, bytes, n);
    state->len = need;
    return 0;
}

static int x11_read_property(X11Read *state, xcb_atom_t prop, uint64_t *idle_deadline) {
    bool is_incr = false;
    uint64_t size = 0u;
    int check = x11_property_size(state->conn, state->win, prop, state->incr_atom, &is_incr, &size);
    if (check != 0) {
        state->done = true;
        state->ok = false;
        return check;
    }
    if (is_incr && !state->incremental) {
        state->incremental = true;
        xcb_get_property_reply_t *drop = xcb_get_property_reply(
            state->conn,
            xcb_get_property(state->conn, 1, state->win, prop, XCB_GET_PROPERTY_TYPE_ANY, 0u, 1u),
            NULL
        );
        free(drop);
        xcb_flush(state->conn);
        *idle_deadline = deadline_add(mono_ns(), HEARTH_CLIPBOARD_IDLE_NS);
        return 0;
    }
    if (is_incr) {
        state->done = true;
        state->ok = false;
        return -1;
    }
    if (size > HEARTH_CLIPBOARD_MAX || size > HEARTH_CLIPBOARD_MAX - state->len) {
        state->too_large = true;
        state->done = true;
        state->ok = false;
        xcb_delete_property(state->conn, state->win, prop);
        xcb_flush(state->conn);
        return HEARTH_CLIPBOARD_TOO_LARGE;
    }
    if (size == 0u) {
        xcb_get_property_reply_t *drop = xcb_get_property_reply(
            state->conn,
            xcb_get_property(state->conn, 1, state->win, prop, XCB_GET_PROPERTY_TYPE_ANY, 0u, 0u),
            NULL
        );
        free(drop);
        xcb_flush(state->conn);
        state->done = true;
        state->ok = true;
        return 0;
    }
    if (size > (uint64_t)(UINT32_MAX - 3u)) {
        state->done = true;
        state->ok = false;
        return -1;
    }
    uint32_t words = (uint32_t)((size + 3u) / 4u);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(
        state->conn,
        xcb_get_property(state->conn, 1, state->win, prop, XCB_GET_PROPERTY_TYPE_ANY, 0u, words),
        NULL
    );
    if (!reply) {
        state->done = true;
        state->ok = false;
        return -1;
    }
    int vlen = xcb_get_property_value_length(reply);
    int result = 0;
    if (reply->format != 8u || reply->bytes_after != 0u || vlen < 0 || (uint64_t)vlen != size) {
        result = -1;
    } else {
        const uint8_t *value = (const uint8_t *)xcb_get_property_value(reply);
        result = x11_append(state, value, (size_t)vlen);
    }
    free(reply);
    if (result != 0) {
        if (result == HEARTH_CLIPBOARD_TOO_LARGE) state->too_large = true;
        state->done = true;
        state->ok = false;
        return result;
    }
    xcb_flush(state->conn);
    *idle_deadline = deadline_add(mono_ns(), HEARTH_CLIPBOARD_IDLE_NS);
    if (!state->incremental) {
        state->done = true;
        state->ok = true;
    }
    return 0;
}

static int x11_request_target(xcb_connection_t *conn, xcb_window_t win, xcb_atom_t clipboard, xcb_atom_t target, xcb_atom_t prop, xcb_atom_t incr_atom, X11Read *out) {
    memset(out, 0, sizeof(*out));
    out->conn = conn;
    out->win = win;
    out->clipboard = clipboard;
    out->incr_atom = incr_atom;
    out->prop = prop;
    int status = 0;
    bool not_found = false;
    xcb_delete_property(conn, win, prop);
    xcb_convert_selection(conn, win, clipboard, target, prop, XCB_CURRENT_TIME);
    xcb_flush(conn);
    uint64_t start = mono_ns();
    uint64_t deadline = deadline_add(start, HEARTH_CLIPBOARD_IDLE_NS);
    uint64_t hard_end = deadline_add(start, HEARTH_CLIPBOARD_HARD_NS);
    int fd = xcb_get_file_descriptor(conn);
    while (!out->done) {
        xcb_generic_event_t *event = NULL;
        while (!out->done && mono_ns() < hard_end && (event = xcb_poll_for_event(conn)) != NULL) {
            uint8_t type = event->response_type & 0x7fu;
            if (type == XCB_SELECTION_NOTIFY) {
                const xcb_selection_notify_event_t *sn = (const xcb_selection_notify_event_t *)event;
                if (sn->requestor == win && sn->selection == clipboard && sn->target == target) {
                    if (sn->property == XCB_ATOM_NONE) {
                        not_found = true;
                        out->done = true;
                        out->ok = false;
                    } else {
                        status = x11_read_property(out, sn->property, &deadline);
                    }
                }
            } else if (type == XCB_PROPERTY_NOTIFY) {
                const xcb_property_notify_event_t *pn = (const xcb_property_notify_event_t *)event;
                if (out->incremental && pn->window == win && pn->atom == prop && pn->state == XCB_PROPERTY_NEW_VALUE) {
                    status = x11_read_property(out, prop, &deadline);
                }
            }
            free(event);
        }
        if (out->done) break;
        if (xcb_connection_has_error(conn)) {
            status = -1;
            break;
        }
        uint64_t now = mono_ns();
        uint64_t limit = deadline < hard_end ? deadline : hard_end;
        if (now >= limit) break;
        uint64_t wait_ns = limit - now;
        int wait_ms = (int)((wait_ns + 999999u) / 1000000u);
        if (wait_ms < 1) wait_ms = 1;
        if (wait_ms > 50) wait_ms = 50;
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        int polled = poll(&pfd, 1, wait_ms);
        if (polled < 0) {
            if (errno == EINTR) continue;
            status = -1;
            break;
        }
        if (polled > 0 && (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) {
            status = -1;
            break;
        }
    }
    if (out->ok && out->len > 0u) return X11_FOUND;
    free(out->data);
    out->data = NULL;
    out->len = 0u;
    if (out->too_large) return HEARTH_CLIPBOARD_TOO_LARGE;
    if (not_found) return X11_REFUSED;
    return status < 0 ? -1 : X11_NOTHING;
}

static xcb_atom_t intern_atom(xcb_connection_t *conn, const char *name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0u, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(conn, cookie, NULL);
    if (!reply) return XCB_ATOM_NONE;
    xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

static int x11_read_clipboard(uint8_t **data_out, size_t *len_out) {
    *data_out = NULL;
    *len_out = 0u;
    const char *display = getenv("DISPLAY");
    if (!display || display[0] == '\0') return 0;
    int screen_num = 0;
    xcb_connection_t *conn = xcb_connect(NULL, &screen_num);
    if (!conn) return 0;
    if (xcb_connection_has_error(conn)) {
        xcb_disconnect(conn);
        return 0;
    }
    int result = 0;
    xcb_window_t win = XCB_WINDOW_NONE;
    xcb_atom_t clipboard = intern_atom(conn, "CLIPBOARD");
    xcb_atom_t png = intern_atom(conn, "image/png");
    xcb_atom_t xpng = intern_atom(conn, "image/x-png");
    xcb_atom_t incr = intern_atom(conn, "INCR");
    xcb_atom_t prop = intern_atom(conn, "HEARTH_CLIPBOARD_IMAGE_SELECTION");
    if (clipboard == XCB_ATOM_NONE || png == XCB_ATOM_NONE || incr == XCB_ATOM_NONE || prop == XCB_ATOM_NONE || xcb_connection_has_error(conn)) goto done;
    xcb_get_selection_owner_reply_t *owner = xcb_get_selection_owner_reply(
        conn,
        xcb_get_selection_owner(conn, clipboard),
        NULL
    );
    if (!owner) goto done;
    bool has_owner = owner->owner != XCB_WINDOW_NONE;
    free(owner);
    if (!has_owner) goto done;
    xcb_screen_iterator_t screens = xcb_setup_roots_iterator(xcb_get_setup(conn));
    for (int i = 0; i < screen_num && screens.rem > 0; i++) xcb_screen_next(&screens);
    xcb_screen_t *screen = screens.data;
    if (!screen) goto done;
    win = xcb_generate_id(conn);
    uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_create_window(conn, screen->root_depth, win, screen->root, 0, 0, 1, 1, 0,
        XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, XCB_CW_EVENT_MASK, &mask);
    if (xcb_connection_has_error(conn)) goto done;
    xcb_flush(conn);
    xcb_atom_t targets[2] = { png, xpng };
    for (unsigned int i = 0u; i < 2u; i++) {
        if (targets[i] == XCB_ATOM_NONE) continue;
        X11Read read;
        int status = x11_request_target(conn, win, clipboard, targets[i], prop, incr, &read);
        if (status == X11_REFUSED) continue;
        if (status == X11_FOUND) {
            *data_out = read.data;
            *len_out = read.len;
        } else {
            result = status;
        }
        break;
    }
done:
    if (win != XCB_WINDOW_NONE) {
        xcb_destroy_window(conn, win);
        xcb_flush(conn);
    }
    if (conn) xcb_disconnect(conn);
    return result;
}

int32_t hearth_clipboard_image_read(uint64_t *out_token, uint64_t *out_len) {
    if (out_token) *out_token = 0u;
    if (out_len) *out_len = 0u;
    if (!out_token || !out_len) return 1;
    uint8_t *data = NULL;
    size_t len = 0u;
    int status = x11_read_clipboard(&data, &len);
    if (status == HEARTH_CLIPBOARD_TOO_LARGE) {
        free(data);
        return HEARTH_CLIPBOARD_TOO_LARGE;
    }
    if (status < 0) {
        free(data);
        return 1;
    }
    if (!data || len == 0u) {
        free(data);
        return 0;
    }
    if (len > HEARTH_CLIPBOARD_MAX) {
        free(data);
        return HEARTH_CLIPBOARD_TOO_LARGE;
    }
    uint64_t token = token_store(data, len);
    if (token == 0u) {
        free(data);
        return 1;
    }
    *out_token = token;
    *out_len = (uint64_t)len;
    return 0;
}
