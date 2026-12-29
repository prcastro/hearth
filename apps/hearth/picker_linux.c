#define _POSIX_C_SOURCE 200809L

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xcb/xcb.h>

#define PICKER_MAX_PATH 131072u
#define PICKER_MAX_TITLE 512u
#define PICKER_MAX_JOBS 64u
#define PICKER_MAX_RESULTS 64u
#define PICKER_MAX_CANCELS 64u
#define PICKER_HANDLE_MAX 512u
#define PICKER_OWNER_MAX 128u
#define PICKER_TOKEN_LIMIT (1ULL << 61)
#define PICKER_TOKEN_MASK (PICKER_TOKEN_LIMIT - 1ULL)
#define PICKER_STATUS_PICKED 0u
#define PICKER_STATUS_CANCELLED 1u
#define PICKER_STATUS_UNAVAILABLE 2u
#define PICKER_STATUS_FAILED 3u
#define PICKER_SERVICE "org.freedesktop.portal.Desktop"
#define PICKER_PATH "/org/freedesktop/portal/desktop"
#define PICKER_IFACE "org.freedesktop.portal.FileChooser"
#define PICKER_REQUEST_IFACE "org.freedesktop.portal.Request"

typedef struct {
    const char *name;
    const char *message;
    unsigned int flags;
    void *padding;
} HNotifError;

typedef struct {
    void *d1;
    void *d2;
    uint32_t d3;
    int d4;
    int d5;
    int d6;
    int d7;
    int d8;
    int d9;
    int d10;
    int d11;
    int pad1;
    void *pad2;
    void *pad3;
} HNotifIter;

typedef uint32_t (*FnThreadsInit)(void);
typedef void (*FnError)(HNotifError *);
typedef void (*FnErrorFree)(HNotifError *);
typedef uint32_t (*FnErrorIsSet)(const HNotifError *);
typedef uint32_t (*FnErrorHasName)(const HNotifError *, const char *);
typedef void *(*FnBusGet)(int, HNotifError *);
typedef const char *(*FnBusUniqueName)(void *);
typedef void (*FnExitOnDisc)(void *, uint32_t);
typedef uint32_t (*FnAddMatch)(void *, const char *, HNotifError *);
typedef void (*FnFlush)(void *);
typedef uint32_t (*FnGetFd)(void *, int *);
typedef uint32_t (*FnReadWrite)(void *, int);
typedef void *(*FnPopMessage)(void *);
typedef uint32_t (*FnSend)(void *, void *, uint32_t *);
typedef void (*FnClose)(void *);
typedef void (*FnUnref)(void *);
typedef uint32_t (*FnIsConnected)(void *);
typedef void *(*FnNewCall)(const char *, const char *, const char *, const char *);
typedef void (*FnInitAppend)(void *, HNotifIter *);
typedef uint32_t (*FnIterInit)(void *, HNotifIter *);
typedef void (*FnIterRecurse)(HNotifIter *, HNotifIter *);
typedef uint32_t (*FnOpenContainer)(HNotifIter *, int, const char *, HNotifIter *);
typedef uint32_t (*FnAppendBasic)(HNotifIter *, int, const void *);
typedef uint32_t (*FnCloseContainer)(HNotifIter *, HNotifIter *);
typedef void *(*FnSendBlock)(void *, void *, int, HNotifError *);
typedef int (*FnMessageType)(void *);
typedef const char *(*FnMessageField)(void *);
typedef int (*FnIterArgType)(HNotifIter *);
typedef void (*FnIterGetBasic)(HNotifIter *, void *);
typedef uint32_t (*FnIterNext)(HNotifIter *);

typedef struct {
    void *lib;
    FnThreadsInit threads_init;
    FnError error_init;
    FnErrorFree error_free;
    FnErrorIsSet error_is_set;
    FnErrorHasName error_has_name;
    FnBusGet bus_get_private;
    FnBusUniqueName bus_get_unique_name;
    FnExitOnDisc exit_on_disconnect;
    FnAddMatch add_match;
    FnFlush flush;
    FnGetFd get_unix_fd;
    FnReadWrite read_write;
    FnPopMessage pop_message;
    FnSend send;
    FnClose connection_close;
    FnUnref connection_unref;
    FnIsConnected is_connected;
    FnNewCall new_method_call;
    FnInitAppend iter_init_append;
    FnOpenContainer iter_open_container;
    FnAppendBasic iter_append_basic;
    FnCloseContainer iter_close_container;
    FnSendBlock send_with_reply_and_block;
    FnUnref message_unref;
    FnMessageType message_get_type;
    FnMessageField message_get_interface;
    FnMessageField message_get_member;
    FnMessageField message_get_path;
    FnMessageField message_get_sender;
    FnIterInit iter_init;
    FnIterRecurse iter_recurse;
    FnIterArgType iter_get_arg_type;
    FnIterGetBasic iter_get_basic;
    FnIterNext iter_next;
} PickerApi;

typedef struct PickerJob {
    uint64_t token;
    char *title;
    struct PickerJob *next;
} PickerJob;

typedef struct PickerResult {
    uint64_t token;
    uint8_t *bytes;
    size_t len;
    struct PickerResult *next;
} PickerResult;

typedef struct {
    PickerJob *job;
    char handle[PICKER_HANDLE_MAX];
    bool answered;
    unsigned outcome;
    char *path;
    size_t path_len;
} PickerActive;

static pthread_mutex_t picker_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t picker_start_lock = PTHREAD_MUTEX_INITIALIZER;
static PickerJob *job_head = NULL;
static PickerJob *job_tail = NULL;
static unsigned int job_count = 0;
static uint64_t cancel_list[PICKER_MAX_CANCELS];
static unsigned int cancel_count = 0;
static PickerResult *result_head = NULL;
static unsigned int result_count = 0;
static int event_pipe[2] = { -1, -1 };
static int request_pipe[2] = { -1, -1 };
static bool started = false;
static pthread_t worker_thread;
static atomic_bool picker_stopping;
static PickerApi api;
static bool api_loaded = false;
static bool api_ready = false;

static bool load_symbol(void **out, void *lib, const char *name) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return false;
    }
    *out = sym;
    return true;
}

static bool picker_load_api(void) {
    if (api_loaded) {
        return api_ready;
    }
    api_loaded = true;
    void *lib = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        lib = dlopen("libdbus-1.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!lib) {
        return false;
    }
    api.lib = lib;
    bool ok = load_symbol((void **)&api.threads_init, lib, "dbus_threads_init_default")
        && load_symbol((void **)&api.error_init, lib, "dbus_error_init")
        && load_symbol((void **)&api.error_free, lib, "dbus_error_free")
        && load_symbol((void **)&api.error_is_set, lib, "dbus_error_is_set")
        && load_symbol((void **)&api.error_has_name, lib, "dbus_error_has_name")
        && load_symbol((void **)&api.bus_get_private, lib, "dbus_bus_get_private")
        && load_symbol((void **)&api.bus_get_unique_name, lib, "dbus_bus_get_unique_name")
        && load_symbol((void **)&api.exit_on_disconnect, lib, "dbus_connection_set_exit_on_disconnect")
        && load_symbol((void **)&api.add_match, lib, "dbus_bus_add_match")
        && load_symbol((void **)&api.flush, lib, "dbus_connection_flush")
        && load_symbol((void **)&api.get_unix_fd, lib, "dbus_connection_get_unix_fd")
        && load_symbol((void **)&api.read_write, lib, "dbus_connection_read_write")
        && load_symbol((void **)&api.pop_message, lib, "dbus_connection_pop_message")
        && load_symbol((void **)&api.send, lib, "dbus_connection_send")
        && load_symbol((void **)&api.connection_close, lib, "dbus_connection_close")
        && load_symbol((void **)&api.connection_unref, lib, "dbus_connection_unref")
        && load_symbol((void **)&api.is_connected, lib, "dbus_connection_get_is_connected")
        && load_symbol((void **)&api.new_method_call, lib, "dbus_message_new_method_call")
        && load_symbol((void **)&api.iter_init_append, lib, "dbus_message_iter_init_append")
        && load_symbol((void **)&api.iter_open_container, lib, "dbus_message_iter_open_container")
        && load_symbol((void **)&api.iter_append_basic, lib, "dbus_message_iter_append_basic")
        && load_symbol((void **)&api.iter_close_container, lib, "dbus_message_iter_close_container")
        && load_symbol((void **)&api.send_with_reply_and_block, lib, "dbus_connection_send_with_reply_and_block")
        && load_symbol((void **)&api.message_unref, lib, "dbus_message_unref")
        && load_symbol((void **)&api.message_get_type, lib, "dbus_message_get_type")
        && load_symbol((void **)&api.message_get_interface, lib, "dbus_message_get_interface")
        && load_symbol((void **)&api.message_get_member, lib, "dbus_message_get_member")
        && load_symbol((void **)&api.message_get_path, lib, "dbus_message_get_path")
        && load_symbol((void **)&api.message_get_sender, lib, "dbus_message_get_sender")
        && load_symbol((void **)&api.iter_init, lib, "dbus_message_iter_init")
        && load_symbol((void **)&api.iter_recurse, lib, "dbus_message_iter_recurse")
        && load_symbol((void **)&api.iter_get_arg_type, lib, "dbus_message_iter_get_arg_type")
        && load_symbol((void **)&api.iter_get_basic, lib, "dbus_message_iter_get_basic")
        && load_symbol((void **)&api.iter_next, lib, "dbus_message_iter_next");
    if (ok && api.threads_init() == 0) {
        ok = false;
    }
    api_ready = ok;
    return ok;
}

static void setup_error(HNotifError *err) {
    memset(err, 0, sizeof(*err));
    api.error_init(err);
}

static void clear_error(HNotifError *err) {
    if (api.error_is_set(err) != 0) {
        api.error_free(err);
    }
}

static bool error_is_unavailable(HNotifError *err) {
    if (api.error_is_set(err) == 0) {
        return false;
    }
    const char *names[] = {
        "org.freedesktop.DBus.Error.ServiceUnknown",
        "org.freedesktop.DBus.Error.NameHasNoOwner",
        "org.freedesktop.DBus.Error.UnknownMethod",
        "org.freedesktop.DBus.Error.UnknownInterface",
        "org.freedesktop.DBus.Error.UnknownObject",
        "org.freedesktop.DBus.Error.Spawn.ExecFailed",
        "org.freedesktop.DBus.Error.Spawn.ChildExited",
        "org.freedesktop.DBus.Error.Spawn.ConfigFileInvalid",
        "org.freedesktop.DBus.Error.Spawn.ServiceNotValid",
        "org.freedesktop.DBus.Error.Spawn.ServiceNotFound",
        "org.freedesktop.DBus.Error.Spawn.Failed"
    };
    for (unsigned int i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (api.error_has_name(err, names[i]) != 0) {
            return true;
        }
    }
    return false;
}

static void emit_event(uint64_t token, unsigned status) {
    if (event_pipe[1] < 0 || token == 0 || (token & ~PICKER_TOKEN_MASK) != 0) {
        return;
    }
    uint64_t value = (token & PICKER_TOKEN_MASK) | ((uint64_t)status << 61);
    for (;;) {
        ssize_t written = write(event_pipe[1], &value, sizeof(value));
        if (written == (ssize_t)sizeof(value)) {
            return;
        }
        if (written < 0 && errno == EINTR) {
            continue;
        }
        return;
    }
}

static bool wake_worker(void) {
    if (request_pipe[1] < 0) {
        return false;
    }
    uint8_t one = 1;
    for (;;) {
        ssize_t written = write(request_pipe[1], &one, 1);
        if (written == 1) {
            return true;
        }
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return true;
        }
        return false;
    }
}

static bool make_pipe(int fds[2]) {
    if (pipe(fds) != 0) {
        return false;
    }
    for (int i = 0; i < 2; i++) {
        int flags = fcntl(fds[i], F_GETFL);
        if (flags < 0 || fcntl(fds[i], F_SETFL, flags | O_NONBLOCK) < 0) {
            close(fds[0]);
            close(fds[1]);
            fds[0] = -1;
            fds[1] = -1;
            return false;
        }
        int fdflags = fcntl(fds[i], F_GETFD);
        if (fdflags < 0 || fcntl(fds[i], F_SETFD, fdflags | FD_CLOEXEC) < 0) {
            close(fds[0]);
            close(fds[1]);
            fds[0] = -1;
            fds[1] = -1;
            return false;
        }
    }
    return true;
}

static void close_pipe(int fds[2]) {
    if (fds[0] >= 0) {
        close(fds[0]);
    }
    if (fds[1] >= 0) {
        close(fds[1]);
    }
    fds[0] = -1;
    fds[1] = -1;
}

static char *copy_title(const uint8_t *bytes, size_t len) {
    if (!bytes || len == 0) {
        return strdup("");
    }
    size_t used = len < PICKER_MAX_TITLE ? len : PICKER_MAX_TITLE;
    if (used < len) {
        while (used > 0 && (bytes[used] & 0xC0u) == 0x80u) {
            used--;
        }
    }
    char *out = malloc(used + 1u);
    if (!out) {
        return NULL;
    }
    memcpy(out, bytes, used);
    out[used] = '\0';
    return out;
}

static void free_job(PickerJob *job) {
    if (!job) {
        return;
    }
    free(job->title);
    free(job);
}

static void free_result_list(PickerResult *head) {
    while (head) {
        PickerResult *next = head->next;
        free(head->bytes);
        free(head);
        head = next;
    }
}

static PickerJob *take_job(void) {
    pthread_mutex_lock(&picker_lock);
    PickerJob *job = job_head;
    if (job) {
        job_head = job->next;
        if (!job_head) {
            job_tail = NULL;
        }
        job->next = NULL;
        job_count--;
    }
    pthread_mutex_unlock(&picker_lock);
    return job;
}

static PickerJob *remove_job(uint64_t token) {
    pthread_mutex_lock(&picker_lock);
    PickerJob *prev = NULL;
    PickerJob *found = job_head;
    while (found && found->token != token) {
        prev = found;
        found = found->next;
    }
    if (found) {
        if (prev) {
            prev->next = found->next;
        } else {
            job_head = found->next;
        }
        if (job_tail == found) {
            job_tail = prev;
        }
        found->next = NULL;
        job_count--;
    }
    pthread_mutex_unlock(&picker_lock);
    return found;
}

static bool consume_cancel(uint64_t token) {
    pthread_mutex_lock(&picker_lock);
    bool found = false;
    for (unsigned int i = 0; i < cancel_count; i++) {
        if (cancel_list[i] == token) {
            cancel_list[i] = cancel_list[cancel_count - 1u];
            cancel_count--;
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&picker_lock);
    return found;
}

static size_t take_cancels(uint64_t *out, size_t cap) {
    pthread_mutex_lock(&picker_lock);
    size_t n = cancel_count < cap ? cancel_count : cap;
    for (size_t i = 0; i < n; i++) {
        out[i] = cancel_list[i];
    }
    if (n < cancel_count) {
        memmove(cancel_list, cancel_list + n, (cancel_count - n) * sizeof(cancel_list[0]));
    }
    cancel_count -= (unsigned int)n;
    pthread_mutex_unlock(&picker_lock);
    return n;
}

static bool store_result(uint64_t token, const char *path, size_t len) {
    if (!path || len == 0 || len > PICKER_MAX_PATH) {
        return false;
    }
    uint8_t *bytes = malloc(len);
    if (!bytes) {
        return false;
    }
    memcpy(bytes, path, len);
    PickerResult *entry = malloc(sizeof(*entry));
    if (!entry) {
        free(bytes);
        return false;
    }
    entry->token = token;
    entry->bytes = bytes;
    entry->len = len;
    entry->next = NULL;
    pthread_mutex_lock(&picker_lock);
    PickerResult *existing = result_head;
    PickerResult *existing_prev = NULL;
    while (existing && existing->token != token) {
        existing_prev = existing;
        existing = existing->next;
    }
    if (existing) {
        PickerResult *next = existing->next;
        if (existing_prev) {
            existing_prev->next = next;
        } else {
            result_head = next;
        }
        free(existing->bytes);
        free(existing);
        result_count--;
    }
    if (result_count >= PICKER_MAX_RESULTS && result_head) {
        PickerResult *prev = NULL;
        PickerResult *oldest = result_head;
        while (oldest->next) {
            prev = oldest;
            oldest = oldest->next;
        }
        if (prev) {
            prev->next = NULL;
        } else {
            result_head = NULL;
        }
        free(oldest->bytes);
        free(oldest);
        result_count--;
    }
    entry->next = result_head;
    result_head = entry;
    result_count++;
    pthread_mutex_unlock(&picker_lock);
    return true;
}

static bool append_string(HNotifIter *iter, const char *value) {
    const char *arg = value ? value : "";
    return api.iter_append_basic(iter, 's', &arg) != 0;
}

static bool append_bool(HNotifIter *iter, bool value) {
    uint32_t raw = value ? 1u : 0u;
    return api.iter_append_basic(iter, 'b', &raw) != 0;
}

static bool append_option_begin(HNotifIter *options, const char *key, const char *signature, HNotifIter *entry, HNotifIter *variant) {
    if (api.iter_open_container(options, 'e', NULL, entry) == 0) {
        return false;
    }
    if (!append_string(entry, key)) {
        return false;
    }
    return api.iter_open_container(entry, 'v', signature, variant) != 0;
}

static bool append_option_end(HNotifIter *options, HNotifIter *entry, HNotifIter *variant) {
    return api.iter_close_container(entry, variant) != 0
        && api.iter_close_container(options, entry) != 0;
}

static bool append_string_option(HNotifIter *options, const char *key, const char *value) {
    HNotifIter entry;
    HNotifIter variant;
    if (!append_option_begin(options, key, "s", &entry, &variant)) {
        return false;
    }
    return append_string(&variant, value) && append_option_end(options, &entry, &variant);
}

static bool append_bool_option(HNotifIter *options, const char *key, bool value) {
    HNotifIter entry;
    HNotifIter variant;
    if (!append_option_begin(options, key, "b", &entry, &variant)) {
        return false;
    }
    return append_bool(&variant, value) && append_option_end(options, &entry, &variant);
}

static bool append_filter(
    HNotifIter *filters,
    const char *name,
    const char *const *patterns,
    const uint32_t *types,
    size_t count
) {
    HNotifIter entry;
    if (api.iter_open_container(filters, 'r', NULL, &entry) == 0) {
        return false;
    }
    if (!append_string(&entry, name)) {
        return false;
    }
    HNotifIter list;
    if (api.iter_open_container(&entry, 'a', "(us)", &list) == 0) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        HNotifIter pair;
        if (api.iter_open_container(&list, 'r', NULL, &pair) == 0) {
            return false;
        }
        uint32_t kind = types[i];
        const char *pattern = patterns[i];
        if (api.iter_append_basic(&pair, 'u', &kind) == 0
            || api.iter_append_basic(&pair, 's', &pattern) == 0
            || api.iter_close_container(&list, &pair) == 0) {
            return false;
        }
    }
    if (api.iter_close_container(&entry, &list) == 0) {
        return false;
    }
    return api.iter_close_container(filters, &entry) != 0;
}

static bool append_filters_option(HNotifIter *options) {
    static const char *const all_patterns[] = {
        "*.[pP][nN][gG]",
        "*.[jJ][pP][gG]",
        "*.[jJ][pP][eE][gG]",
        "image/png",
        "image/jpeg"
    };
    static const uint32_t all_types[] = { 0, 0, 0, 1, 1 };
    static const char *const png_patterns[] = { "*.[pP][nN][gG]", "image/png" };
    static const uint32_t png_types[] = { 0, 1 };
    static const char *const jpeg_patterns[] = { "*.[jJ][pP][gG]", "*.[jJ][pP][eE][gG]", "image/jpeg" };
    static const uint32_t jpeg_types[] = { 0, 0, 1 };
    HNotifIter entry;
    HNotifIter variant;
    if (!append_option_begin(options, "filters", "a(sa(us))", &entry, &variant)) {
        return false;
    }
    HNotifIter filters;
    if (api.iter_open_container(&variant, 'a', "(sa(us))", &filters) == 0) {
        return false;
    }
    bool ok = append_filter(&filters, "Images", all_patterns, all_types, 5)
        && append_filter(&filters, "PNG images", png_patterns, png_types, 2)
        && append_filter(&filters, "JPEG images", jpeg_patterns, jpeg_types, 3)
        && api.iter_close_container(&variant, &filters) != 0;
    if (!ok) {
        return false;
    }
    return append_option_end(options, &entry, &variant);
}

static bool predicted_handle(void *conn, const char *token, char *out, size_t cap) {
    const char *unique = api.bus_get_unique_name(conn);
    if (!unique || unique[0] != ':') {
        return false;
    }
    char sender[128];
    size_t used = 0;
    for (const char *p = unique + 1; *p; p++) {
        char c = *p;
        if (c == '.') {
            c = '_';
        } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
        if (used + 1u >= sizeof(sender)) {
            return false;
        }
        sender[used++] = c;
    }
    sender[used] = '\0';
    int written = snprintf(out, cap, "/org/freedesktop/portal/desktop/request/%s/%s", sender, token);
    return written > 0 && (size_t)written < cap;
}

static xcb_atom_t picker_atom(xcb_connection_t *conn, const char *name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(conn, cookie, NULL);
    if (!reply) {
        return XCB_ATOM_NONE;
    }
    xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

static uint32_t picker_window_pid(xcb_connection_t *conn, xcb_window_t window, xcb_atom_t pid_atom) {
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, window, pid_atom, XCB_ATOM_CARDINAL, 0, 1);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(conn, cookie, NULL);
    if (!reply) {
        return 0;
    }
    uint32_t pid = 0;
    if (xcb_get_property_value_length(reply) >= 4) {
        memcpy(&pid, xcb_get_property_value(reply), 4);
    }
    free(reply);
    return pid;
}

static xcb_window_t picker_find_window(xcb_connection_t *conn, xcb_window_t parent, xcb_atom_t pid_atom, uint32_t pid, int depth) {
    if (depth <= 0) {
        return XCB_WINDOW_NONE;
    }
    xcb_query_tree_cookie_t cookie = xcb_query_tree(conn, parent);
    xcb_query_tree_reply_t *reply = xcb_query_tree_reply(conn, cookie, NULL);
    if (!reply) {
        return XCB_WINDOW_NONE;
    }
    xcb_window_t *children = xcb_query_tree_children(reply);
    int count = xcb_query_tree_children_length(reply);
    xcb_window_t found = XCB_WINDOW_NONE;
    for (int i = 0; i < count && found == XCB_WINDOW_NONE; i++) {
        xcb_window_t child = children[i];
        if (picker_window_pid(conn, child, pid_atom) == pid) {
            found = child;
            break;
        }
        found = picker_find_window(conn, child, pid_atom, pid, depth - 1);
    }
    free(reply);
    return found;
}

static xcb_window_t picker_pid_window(xcb_connection_t *conn, xcb_window_t root, xcb_atom_t client_list, xcb_atom_t pid_atom, uint32_t pid) {
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, root, client_list, XCB_ATOM_WINDOW, 0, 4096);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(conn, cookie, NULL);
    xcb_window_t found = XCB_WINDOW_NONE;
    if (reply) {
        if (xcb_get_property_value_length(reply) >= 4) {
            xcb_window_t *windows = (xcb_window_t *)xcb_get_property_value(reply);
            int count = xcb_get_property_value_length(reply) / 4;
            for (int i = 0; i < count; i++) {
                if (picker_window_pid(conn, windows[i], pid_atom) == pid) {
                    found = windows[i];
                    break;
                }
            }
        }
        free(reply);
    }
    if (found == XCB_WINDOW_NONE) {
        found = picker_find_window(conn, root, pid_atom, pid, 3);
    }
    return found;
}

static void picker_parent_window(char *out, size_t cap) {
    if (!out || cap == 0) {
        return;
    }
    out[0] = '\0';
    const char *wayland = getenv("WAYLAND_DISPLAY");
    if (wayland && wayland[0] != '\0') {
        return;
    }
    const char *display = getenv("DISPLAY");
    if (!display || display[0] == '\0') {
        return;
    }
    int screen_number = 0;
    xcb_connection_t *conn = xcb_connect(display, &screen_number);
    if (!conn || xcb_connection_has_error(conn)) {
        if (conn) {
            xcb_disconnect(conn);
        }
        return;
    }
    xcb_screen_iterator_t iterator = xcb_setup_roots_iterator(xcb_get_setup(conn));
    for (int i = 0; i < screen_number && iterator.rem > 0; i++) {
        xcb_screen_next(&iterator);
    }
    if (!iterator.data) {
        xcb_disconnect(conn);
        return;
    }
    xcb_window_t root = iterator.data->root;
    xcb_atom_t client_list = picker_atom(conn, "_NET_CLIENT_LIST");
    xcb_atom_t pid_atom = picker_atom(conn, "_NET_WM_PID");
    if (client_list != XCB_ATOM_NONE && pid_atom != XCB_ATOM_NONE) {
        xcb_window_t window = picker_pid_window(conn, root, client_list, pid_atom, (uint32_t)getpid());
        if (window != XCB_WINDOW_NONE) {
            snprintf(out, cap, "x11:%x", (unsigned int)window);
        }
    }
    xcb_disconnect(conn);
}

static bool valid_handle(const char *handle) {
    if (!handle || handle[0] != '/') {
        return false;
    }
    size_t len = strlen(handle);
    if (len < 2 || len >= PICKER_HANDLE_MAX) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = handle[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '/')) {
            return false;
        }
    }
    return true;
}

static int portal_owner(void *conn, char *out, size_t cap) {
    out[0] = '\0';
    void *message = api.new_method_call(
        "org.freedesktop.DBus",
        "/org/freedesktop/DBus",
        "org.freedesktop.DBus",
        "GetNameOwner"
    );
    if (!message) {
        return -1;
    }
    HNotifIter iter;
    api.iter_init_append(message, &iter);
    if (!append_string(&iter, PICKER_SERVICE)) {
        api.message_unref(message);
        return -1;
    }
    HNotifError err;
    setup_error(&err);
    void *reply = api.send_with_reply_and_block(conn, message, 300, &err);
    api.message_unref(message);
    int status = -1;
    if (api.error_is_set(&err) != 0) {
        status = error_is_unavailable(&err) ? 0 : -1;
    } else if (reply && api.message_get_type(reply) == 2) {
        HNotifIter reply_iter;
        if (api.iter_init(reply, &reply_iter) != 0 && api.iter_get_arg_type(&reply_iter) == 's') {
            const char *owner = NULL;
            api.iter_get_basic(&reply_iter, &owner);
            if (owner && owner[0] == ':') {
                size_t len = strlen(owner);
                if (len < cap) {
                    memcpy(out, owner, len + 1u);
                    status = 1;
                }
            }
        }
    }
    if (reply) {
        api.message_unref(reply);
    }
    clear_error(&err);
    return status;
}

static int picker_connect(void **conn_ptr, int *fd_ptr, char *owner, size_t owner_cap) {
    owner[0] = '\0';
    HNotifError err;
    setup_error(&err);
    void *conn = api.bus_get_private(0, &err);
    if (!conn || api.error_is_set(&err) != 0) {
        clear_error(&err);
        if (conn) {
            api.connection_close(conn);
            api.connection_unref(conn);
        }
        return 0;
    }
    api.exit_on_disconnect(conn, 0);
    const char *rules[2] = {
        "type='signal',interface='org.freedesktop.portal.Request',member='Response'",
        "type='signal',interface='org.freedesktop.DBus',member='NameOwnerChanged',path='/org/freedesktop/DBus',arg0='org.freedesktop.portal.Desktop'"
    };
    for (unsigned int i = 0; i < 2; i++) {
        setup_error(&err);
        api.add_match(conn, rules[i], &err);
        bool ok = api.error_is_set(&err) == 0;
        clear_error(&err);
        if (!ok) {
            api.connection_close(conn);
            api.connection_unref(conn);
            return -1;
        }
    }
    api.flush(conn);
    int owner_status = portal_owner(conn, owner, owner_cap);
    if (owner_status != 1) {
        api.connection_close(conn);
        api.connection_unref(conn);
        return owner_status == 0 ? 0 : -1;
    }
    int fd = -1;
    if (api.get_unix_fd(conn, &fd) == 0 || fd < 0) {
        api.connection_close(conn);
        api.connection_unref(conn);
        return -1;
    }
    *conn_ptr = conn;
    *fd_ptr = fd;
    return 1;
}

static void picker_disconnect(void **conn_ptr, int *fd_ptr, char *owner) {
    void *conn = *conn_ptr;
    if (conn) {
        api.connection_close(conn);
        api.connection_unref(conn);
    }
    *conn_ptr = NULL;
    if (fd_ptr) {
        *fd_ptr = -1;
    }
    if (owner) {
        owner[0] = '\0';
    }
}

static int open_result_status(void *conn, PickerJob *job, char *owner, size_t owner_cap, char *handle, size_t handle_cap) {
    const char *unique = api.bus_get_unique_name(conn);
    if (!unique || unique[0] != ':') {
        return PICKER_STATUS_FAILED;
    }
    char token[96];
    int token_len = snprintf(token, sizeof(token), "hearth_%llu_%llu",
        (unsigned long long)getpid(), (unsigned long long)job->token);
    if (token_len <= 0 || (size_t)token_len >= sizeof(token)) {
        return PICKER_STATUS_FAILED;
    }
    if (!predicted_handle(conn, token, handle, handle_cap)) {
        return PICKER_STATUS_FAILED;
    }
    void *message = api.new_method_call(PICKER_SERVICE, PICKER_PATH, PICKER_IFACE, "OpenFile");
    if (!message) {
        return PICKER_STATUS_FAILED;
    }
    char parent[64];
    picker_parent_window(parent, sizeof(parent));
    HNotifIter iter;
    api.iter_init_append(message, &iter);
    bool ok = append_string(&iter, parent)
        && append_string(&iter, job->title ? job->title : "");
    HNotifIter options;
    if (ok) {
        ok = api.iter_open_container(&iter, 'a', "{sv}", &options) != 0
            && append_string_option(&options, "handle_token", token)
            && append_bool_option(&options, "multiple", false)
            && append_bool_option(&options, "modal", true)
            && append_filters_option(&options)
            && api.iter_close_container(&iter, &options) != 0;
    }
    if (!ok) {
        api.message_unref(message);
        return PICKER_STATUS_FAILED;
    }
    HNotifError err;
    setup_error(&err);
    void *reply = api.send_with_reply_and_block(conn, message, 1000, &err);
    api.message_unref(message);
    int outcome = PICKER_STATUS_FAILED;
    if (api.error_is_set(&err) != 0) {
        outcome = error_is_unavailable(&err) ? PICKER_STATUS_UNAVAILABLE : PICKER_STATUS_FAILED;
    } else if (reply && api.message_get_type(reply) == 2) {
        const char *sender = api.message_get_sender(reply);
        if (sender && sender[0] == ':' && strlen(sender) < owner_cap) {
            memcpy(owner, sender, strlen(sender) + 1u);
        }
        HNotifIter reply_iter;
        if (api.iter_init(reply, &reply_iter) != 0) {
            int arg_type = api.iter_get_arg_type(&reply_iter);
            if (arg_type == 'o' || arg_type == 's') {
                const char *handle_value = NULL;
                api.iter_get_basic(&reply_iter, &handle_value);
                if (valid_handle(handle_value)) {
                    size_t len = strlen(handle_value);
                    if (len < handle_cap) {
                        memcpy(handle, handle_value, len + 1u);
                        outcome = 0;
                    }
                }
            }
        }
    }
    if (reply) {
        api.message_unref(reply);
    }
    clear_error(&err);
    return outcome;
}

static void send_close(void *conn, const char *handle) {
    if (!conn || !valid_handle(handle)) {
        return;
    }
    void *message = api.new_method_call(PICKER_SERVICE, handle, PICKER_REQUEST_IFACE, "Close");
    if (!message) {
        return;
    }
    uint32_t serial = 0;
    (void)api.send(conn, message, &serial);
    api.flush(conn);
    api.message_unref(message);
}

static bool read_three_strings(void *message, const char **first, const char **second, const char **third) {
    HNotifIter iter;
    if (api.iter_init(message, &iter) == 0) {
        return false;
    }
    if (api.iter_get_arg_type(&iter) != 's') {
        return false;
    }
    api.iter_get_basic(&iter, first);
    if (api.iter_next(&iter) == 0 || api.iter_get_arg_type(&iter) != 's') {
        return false;
    }
    api.iter_get_basic(&iter, second);
    if (api.iter_next(&iter) == 0 || api.iter_get_arg_type(&iter) != 's') {
        return false;
    }
    api.iter_get_basic(&iter, third);
    return true;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool ascii_ieq_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

static bool decode_file_uri(const char *uri, char **out, size_t *out_len) {
    if (!uri) {
        return false;
    }
    size_t uri_len = strlen(uri);
    if (uri_len < 8 || uri_len > (size_t)PICKER_MAX_PATH * 4u + 512u) {
        return false;
    }
    if (!ascii_ieq_n(uri, "file://", 7)) {
        return false;
    }
    const char *rest = uri + 7;
    const char *slash = strchr(rest, '/');
    if (!slash) {
        return false;
    }
    size_t authority_len = (size_t)(slash - rest);
    if (memchr(rest, '@', authority_len)) {
        return false;
    }
    if (authority_len > 0 && !(authority_len == 9 && ascii_ieq_n(rest, "localhost", 9))) {
        return false;
    }
    const char *path = slash;
    size_t path_len = strlen(path);
    if (path_len <= 1 || path[path_len - 1] == '/') {
        return false;
    }
    if (path_len > (size_t)PICKER_MAX_PATH * 3u + 1u) {
        return false;
    }
    char *decoded = malloc(path_len + 1u);
    if (!decoded) {
        return false;
    }
    size_t used = 0;
    for (size_t i = 0; i < path_len; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c == '%') {
            if (i + 2 >= path_len) {
                free(decoded);
                return false;
            }
            int hi = hex_digit(path[i + 1]);
            int lo = hex_digit(path[i + 2]);
            if (hi < 0 || lo < 0) {
                free(decoded);
                return false;
            }
            c = (unsigned char)((hi << 4) | lo);
            if (c == 0) {
                free(decoded);
                return false;
            }
            i += 2;
        }
        if (used >= PICKER_MAX_PATH) {
            free(decoded);
            return false;
        }
        decoded[used++] = (char)c;
    }
    if (used == 0 || decoded[0] != '/') {
        free(decoded);
        return false;
    }
    decoded[used] = '\0';
    struct stat st;
    if (stat(decoded, &st) == 0 && S_ISDIR(st.st_mode)) {
        free(decoded);
        return false;
    }
    *out = decoded;
    *out_len = used;
    return true;
}

static void parse_response(void *message, PickerActive *active) {
    active->answered = true;
    active->outcome = PICKER_STATUS_FAILED;
    HNotifIter iter;
    if (api.iter_init(message, &iter) == 0) {
        return;
    }
    if (api.iter_get_arg_type(&iter) != 'u') {
        return;
    }
    uint32_t response = 0;
    api.iter_get_basic(&iter, &response);
    if (response == 1u || response == 2u) {
        active->outcome = PICKER_STATUS_CANCELLED;
        return;
    }
    if (response != 0u) {
        return;
    }
    if (api.iter_next(&iter) == 0 || api.iter_get_arg_type(&iter) != 'a') {
        return;
    }
    HNotifIter results;
    api.iter_recurse(&iter, &results);
    char *first_uri = NULL;
    while (api.iter_get_arg_type(&results) == 'e') {
        HNotifIter entry;
        api.iter_recurse(&results, &entry);
        if (api.iter_get_arg_type(&entry) != 's') {
            free(first_uri);
            return;
        }
        const char *key = NULL;
        api.iter_get_basic(&entry, &key);
        if (!key || api.iter_next(&entry) == 0 || api.iter_get_arg_type(&entry) != 'v') {
            free(first_uri);
            return;
        }
        HNotifIter variant;
        api.iter_recurse(&entry, &variant);
        if (strcmp(key, "uris") == 0) {
            if (api.iter_get_arg_type(&variant) != 'a') {
                free(first_uri);
                return;
            }
            HNotifIter uris;
            api.iter_recurse(&variant, &uris);
            if (api.iter_get_arg_type(&uris) == 's') {
                const char *uri = NULL;
                api.iter_get_basic(&uris, &uri);
                if (uri && uri[0] != '\0' && !first_uri) {
                    first_uri = strdup(uri);
                    if (!first_uri) {
                        return;
                    }
                }
            }
        }
        if (api.iter_next(&results) == 0) {
            break;
        }
    }
    if (!first_uri) {
        return;
    }
    char *path = NULL;
    size_t path_len = 0;
    if (decode_file_uri(first_uri, &path, &path_len)) {
        active->outcome = PICKER_STATUS_PICKED;
        active->path = path;
        active->path_len = path_len;
    }
    free(first_uri);
}

static void drain_messages(void *conn, PickerActive *active, char *owner, size_t owner_cap) {
    for (;;) {
        void *message = api.pop_message(conn);
        if (!message) {
            break;
        }
        if (api.message_get_type(message) == 4) {
            const char *iface = api.message_get_interface(message);
            const char *member = api.message_get_member(message);
            const char *sender = api.message_get_sender(message);
            const char *path = api.message_get_path(message);
            if (iface && member && sender && path) {
                if (strcmp(iface, PICKER_REQUEST_IFACE) == 0 && strcmp(member, "Response") == 0) {
                    if (active && active->job && !active->answered && owner[0] != '\0'
                        && strcmp(sender, owner) == 0 && strcmp(path, active->handle) == 0) {
                        parse_response(message, active);
                    }
                } else if (strcmp(iface, "org.freedesktop.DBus") == 0
                    && strcmp(member, "NameOwnerChanged") == 0
                    && strcmp(sender, "org.freedesktop.DBus") == 0
                    && strcmp(path, "/org/freedesktop/DBus") == 0) {
                    const char *name = NULL;
                    const char *old_owner = NULL;
                    const char *new_owner = NULL;
                    if (read_three_strings(message, &name, &old_owner, &new_owner)
                        && name && strcmp(name, PICKER_SERVICE) == 0 && new_owner) {
                        bool same = owner[0] != '\0' && strcmp(owner, new_owner) == 0;
                        if (!same) {
                            if (active && active->job && !active->answered) {
                                active->answered = true;
                                active->outcome = PICKER_STATUS_FAILED;
                            }
                            if (new_owner[0] == ':' && strlen(new_owner) < owner_cap) {
                                memcpy(owner, new_owner, strlen(new_owner) + 1u);
                            } else {
                                owner[0] = '\0';
                            }
                        }
                    }
                }
            }
        }
        api.message_unref(message);
    }
}

static void finish_active(PickerActive *active, bool override_status, unsigned status) {
    if (!active->job) {
        return;
    }
    PickerJob *job = active->job;
    unsigned result = override_status ? status : active->outcome;
    if (result == PICKER_STATUS_PICKED) {
        if (!active->path || active->path_len == 0
            || !store_result(job->token, active->path, active->path_len)) {
            result = PICKER_STATUS_FAILED;
        }
    }
    emit_event(job->token, result);
    free(active->path);
    active->path = NULL;
    active->path_len = 0;
    free_job(job);
    active->job = NULL;
    active->answered = false;
}

static void drain_requests(void) {
    uint8_t drain[64];
    for (;;) {
        ssize_t got = read(request_pipe[0], drain, sizeof(drain));
        if (got <= 0) {
            break;
        }
    }
}

static void *picker_worker(void *unused) {
    (void)unused;
    void *conn = NULL;
    int conn_fd = -1;
    char owner[PICKER_OWNER_MAX];
    owner[0] = '\0';
    PickerActive active;
    memset(&active, 0, sizeof(active));
    while (!atomic_load(&picker_stopping)) {
        uint64_t cancels_batch[PICKER_MAX_CANCELS];
        size_t cancel_n = take_cancels(cancels_batch, PICKER_MAX_CANCELS);
        for (size_t i = 0; i < cancel_n; i++) {
            uint64_t token = cancels_batch[i];
            if (active.job && active.job->token == token) {
                send_close(conn, active.handle);
                finish_active(&active, true, PICKER_STATUS_CANCELLED);
            } else {
                PickerJob *removed = remove_job(token);
                if (removed) {
                    emit_event(removed->token, PICKER_STATUS_CANCELLED);
                    free_job(removed);
                }
            }
        }
        if (atomic_load(&picker_stopping)) {
            break;
        }
        if (!active.job) {
            PickerJob *job = take_job();
            if (job) {
                if (consume_cancel(job->token)) {
                    emit_event(job->token, PICKER_STATUS_CANCELLED);
                    free_job(job);
                } else {
                    if (!conn) {
                        int connected = picker_connect(&conn, &conn_fd, owner, sizeof(owner));
                        if (connected != 1) {
                            emit_event(job->token, connected == 0 ? PICKER_STATUS_UNAVAILABLE : PICKER_STATUS_FAILED);
                            free_job(job);
                            job = NULL;
                        }
                    }
                    if (job) {
                        int status = open_result_status(conn, job, owner, sizeof(owner), active.handle, sizeof(active.handle));
                        if (status == 0) {
                            active.job = job;
                            active.answered = false;
                            active.outcome = PICKER_STATUS_FAILED;
                            active.path = NULL;
                            active.path_len = 0;
                        } else {
                            emit_event(job->token, (unsigned)status);
                            free_job(job);
                            job = NULL;
                            if (owner[0] == '\0') {
                                picker_disconnect(&conn, &conn_fd, owner);
                            }
                        }
                    }
                }
            }
        }
        if (conn && conn_fd >= 0) {
            if (api.read_write(conn, 0) == 0 || api.is_connected(conn) == 0) {
                if (active.job) {
                    finish_active(&active, true, PICKER_STATUS_FAILED);
                }
                picker_disconnect(&conn, &conn_fd, owner);
            } else {
                drain_messages(conn, &active, owner, sizeof(owner));
                if (active.job && active.answered) {
                    finish_active(&active, false, 0);
                }
                if (owner[0] == '\0') {
                    if (active.job) {
                        finish_active(&active, true, PICKER_STATUS_FAILED);
                    }
                    picker_disconnect(&conn, &conn_fd, owner);
                }
            }
        }
        if (atomic_load(&picker_stopping)) {
            break;
        }
        struct pollfd fds[2];
        int count = 0;
        if (conn && conn_fd >= 0) {
            fds[count].fd = conn_fd;
            fds[count].events = POLLIN;
            fds[count].revents = 0;
            count++;
        }
        fds[count].fd = request_pipe[0];
        fds[count].events = POLLIN;
        fds[count].revents = 0;
        count++;
        int timeout = conn && conn_fd >= 0 ? 1000 : -1;
        int ready = poll(fds, (nfds_t)count, timeout);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            continue;
        }
        if (conn && conn_fd >= 0 && (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            if (api.read_write(conn, 0) == 0 || api.is_connected(conn) == 0) {
                if (active.job) {
                    finish_active(&active, true, PICKER_STATUS_FAILED);
                }
                picker_disconnect(&conn, &conn_fd, owner);
                continue;
            }
            drain_messages(conn, &active, owner, sizeof(owner));
            if (active.job && active.answered) {
                finish_active(&active, false, 0);
            }
            if (owner[0] == '\0') {
                if (active.job) {
                    finish_active(&active, true, PICKER_STATUS_FAILED);
                }
                picker_disconnect(&conn, &conn_fd, owner);
            }
        }
        int request_index = count - 1;
        if ((fds[request_index].revents & POLLIN) != 0) {
            drain_requests();
        }
        if (conn && api.is_connected(conn) == 0) {
            if (active.job) {
                finish_active(&active, true, PICKER_STATUS_FAILED);
            }
            picker_disconnect(&conn, &conn_fd, owner);
        }
    }
    if (active.job) {
        send_close(conn, active.handle);
        finish_active(&active, true, PICKER_STATUS_CANCELLED);
    }
    PickerJob *leftover = take_job();
    while (leftover) {
        PickerJob *next = leftover->next;
        emit_event(leftover->token, PICKER_STATUS_CANCELLED);
        free_job(leftover);
        leftover = next;
    }
    if (conn) {
        picker_disconnect(&conn, &conn_fd, owner);
    }
    return NULL;
}

int32_t hearth_picker_start(void) {
    pthread_mutex_lock(&picker_start_lock);
    if (started) {
        int32_t fd = event_pipe[0];
        pthread_mutex_unlock(&picker_start_lock);
        return fd;
    }
    if (!picker_load_api()) {
        pthread_mutex_unlock(&picker_start_lock);
        return -1;
    }
    if (!make_pipe(event_pipe) || !make_pipe(request_pipe)) {
        close_pipe(event_pipe);
        close_pipe(request_pipe);
        pthread_mutex_unlock(&picker_start_lock);
        return -1;
    }
    pthread_mutex_lock(&picker_lock);
    job_head = NULL;
    job_tail = NULL;
    job_count = 0;
    cancel_count = 0;
    free_result_list(result_head);
    result_head = NULL;
    result_count = 0;
    pthread_mutex_unlock(&picker_lock);
    atomic_store(&picker_stopping, false);
    if (pthread_create(&worker_thread, NULL, picker_worker, NULL) != 0) {
        close_pipe(event_pipe);
        close_pipe(request_pipe);
        pthread_mutex_unlock(&picker_start_lock);
        return -1;
    }
    started = true;
    int32_t fd = event_pipe[0];
    pthread_mutex_unlock(&picker_start_lock);
    return fd;
}

void hearth_picker_stop(void) {
    pthread_mutex_lock(&picker_start_lock);
    if (!started) {
        pthread_mutex_unlock(&picker_start_lock);
        return;
    }
    atomic_store(&picker_stopping, true);
    wake_worker();
    pthread_t thread = worker_thread;
    pthread_mutex_unlock(&picker_start_lock);
    pthread_join(thread, NULL);
    pthread_mutex_lock(&picker_start_lock);
    close_pipe(event_pipe);
    close_pipe(request_pipe);
    pthread_mutex_lock(&picker_lock);
    PickerJob *job = job_head;
    job_head = NULL;
    job_tail = NULL;
    job_count = 0;
    cancel_count = 0;
    free_result_list(result_head);
    result_head = NULL;
    result_count = 0;
    pthread_mutex_unlock(&picker_lock);
    while (job) {
        PickerJob *next = job->next;
        free_job(job);
        job = next;
    }
    started = false;
    pthread_mutex_unlock(&picker_start_lock);
}

uint64_t hearth_picker_open(uint64_t token, uint64_t host, const uint8_t *title, size_t title_len) {
    (void)host;
    if (token == 0 || token > PICKER_TOKEN_MASK) {
        return 0;
    }
    if (title_len > 0 && !title) {
        return 0;
    }
    pthread_mutex_lock(&picker_start_lock);
    bool live = started && request_pipe[1] >= 0;
    pthread_mutex_unlock(&picker_start_lock);
    if (!live) {
        return 0;
    }
    PickerJob *job = malloc(sizeof(*job));
    if (!job) {
        return 0;
    }
    job->token = token;
    job->title = copy_title(title, title_len);
    job->next = NULL;
    if (!job->title) {
        free(job);
        return 0;
    }
    pthread_mutex_lock(&picker_lock);
    if (job_count >= PICKER_MAX_JOBS) {
        pthread_mutex_unlock(&picker_lock);
        free_job(job);
        return 0;
    }
    if (job_tail) {
        job_tail->next = job;
        job_tail = job;
    } else {
        job_head = job;
        job_tail = job;
    }
    job_count++;
    pthread_mutex_unlock(&picker_lock);
    if (!wake_worker()) {
        PickerJob *removed = remove_job(token);
        if (removed) {
            free_job(removed);
        }
        return 0;
    }
    return 1;
}

void hearth_picker_cancel(uint64_t token) {
    if (token == 0 || token > PICKER_TOKEN_MASK) {
        return;
    }
    pthread_mutex_lock(&picker_start_lock);
    bool live = started;
    pthread_mutex_unlock(&picker_start_lock);
    if (!live) {
        return;
    }
    pthread_mutex_lock(&picker_lock);
    if (cancel_count < PICKER_MAX_CANCELS) {
        cancel_list[cancel_count++] = token;
    } else {
        memmove(cancel_list, cancel_list + 1, (PICKER_MAX_CANCELS - 1u) * sizeof(cancel_list[0]));
        cancel_list[PICKER_MAX_CANCELS - 1u] = token;
    }
    pthread_mutex_unlock(&picker_lock);
    wake_worker();
}

uint64_t hearth_picker_take(uint64_t *out, size_t cap) {
    if (!out || cap == 0 || event_pipe[0] < 0) {
        return 0;
    }
    uint64_t count = 0;
    while (count < cap) {
        uint64_t value = 0;
        ssize_t got = read(event_pipe[0], &value, sizeof(value));
        if (got != (ssize_t)sizeof(value)) {
            break;
        }
        out[count] = value;
        count++;
    }
    return count;
}

uint64_t hearth_picker_result_len(uint64_t token) {
    uint64_t len = 0;
    pthread_mutex_lock(&picker_lock);
    for (PickerResult *entry = result_head; entry; entry = entry->next) {
        if (entry->token == token) {
            len = entry->len;
            break;
        }
    }
    pthread_mutex_unlock(&picker_lock);
    return len;
}

uint64_t hearth_picker_result_copy(uint64_t token, uint8_t *out, size_t cap) {
    if (!out || cap == 0) {
        return 0;
    }
    uint64_t copied = 0;
    pthread_mutex_lock(&picker_lock);
    for (PickerResult *entry = result_head; entry; entry = entry->next) {
        if (entry->token == token) {
            size_t n = entry->len < cap ? entry->len : cap;
            memcpy(out, entry->bytes, n);
            copied = (uint64_t)n;
            break;
        }
    }
    pthread_mutex_unlock(&picker_lock);
    return copied;
}

void hearth_picker_result_free(uint64_t token) {
    pthread_mutex_lock(&picker_lock);
    PickerResult *prev = NULL;
    PickerResult *entry = result_head;
    while (entry && entry->token != token) {
        prev = entry;
        entry = entry->next;
    }
    if (entry) {
        if (prev) {
            prev->next = entry->next;
        } else {
            result_head = entry->next;
        }
        free(entry->bytes);
        free(entry);
        result_count--;
    }
    pthread_mutex_unlock(&picker_lock);
}
