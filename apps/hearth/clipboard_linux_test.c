#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xcb/xcb.h>

#include "clipboard_bmp.h"

int32_t hearth_clipboard_image_read(uint64_t *out_token, uint64_t *out_len);
uint64_t hearth_clipboard_image_copy(uint64_t token, uint8_t *out, size_t out_cap);
void hearth_clipboard_image_free(uint64_t token);

typedef enum {
    OWNER_SMALL,
    OWNER_INCR,
    OWNER_SLOW,
    OWNER_TEXT,
    OWNER_SILENT,
    OWNER_TOO_LARGE,
} OwnerMode;

static OwnerMode owner_mode = OWNER_SMALL;
static size_t owner_len = 0u;
static const uint8_t *owner_bytes = NULL;

static uint64_t mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static xcb_atom_t atom(xcb_connection_t *c, const char *name) {
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0u, (uint16_t)strlen(name), name), NULL);
    if (!reply) return XCB_ATOM_NONE;
    xcb_atom_t value = reply->atom;
    free(reply);
    return value;
}

static void send_selection_notify(xcb_connection_t *c, const xcb_selection_request_event_t *request, xcb_atom_t selection, xcb_atom_t property) {
    xcb_selection_notify_event_t notify;
    memset(&notify, 0, sizeof(notify));
    notify.response_type = XCB_SELECTION_NOTIFY;
    notify.time = request->time;
    notify.requestor = request->requestor;
    notify.selection = selection;
    notify.target = request->target;
    notify.property = property;
    xcb_send_event(c, 0, request->requestor, XCB_EVENT_MASK_NO_EVENT, (const char *)&notify);
    xcb_flush(c);
}

static void brief_pause(void) {
    struct timespec ts = { 0, 20000000 };
    nanosleep(&ts, NULL);
}

static void slow_pause(void) {
    struct timespec ts = { 0, 400000000 };
    nanosleep(&ts, NULL);
}

static void owner_child(int ready_fd) {
    int screen_num = 0;
    xcb_connection_t *c = NULL;
    for (int attempt = 0; attempt < 20; attempt++) {
        c = xcb_connect(NULL, &screen_num);
        if (c && !xcb_connection_has_error(c)) break;
        if (c) xcb_disconnect(c);
        c = NULL;
        brief_pause();
    }
    if (!c) _exit(2);
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(xcb_get_setup(c));
    for (int i = 0; i < screen_num && it.rem > 0; i++) xcb_screen_next(&it);
    xcb_screen_t *screen = it.data;
    if (!screen) _exit(2);
    xcb_window_t win = xcb_generate_id(c);
    uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE | XCB_EVENT_MASK_STRUCTURE_NOTIFY;
    xcb_create_window(c, screen->root_depth, win, screen->root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual, XCB_CW_EVENT_MASK, &mask);
    xcb_atom_t clipboard = atom(c, "CLIPBOARD");
    xcb_atom_t png = atom(c, "image/png");
    xcb_atom_t incr = atom(c, "INCR");
    bool owns = false;
    for (int attempt = 0; attempt < 20 && !owns; attempt++) {
        xcb_set_selection_owner(c, win, clipboard, XCB_CURRENT_TIME);
        xcb_flush(c);
        xcb_get_selection_owner_reply_t *owner = xcb_get_selection_owner_reply(c, xcb_get_selection_owner(c, clipboard), NULL);
        owns = owner && owner->owner == win;
        free(owner);
        if (!owns) brief_pause();
    }
    if (!owns) _exit(3);
    char ready = 'r';
    ssize_t wrote = write(ready_fd, &ready, 1u);
    close(ready_fd);
    (void)wrote;
    if (owner_mode == OWNER_SILENT) {
        for (;;) pause();
    }
    bool incr_active = false;
    xcb_window_t requestor = XCB_WINDOW_NONE;
    xcb_atom_t prop = XCB_ATOM_NONE;
    size_t offset = 0u;
    uint8_t *scratch = NULL;
    size_t scratch_len = 0u;
    if (owner_mode == OWNER_TOO_LARGE) {
        scratch_len = 1024u * 1024u;
        scratch = calloc(1u, scratch_len);
        if (!scratch) _exit(4);
    }
    for (;;) {
        xcb_generic_event_t *event = xcb_wait_for_event(c);
        if (!event) break;
        uint8_t type = event->response_type & 0x7fu;
        if (type == XCB_SELECTION_REQUEST) {
            const xcb_selection_request_event_t *sr = (const xcb_selection_request_event_t *)event;
            if (sr->selection != clipboard) {
                send_selection_notify(c, sr, clipboard, XCB_ATOM_NONE);
                free(event);
                continue;
            }
            if (sr->target != png || (owner_mode != OWNER_SMALL && owner_mode != OWNER_INCR && owner_mode != OWNER_SLOW && owner_mode != OWNER_TOO_LARGE)) {
                send_selection_notify(c, sr, clipboard, XCB_ATOM_NONE);
                free(event);
                continue;
            }
            xcb_atom_t out_prop = sr->property != XCB_ATOM_NONE ? sr->property : sr->target;
            if (owner_mode == OWNER_SLOW) slow_pause();
            if (owner_mode == OWNER_INCR || owner_mode == OWNER_SLOW || owner_mode == OWNER_TOO_LARGE) {
                uint32_t lower = (uint32_t)(owner_len > 0xffffffffu ? 0xffffffffu : owner_len);
                xcb_change_property(c, XCB_PROP_MODE_REPLACE, sr->requestor, out_prop, incr, 32u, 1u, &lower);
                uint32_t prop_mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
                xcb_change_window_attributes(c, sr->requestor, XCB_CW_EVENT_MASK, &prop_mask);
                incr_active = true;
                requestor = sr->requestor;
                prop = out_prop;
                offset = 0u;
                send_selection_notify(c, sr, clipboard, out_prop);
            } else {
                xcb_change_property(c, XCB_PROP_MODE_REPLACE, sr->requestor, out_prop, png, 8u, (uint32_t)owner_len, owner_bytes);
                send_selection_notify(c, sr, clipboard, out_prop);
            }
        } else if (type == XCB_PROPERTY_NOTIFY && incr_active) {
            const xcb_property_notify_event_t *pn = (const xcb_property_notify_event_t *)event;
            if (pn->window == requestor && pn->atom == prop && pn->state == XCB_PROPERTY_DELETE) {
                if (owner_mode == OWNER_SLOW) slow_pause();
                if (owner_mode == OWNER_TOO_LARGE) {
                    size_t chunk = scratch_len;
                    xcb_change_property(c, XCB_PROP_MODE_REPLACE, requestor, prop, png, 8u, (uint32_t)chunk, scratch);
                } else if (offset >= owner_len) {
                    xcb_change_property(c, XCB_PROP_MODE_REPLACE, requestor, prop, png, 8u, 0u, NULL);
                } else {
                    size_t chunk = owner_len - offset;
                    if (chunk > 65536u) chunk = 65536u;
                    xcb_change_property(c, XCB_PROP_MODE_REPLACE, requestor, prop, png, 8u, (uint32_t)chunk, owner_bytes + offset);
                    offset += chunk;
                }
                xcb_flush(c);
            }
        }
        free(event);
    }
    free(scratch);
    _exit(0);
}

static pid_t start_owner(int *ready_fd_out) {
    int fds[2];
    if (pipe(fds) != 0) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        close(fds[0]);
        owner_child(fds[1]);
        _exit(1);
    }
    close(fds[1]);
    char ready = 0;
    ssize_t got = read(fds[0], &ready, 1u);
    close(fds[0]);
    if (got != 1 || ready != 'r') {
        kill(pid, SIGKILL);
        int status = 0;
        waitpid(pid, &status, 0);
        fprintf(stderr, "owner failed got=%zd ready=%d status=%d\n", got, (int)ready, status);
        return -1;
    }
    *ready_fd_out = -1;
    return pid;
}

static void stop_owner(pid_t pid) {
    if (pid > 0) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
    }
}

static void check(bool condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(1);
    }
}

static void test_bmp_conversion(void) {
    uint8_t dib[128];
    uint8_t blank[128];
    memset(dib, 0, sizeof(dib));
    dib[0] = 124u;
    dib[4] = 1u;
    dib[8] = 1u;
    dib[12] = 1u;
    dib[14] = 32u;
    dib[16] = 3u;
    dib[20] = 4u;
    dib[40] = 0u; dib[41] = 0u; dib[42] = 255u; dib[43] = 0u;
    dib[44] = 0u; dib[45] = 255u; dib[46] = 0u; dib[47] = 0u;
    dib[48] = 255u; dib[49] = 0u; dib[50] = 0u; dib[51] = 0u;
    dib[52] = 0u; dib[53] = 0u; dib[54] = 0u; dib[55] = 255u;
    dib[124] = 16u;
    dib[125] = 32u;
    dib[126] = 64u;
    dib[127] = 128u;
    uint8_t *bmp = NULL;
    size_t bmp_len = 0u;
    check(hearth_dib_to_bmp(dib, sizeof(dib), 64u * 1024u * 1024u, &bmp, &bmp_len) == HEARTH_CLIPBOARD_DIB_OK, "V5 DIB converts");
    check(bmp != NULL && bmp_len == 142u, "V5 BMP length");
    check(bmp[0] == 'B' && bmp[1] == 'M', "BMP signature");
    check(bmp[2] == 142u && bmp[3] == 0u && bmp[4] == 0u && bmp[5] == 0u, "BMP file size");
    check(bmp[10] == 138u && bmp[11] == 0u, "BMP pixel offset");
    check(bmp[14 + 40] == 0u && bmp[14 + 42] == 255u, "V5 red mask kept");
    check(bmp[14 + 55] == 255u, "V5 alpha mask kept");
    check(memcmp(bmp + 14, dib, sizeof(dib)) == 0, "V5 payload kept");
    free(bmp);

    memcpy(blank, dib, sizeof(blank));
    blank[127] = 0u;
    check(hearth_dib_to_bmp(blank, sizeof(blank), 1024u, &bmp, &bmp_len) == HEARTH_CLIPBOARD_DIB_OK, "blank alpha DIB converts");
    check(bmp[14 + 55] == 0u, "a picture with no alpha at all becomes opaque");
    free(bmp);

    uint8_t bitfields[56];
    memset(bitfields, 0, sizeof(bitfields));
    bitfields[0] = 40u;
    bitfields[4] = 1u;
    bitfields[8] = 1u;
    bitfields[12] = 1u;
    bitfields[14] = 32u;
    bitfields[16] = 3u;
    bitfields[20] = 4u;
    bitfields[40] = 0u; bitfields[41] = 0u; bitfields[42] = 255u; bitfields[43] = 0u;
    bitfields[44] = 0u; bitfields[45] = 255u; bitfields[46] = 0u; bitfields[47] = 0u;
    bitfields[48] = 255u; bitfields[49] = 0u; bitfields[50] = 0u; bitfields[51] = 0u;
    bitfields[52] = 1u;
    check(hearth_dib_to_bmp(bitfields, sizeof(bitfields), 1024u, &bmp, &bmp_len) == HEARTH_CLIPBOARD_DIB_OK, "BITFIELDS DIB converts");
    check(bmp_len == 70u && bmp[10] == 66u, "BITFIELDS masks counted in offset");
    free(bmp);

    uint8_t indexed[40 + 1024 + 1];
    memset(indexed, 0, sizeof(indexed));
    indexed[0] = 40u;
    indexed[4] = 1u;
    indexed[8] = 1u;
    indexed[12] = 1u;
    indexed[14] = 8u;
    check(hearth_dib_to_bmp(indexed, sizeof(indexed), 4096u, &bmp, &bmp_len) == HEARTH_CLIPBOARD_DIB_OK, "indexed DIB converts");
    check(bmp_len == 14u + sizeof(indexed) && bmp[10] == (uint8_t)(14u + 40u + 1024u), "indexed palette offset");
    free(bmp);

    uint8_t core[12 + 3 + 4];
    memset(core, 0, sizeof(core));
    core[0] = 12u;
    core[4] = 1u;
    core[6] = 1u;
    core[8] = 1u;
    core[10] = 24u;
    check(hearth_dib_to_bmp(core, sizeof(core), 4096u, &bmp, &bmp_len) == HEARTH_CLIPBOARD_DIB_OK, "core DIB converts");
    check(bmp_len == 14u + sizeof(core) && bmp[10] == 14u + 12u, "core pixel offset");
    free(bmp);

    uint8_t bad[128];
    memset(bad, 0, sizeof(bad));
    uint8_t *out = NULL;
    size_t out_len = 0u;
    check(hearth_dib_to_bmp(bad, 3u, 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "short DIB rejected");
    bad[0] = 41u;
    check(hearth_dib_to_bmp(bad, 128u, 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "unknown header rejected");
    memcpy(bad, dib, sizeof(bad));
    bad[4] = 0u;
    check(hearth_dib_to_bmp(bad, sizeof(bad), 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "zero width rejected");
    memcpy(bad, dib, sizeof(bad));
    bad[8] = 0u; bad[9] = 0u; bad[10] = 0u; bad[11] = 128u;
    check(hearth_dib_to_bmp(bad, sizeof(bad), 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "INT_MIN height rejected");
    memcpy(bad, dib, sizeof(bad));
    bad[12] = 2u;
    check(hearth_dib_to_bmp(bad, sizeof(bad), 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "bad planes rejected");
    memcpy(bad, dib, sizeof(bad));
    bad[14] = 3u;
    check(hearth_dib_to_bmp(bad, sizeof(bad), 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "bad bit depth rejected");
    memcpy(bad, dib, sizeof(bad));
    bad[16] = 4u;
    check(hearth_dib_to_bmp(bad, sizeof(bad), 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "bad compression rejected");
    memcpy(bad, dib, sizeof(bad));
    bad[14] = 24u;
    check(hearth_dib_to_bmp(bad, sizeof(bad), 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "bitfields need 16 or 32 bits");
    memcpy(bad, dib, sizeof(bad));
    bad[14] = 8u;
    bad[16] = 0u;
    bad[32] = 4u; bad[33] = 0u; bad[34] = 0u; bad[35] = 0u;
    check(hearth_dib_to_bmp(bad, 128u, 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "palette past end rejected");
    memcpy(bad, dib, sizeof(bad));
    bad[14] = 1u;
    bad[16] = 0u;
    bad[32] = 3u;
    check(hearth_dib_to_bmp(bad, 128u, 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "palette over maximum rejected");
    memcpy(bad, dib, sizeof(bad));
    bad[8] = 0xffu; bad[9] = 0xffu; bad[10] = 0xffu; bad[11] = 0xffu;
    bad[16] = 1u;
    check(hearth_dib_to_bmp(bad, 128u, 4096u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_BAD, "top-down RLE rejected");
    check(hearth_dib_to_bmp(dib, sizeof(dib), 100u, &out, &out_len) == HEARTH_CLIPBOARD_DIB_TOO_LARGE, "output bound enforced");

    uint8_t png_header[12] = { 0x89u, 'P', 'N', 'G', 0x0du, 0x0au, 0x1au, 0x0au, 0u, 0u, 0u, 13u };
    check(hearth_png_length(png_header, sizeof(png_header)) == 0u, "short PNG rejected");
    uint8_t png[8 + 25 + 12];
    memset(png, 0, sizeof(png));
    memcpy(png, png_header, 8u);
    png[8] = 0u; png[9] = 0u; png[10] = 0u; png[11] = 13u;
    memcpy(png + 12, "IHDR", 4u);
    png[33] = 0u; png[34] = 0u; png[35] = 0u; png[36] = 0u;
    memcpy(png + 37, "IEND", 4u);
    check(hearth_png_length(png, sizeof(png)) == sizeof(png), "complete PNG accepted");
    check(hearth_png_length(png, sizeof(png) - 1u) == 0u, "truncated PNG rejected");
    uint8_t padded[sizeof(png) + 11u];
    memset(padded, 0, sizeof(padded));
    memcpy(padded, png, sizeof(png));
    check(hearth_png_length(padded, sizeof(padded)) == sizeof(png), "allocation padding after a PNG is left out");
}

static int test_x11_small(void) {
    uint8_t payload[100];
    for (size_t i = 0u; i < sizeof(payload); i++) payload[i] = (uint8_t)(i * 7u + 3u);
    owner_mode = OWNER_SMALL;
    owner_len = sizeof(payload);
    owner_bytes = payload;
    int ready = -1;
    pid_t pid = start_owner(&ready);
    check(pid > 0, "small owner starts");
    uint64_t token = 0u;
    uint64_t len = 0u;
    int32_t status = hearth_clipboard_image_read(&token, &len);
    check(status == 0 && token != 0u && len == sizeof(payload), "small read succeeds");
    uint8_t out[sizeof(payload)];
    check(hearth_clipboard_image_copy(token, out, sizeof(out) - 1u) == 0u, "short copy refused");
    check(hearth_clipboard_image_copy(token, out, sizeof(out)) == sizeof(out), "small copy length");
    check(memcmp(out, payload, sizeof(payload)) == 0, "small bytes match");
    hearth_clipboard_image_free(token);
    check(hearth_clipboard_image_copy(token, out, sizeof(out)) == 0u, "freed token refused");
    stop_owner(pid);
    return 0;
}

static int test_x11_incr(OwnerMode mode) {
    size_t len = 150000u;
    uint8_t *payload = malloc(len);
    check(payload != NULL, "payload allocation");
    for (size_t i = 0u; i < len; i++) payload[i] = (uint8_t)(i % 251u);
    owner_mode = mode;
    owner_len = len;
    owner_bytes = payload;
    int ready = -1;
    pid_t pid = start_owner(&ready);
    check(pid > 0, "INCR owner starts");
    uint64_t token = 0u;
    uint64_t got_len = 0u;
    int32_t status = hearth_clipboard_image_read(&token, &got_len);
    check(status == 0 && token != 0u && got_len == len, "INCR read succeeds");
    uint8_t *out = malloc(len);
    check(out != NULL, "output allocation");
    check(hearth_clipboard_image_copy(token, out, len) == len, "INCR copy length");
    check(memcmp(out, payload, len) == 0, "INCR bytes match");
    hearth_clipboard_image_free(token);
    free(out);
    stop_owner(pid);
    free(payload);
    return 0;
}

static int test_x11_text(void) {
    uint8_t payload[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    owner_mode = OWNER_TEXT;
    owner_len = sizeof(payload);
    owner_bytes = payload;
    int ready = -1;
    pid_t pid = start_owner(&ready);
    check(pid > 0, "text owner starts");
    uint64_t token = 99u;
    uint64_t len = 99u;
    int32_t status = hearth_clipboard_image_read(&token, &len);
    check(status == 0 && token == 0u && len == 0u, "text-only clipboard has no image");
    stop_owner(pid);
    return 0;
}

static int test_x11_silent(void) {
    uint8_t payload[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    owner_mode = OWNER_SILENT;
    owner_len = sizeof(payload);
    owner_bytes = payload;
    int ready = -1;
    pid_t pid = start_owner(&ready);
    check(pid > 0, "silent owner starts");
    uint64_t token = 0u;
    uint64_t len = 0u;
    uint64_t start = mono_ns();
    int32_t status = hearth_clipboard_image_read(&token, &len);
    uint64_t elapsed = mono_ns() - start;
    check(status == 0 && token == 0u && len == 0u, "silent owner returns none");
    check(elapsed < 3000000000u, "silent owner deadline bounded");
    stop_owner(pid);
    return 0;
}

static int test_x11_too_large(void) {
    uint8_t byte = 1u;
    owner_mode = OWNER_TOO_LARGE;
    owner_len = 64u * 1024u * 1024u + 1u;
    owner_bytes = &byte;
    int ready = -1;
    pid_t pid = start_owner(&ready);
    check(pid > 0, "large owner starts");
    uint64_t token = 0u;
    uint64_t len = 0u;
    int32_t status = hearth_clipboard_image_read(&token, &len);
    check(status == 2 && token == 0u && len == 0u, "oversized clipboard image reports too large");
    stop_owner(pid);
    return 0;
}

static int test_no_display(void) {
    pid_t pid = fork();
    if (pid == 0) {
        unsetenv("DISPLAY");
        uint64_t token = 1u;
        uint64_t len = 1u;
        int32_t status = hearth_clipboard_image_read(&token, &len);
        _exit(status == 0 && token == 0u && len == 0u ? 0 : 1);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    check(WIFEXITED(status) && WEXITSTATUS(status) == 0, "missing DISPLAY returns none");
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "bmp") == 0) {
        test_bmp_conversion();
        printf("clipboard bmp tests passed\n");
        return 0;
    }
    test_bmp_conversion();
    test_no_display();
    test_x11_small();
    test_x11_incr(OWNER_INCR);
    test_x11_incr(OWNER_SLOW);
    test_x11_text();
    test_x11_silent();
    test_x11_too_large();
    printf("clipboard linux tests passed\n");
    return 0;
}
