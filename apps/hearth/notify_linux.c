#define _POSIX_C_SOURCE 200809L

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xcb/xcb.h>

#define NOTIFY_MAX_JOBS 64
#define NOTIFY_MAX_BINDS 128
#define NOTIFY_MAX_TEXT 1024
#define NOTIFY_OWNER_MAX 128
#define NOTIFY_DROPPED_BIT (1ULL << 63)
#define NOTIFY_SERVICE "org.freedesktop.Notifications"
#define NOTIFY_PATH "/org/freedesktop/Notifications"
#define NOTIFY_IFACE "org.freedesktop.Notifications"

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
typedef uint32_t (*FnErrorSet)(const HNotifError *);
typedef void *(*FnBusGet)(int, HNotifError *);
typedef void (*FnExitOnDisc)(void *, uint32_t);
typedef void (*FnAddMatch)(void *, const char *, HNotifError *);
typedef void (*FnFlush)(void *);
typedef uint32_t (*FnGetFd)(void *, int *);
typedef uint32_t (*FnReadWrite)(void *, int);
typedef void *(*FnPopMessage)(void *);
typedef void (*FnClose)(void *);
typedef void (*FnUnref)(void *);
typedef uint32_t (*FnIsConnected)(void *);
typedef void *(*FnNewCall)(const char *, const char *, const char *, const char *);
typedef void (*FnInitAppend)(void *, HNotifIter *);
typedef uint32_t (*FnOpenContainer)(HNotifIter *, int, const char *, HNotifIter *);
typedef uint32_t (*FnAppendBasic)(HNotifIter *, int, const void *);
typedef uint32_t (*FnCloseContainer)(HNotifIter *, HNotifIter *);
typedef void *(*FnSendBlock)(void *, void *, int, HNotifError *);
typedef int (*FnMessageType)(void *);
typedef const char *(*FnMessageField)(void *);
typedef uint32_t (*FnIterInit)(void *, HNotifIter *);
typedef int (*FnIterArgType)(HNotifIter *);
typedef void (*FnIterGetBasic)(HNotifIter *, void *);
typedef uint32_t (*FnIterNext)(HNotifIter *);

typedef struct {
    void *lib;
    FnThreadsInit threads_init;
    FnError error_init;
    FnError error_free;
    FnErrorSet error_is_set;
    FnBusGet bus_get_private;
    FnExitOnDisc exit_on_disconnect;
    FnAddMatch add_match;
    FnFlush flush;
    FnGetFd get_unix_fd;
    FnReadWrite read_write;
    FnPopMessage pop_message;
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
    FnIterArgType iter_get_arg_type;
    FnIterGetBasic iter_get_basic;
    FnIterNext iter_next;
} NotifyApi;

typedef struct NotifyJob {
    uint64_t token;
    char *summary;
    char *body;
    struct NotifyJob *next;
} NotifyJob;

typedef struct {
    uint32_t id;
    uint64_t token;
    int used;
} NotifyBind;

static pthread_mutex_t notify_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t notify_start_lock = PTHREAD_MUTEX_INITIALIZER;
static NotifyJob *job_head = NULL;
static NotifyJob *job_tail = NULL;
static unsigned int job_count = 0;
static int event_pipe[2] = { -1, -1 };
static int request_pipe[2] = { -1, -1 };
static bool started = false;
static pthread_t worker_thread;
static atomic_bool notify_stopping;
static NotifyApi api;
static bool api_loaded = false;
static bool api_ready = false;
static NotifyBind binds[NOTIFY_MAX_BINDS];
static unsigned int bind_next = 0;
static char service_owner[NOTIFY_OWNER_MAX];

static bool load_symbol(void **out, void *lib, const char *name) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return false;
    }
    *out = sym;
    return true;
}

static bool notify_load_api(void) {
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
        && load_symbol((void **)&api.bus_get_private, lib, "dbus_bus_get_private")
        && load_symbol((void **)&api.exit_on_disconnect, lib, "dbus_connection_set_exit_on_disconnect")
        && load_symbol((void **)&api.add_match, lib, "dbus_bus_add_match")
        && load_symbol((void **)&api.flush, lib, "dbus_connection_flush")
        && load_symbol((void **)&api.get_unix_fd, lib, "dbus_connection_get_unix_fd")
        && load_symbol((void **)&api.read_write, lib, "dbus_connection_read_write")
        && load_symbol((void **)&api.pop_message, lib, "dbus_connection_pop_message")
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
        && load_symbol((void **)&api.iter_get_arg_type, lib, "dbus_message_iter_get_arg_type")
        && load_symbol((void **)&api.iter_get_basic, lib, "dbus_message_iter_get_basic")
        && load_symbol((void **)&api.iter_next, lib, "dbus_message_iter_next");
    if (ok && api.threads_init() == 0) {
        ok = false;
    }
    api_ready = ok;
    return ok;
}

static char *copy_text(const uint8_t *bytes, size_t len) {
    if (!bytes || len == 0) {
        return strdup("");
    }
    size_t used = len < NOTIFY_MAX_TEXT ? len : NOTIFY_MAX_TEXT;
    char *out = malloc(used + 1);
    if (!out) {
        return NULL;
    }
    memcpy(out, bytes, used);
    out[used] = '\0';
    return out;
}

static char *escape_markup(const char *text) {
    if (!text) {
        return strdup("");
    }
    size_t len = strlen(text);
    size_t extra = 0;
    for (size_t i = 0; i < len; i++) {
        switch (text[i]) {
            case '&': extra += 4; break;
            case '<':
            case '>': extra += 3; break;
            case '"':
            case '\'': extra += 5; break;
            default: break;
        }
    }
    char *out = malloc(len + extra + 1);
    if (!out) {
        return NULL;
    }
    size_t at = 0;
    for (size_t i = 0; i < len; i++) {
        switch (text[i]) {
            case '&': memcpy(out + at, "&amp;", 5); at += 5; break;
            case '<': memcpy(out + at, "&lt;", 4); at += 4; break;
            case '>': memcpy(out + at, "&gt;", 4); at += 4; break;
            case '"': memcpy(out + at, "&quot;", 6); at += 6; break;
            case '\'': memcpy(out + at, "&#39;", 5); at += 5; break;
            default: out[at++] = text[i]; break;
        }
    }
    out[at] = '\0';
    return out;
}

static void free_job(NotifyJob *job) {
    if (!job) {
        return;
    }
    free(job->summary);
    free(job->body);
    free(job);
}

static void emit_event(uint64_t token, bool dropped) {
    if (event_pipe[1] < 0 || token == 0 || (token & NOTIFY_DROPPED_BIT) != 0) {
        return;
    }
    uint64_t value = dropped ? (token | NOTIFY_DROPPED_BIT) : token;
    ssize_t written = write(event_pipe[1], &value, sizeof(value));
    (void)written;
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

static bool bind_take(uint32_t id, uint64_t *token) {
    for (unsigned int i = 0; i < NOTIFY_MAX_BINDS; i++) {
        if (binds[i].used && binds[i].id == id) {
            *token = binds[i].token;
            binds[i].used = 0;
            binds[i].token = 0;
            return true;
        }
    }
    return false;
}

static void bind_drop(uint32_t id) {
    uint64_t token = 0;
    if (bind_take(id, &token)) {
        emit_event(token, true);
    }
}

static void bind_clear_emit(void) {
    for (unsigned int i = 0; i < NOTIFY_MAX_BINDS; i++) {
        if (binds[i].used) {
            emit_event(binds[i].token, true);
            binds[i].used = 0;
            binds[i].token = 0;
        }
    }
    bind_next = 0;
}

static void bind_add(uint32_t id, uint64_t token) {
    uint64_t old = 0;
    if (bind_take(id, &old) && old != token) {
        emit_event(old, true);
    }
    unsigned int index = NOTIFY_MAX_BINDS;
    for (unsigned int i = 0; i < NOTIFY_MAX_BINDS; i++) {
        unsigned int at = (bind_next + i) % NOTIFY_MAX_BINDS;
        if (!binds[at].used) {
            index = at;
            break;
        }
    }
    if (index == NOTIFY_MAX_BINDS) {
        index = bind_next;
        if (binds[index].used && binds[index].token != token) {
            emit_event(binds[index].token, true);
        }
    }
    binds[index].id = id;
    binds[index].token = token;
    binds[index].used = 1;
    bind_next = (index + 1u) % NOTIFY_MAX_BINDS;
}

static void copy_owner(const char *owner) {
    if (!owner || owner[0] != ':') {
        if (service_owner[0] != '\0') {
            bind_clear_emit();
            service_owner[0] = '\0';
        }
        return;
    }
    if (service_owner[0] != '\0' && strcmp(service_owner, owner) != 0) {
        bind_clear_emit();
    }
    size_t len = strlen(owner);
    if (len >= NOTIFY_OWNER_MAX) {
        len = NOTIFY_OWNER_MAX - 1u;
    }
    memcpy(service_owner, owner, len);
    service_owner[len] = '\0';
}

static bool append_string(HNotifIter *iter, const char *value) {
    const char *arg = value ? value : "";
    return api.iter_append_basic(iter, 's', &arg) != 0;
}

static bool append_uint(HNotifIter *iter, uint32_t value) {
    return api.iter_append_basic(iter, 'u', &value) != 0;
}

static bool append_int(HNotifIter *iter, int32_t value) {
    return api.iter_append_basic(iter, 'i', &value) != 0;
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

static bool notify_add_match(void *conn, const char *rule) {
    HNotifError err;
    setup_error(&err);
    api.add_match(conn, rule, &err);
    bool ok = api.error_is_set(&err) == 0;
    clear_error(&err);
    return ok;
}

static bool notify_get_owner(void *conn, char *out, size_t cap) {
    if (!out || cap < 2) {
        return false;
    }
    out[0] = '\0';
    void *message = api.new_method_call(
        "org.freedesktop.DBus",
        "/org/freedesktop/DBus",
        "org.freedesktop.DBus",
        "GetNameOwner"
    );
    if (!message) {
        return false;
    }
    HNotifIter iter;
    api.iter_init_append(message, &iter);
    bool ok = append_string(&iter, NOTIFY_SERVICE);
    if (!ok) {
        api.message_unref(message);
        return false;
    }
    HNotifError err;
    setup_error(&err);
    void *reply = api.send_with_reply_and_block(conn, message, 500, &err);
    api.message_unref(message);
    if (reply && api.error_is_set(&err) == 0 && api.message_get_type(reply) == 2) {
        HNotifIter reply_iter;
        if (api.iter_init(reply, &reply_iter) != 0 && api.iter_get_arg_type(&reply_iter) == 's') {
            const char *owner = NULL;
            api.iter_get_basic(&reply_iter, &owner);
            if (owner && owner[0] == ':') {
                size_t len = strlen(owner);
                if (len < cap) {
                    memcpy(out, owner, len + 1u);
                    ok = true;
                }
            }
        }
    }
    if (reply) {
        api.message_unref(reply);
    }
    clear_error(&err);
    return ok;
}

static void notify_disconnect(void **conn_ptr, int *fd_ptr) {
    void *conn = *conn_ptr;
    if (conn) {
        api.connection_close(conn);
        api.connection_unref(conn);
    }
    *conn_ptr = NULL;
    if (fd_ptr) {
        *fd_ptr = -1;
    }
    service_owner[0] = '\0';
    bind_clear_emit();
}

static void *notify_connect(void) {
    HNotifError err;
    setup_error(&err);
    void *conn = api.bus_get_private(0, &err);
    if (!conn || api.error_is_set(&err) != 0) {
        clear_error(&err);
        if (conn) {
            api.connection_close(conn);
            api.connection_unref(conn);
        }
        return NULL;
    }
    api.exit_on_disconnect(conn, 0);
    const char *rules[3] = {
        "type='signal',interface='org.freedesktop.Notifications',member='ActionInvoked',path='/org/freedesktop/Notifications'",
        "type='signal',interface='org.freedesktop.Notifications',member='NotificationClosed',path='/org/freedesktop/Notifications'",
        "type='signal',interface='org.freedesktop.DBus',member='NameOwnerChanged',path='/org/freedesktop/DBus',arg0='org.freedesktop.Notifications'"
    };
    for (unsigned int i = 0; i < 3; i++) {
        if (!notify_add_match(conn, rules[i])) {
            api.connection_close(conn);
            api.connection_unref(conn);
            return NULL;
        }
    }
    api.flush(conn);
    char owner[NOTIFY_OWNER_MAX];
    if (notify_get_owner(conn, owner, sizeof(owner))) {
        copy_owner(owner);
    } else {
        copy_owner("");
    }
    return conn;
}

static bool read_uint_string(void *message, uint32_t *number, const char **text) {
    HNotifIter iter;
    if (api.iter_init(message, &iter) == 0) {
        return false;
    }
    if (api.iter_get_arg_type(&iter) != 'u') {
        return false;
    }
    api.iter_get_basic(&iter, number);
    if (api.iter_next(&iter) == 0 || api.iter_get_arg_type(&iter) != 's') {
        return false;
    }
    api.iter_get_basic(&iter, text);
    return true;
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

static bool notify_sender_ok(void *message, const char *expected_owner) {
    const char *sender = api.message_get_sender(message);
    const char *path = api.message_get_path(message);
    if (!sender || !path || expected_owner[0] == '\0') {
        return false;
    }
    return strcmp(sender, expected_owner) == 0 && strcmp(path, NOTIFY_PATH) == 0;
}

static void drain_messages(void *conn) {
    (void)conn;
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
                if (strcmp(iface, NOTIFY_IFACE) == 0 && notify_sender_ok(message, service_owner)) {
                    if (strcmp(member, "ActionInvoked") == 0) {
                        uint32_t id = 0;
                        const char *action = NULL;
                        if (read_uint_string(message, &id, &action) && action
                            && (strcmp(action, "default") == 0 || action[0] == '\0')) {
                            uint64_t token = 0;
                            if (bind_take(id, &token)) {
                                emit_event(token, false);
                            }
                        }
                    } else if (strcmp(member, "NotificationClosed") == 0) {
                        HNotifIter iter;
                        if (api.iter_init(message, &iter) != 0 && api.iter_get_arg_type(&iter) == 'u') {
                            uint32_t id = 0;
                            api.iter_get_basic(&iter, &id);
                            bind_drop(id);
                        }
                    }
                } else if (strcmp(iface, "org.freedesktop.DBus") == 0
                    && strcmp(member, "NameOwnerChanged") == 0
                    && strcmp(sender, "org.freedesktop.DBus") == 0
                    && strcmp(path, "/org/freedesktop/DBus") == 0) {
                    const char *name = NULL;
                    const char *old_owner = NULL;
                    const char *new_owner = NULL;
                    if (read_three_strings(message, &name, &old_owner, &new_owner)
                        && name && strcmp(name, NOTIFY_SERVICE) == 0 && new_owner) {
                        copy_owner(new_owner);
                    }
                }
            }
        }
        api.message_unref(message);
    }
}

static bool send_notification(void *conn, NotifyJob *job) {
    void *message = api.new_method_call(
        NOTIFY_SERVICE,
        NOTIFY_PATH,
        NOTIFY_IFACE,
        "Notify"
    );
    if (!message) {
        return false;
    }
    char *escaped = escape_markup(job->body);
    if (!escaped) {
        api.message_unref(message);
        return false;
    }
    HNotifIter iter;
    api.iter_init_append(message, &iter);
    bool ok = append_string(&iter, "Hearth")
        && append_uint(&iter, 0)
        && append_string(&iter, "")
        && append_string(&iter, job->summary)
        && append_string(&iter, escaped);
    free(escaped);
    HNotifIter actions;
    if (ok) {
        ok = api.iter_open_container(&iter, 'a', "s", &actions) != 0
            && append_string(&actions, "default")
            && append_string(&actions, "")
            && api.iter_close_container(&iter, &actions) != 0;
    }
    HNotifIter hints;
    if (ok) {
        ok = api.iter_open_container(&iter, 'a', "{sv}", &hints) != 0;
        if (ok) {
            HNotifIter entry;
            ok = api.iter_open_container(&hints, 'e', NULL, &entry) != 0;
            if (ok) {
                ok = append_string(&entry, "suppress-sound");
                HNotifIter variant;
                if (ok) {
                    ok = api.iter_open_container(&entry, 'v', "b", &variant) != 0;
                    if (ok) {
                        uint32_t suppress = 1;
                        ok = api.iter_append_basic(&variant, 'b', &suppress) != 0
                            && api.iter_close_container(&entry, &variant) != 0;
                    }
                }
                if (ok) {
                    ok = api.iter_close_container(&hints, &entry) != 0;
                }
            }
            if (ok) {
                ok = api.iter_close_container(&iter, &hints) != 0;
            }
        }
    }
    if (ok) {
        ok = append_int(&iter, -1);
    }
    if (!ok) {
        api.message_unref(message);
        return false;
    }
    HNotifError err;
    setup_error(&err);
    void *reply = api.send_with_reply_and_block(conn, message, 750, &err);
    api.message_unref(message);
    bool sent = false;
    if (reply && api.error_is_set(&err) == 0 && api.message_get_type(reply) == 2) {
        HNotifIter reply_iter;
        if (api.iter_init(reply, &reply_iter) != 0 && api.iter_get_arg_type(&reply_iter) == 'u') {
            uint32_t id = 0;
            api.iter_get_basic(&reply_iter, &id);
            char owner[NOTIFY_OWNER_MAX];
            bool got_owner = notify_get_owner(conn, owner, sizeof(owner));
            if (!got_owner) {
                const char *reply_sender = api.message_get_sender(reply);
                if (reply_sender && reply_sender[0] == ':' && strlen(reply_sender) < sizeof(owner)) {
                    memcpy(owner, reply_sender, strlen(reply_sender) + 1u);
                    got_owner = true;
                }
            }
            if (got_owner) {
                copy_owner(owner);
                if (service_owner[0] != '\0') {
                    bind_add(id, job->token);
                    sent = true;
                }
            }
        }
    }
    if (reply) {
        api.message_unref(reply);
    }
    clear_error(&err);
    return sent;
}

static NotifyJob *take_jobs(void) {
    pthread_mutex_lock(&notify_lock);
    NotifyJob *batch = job_head;
    job_head = NULL;
    job_tail = NULL;
    job_count = 0;
    pthread_mutex_unlock(&notify_lock);
    return batch;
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

static void *notify_worker(void *unused) {
    (void)unused;
    void *conn = NULL;
    int conn_fd = -1;
    while (!atomic_load(&notify_stopping)) {
        NotifyJob *batch = take_jobs();
        if (batch && !conn) {
            conn = notify_connect();
            conn_fd = -1;
            if (conn && api.get_unix_fd(conn, &conn_fd) == 0) {
                api.connection_close(conn);
                api.connection_unref(conn);
                conn = NULL;
                conn_fd = -1;
            }
        }
        while (batch) {
            NotifyJob *next = batch->next;
            batch->next = NULL;
            if (!conn || !send_notification(conn, batch)) {
                emit_event(batch->token, true);
            }
            free_job(batch);
            batch = next;
        }
        if (conn && conn_fd >= 0) {
            if (api.read_write(conn, 0) == 0 || api.is_connected(conn) == 0) {
                notify_disconnect(&conn, &conn_fd);
            } else {
                drain_messages(conn);
            }
        }
        if (atomic_load(&notify_stopping)) {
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
        if (count > 1 && conn && (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            if (api.read_write(conn, 0) == 0 || api.is_connected(conn) == 0) {
                notify_disconnect(&conn, &conn_fd);
                continue;
            }
            drain_messages(conn);
        }
        int request_index = count - 1;
        if ((fds[request_index].revents & POLLIN) != 0) {
            drain_requests();
        }
        if (conn && api.is_connected(conn) == 0) {
            notify_disconnect(&conn, &conn_fd);
        }
    }
    if (conn) {
        notify_disconnect(&conn, &conn_fd);
    }
    NotifyJob *leftover = take_jobs();
    while (leftover) {
        NotifyJob *next = leftover->next;
        emit_event(leftover->token, true);
        free_job(leftover);
        leftover = next;
    }
    bind_clear_emit();
    service_owner[0] = '\0';
    return NULL;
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

int32_t hearth_notify_start(void) {
    pthread_mutex_lock(&notify_start_lock);
    if (started) {
        int32_t fd = event_pipe[0];
        pthread_mutex_unlock(&notify_start_lock);
        return fd;
    }
    if (!notify_load_api()) {
        pthread_mutex_unlock(&notify_start_lock);
        return -1;
    }
    if (!make_pipe(event_pipe) || !make_pipe(request_pipe)) {
        close_pipe(event_pipe);
        close_pipe(request_pipe);
        pthread_mutex_unlock(&notify_start_lock);
        return -1;
    }
    memset(binds, 0, sizeof(binds));
    bind_next = 0;
    service_owner[0] = '\0';
    atomic_store(&notify_stopping, false);
    if (pthread_create(&worker_thread, NULL, notify_worker, NULL) != 0) {
        close_pipe(event_pipe);
        close_pipe(request_pipe);
        pthread_mutex_unlock(&notify_start_lock);
        return -1;
    }
    started = true;
    int32_t fd = event_pipe[0];
    pthread_mutex_unlock(&notify_start_lock);
    return fd;
}

void hearth_notify_stop(void) {
    pthread_mutex_lock(&notify_start_lock);
    if (!started) {
        pthread_mutex_unlock(&notify_start_lock);
        return;
    }
    atomic_store(&notify_stopping, true);
    wake_worker();
    pthread_t thread = worker_thread;
    pthread_mutex_unlock(&notify_start_lock);
    pthread_join(thread, NULL);
    pthread_mutex_lock(&notify_start_lock);
    close_pipe(event_pipe);
    close_pipe(request_pipe);
    started = false;
    pthread_mutex_unlock(&notify_start_lock);
}

uint64_t hearth_notify_send(uint64_t token, const uint8_t *summary, size_t summary_len, const uint8_t *body, size_t body_len) {
    if (token == 0 || (token & NOTIFY_DROPPED_BIT) != 0) {
        return 0;
    }
    pthread_mutex_lock(&notify_start_lock);
    bool live = started && request_pipe[1] >= 0;
    pthread_mutex_unlock(&notify_start_lock);
    if (!live) {
        return 0;
    }
    NotifyJob *job = malloc(sizeof(*job));
    if (!job) {
        return 0;
    }
    job->token = token;
    job->summary = copy_text(summary, summary_len);
    job->body = copy_text(body, body_len);
    job->next = NULL;
    if (!job->summary || !job->body) {
        free_job(job);
        return 0;
    }
    pthread_mutex_lock(&notify_lock);
    if (job_count >= NOTIFY_MAX_JOBS) {
        pthread_mutex_unlock(&notify_lock);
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
    pthread_mutex_unlock(&notify_lock);
    if (!wake_worker()) {
        return 0;
    }
    return 1;
}

uint64_t hearth_notify_take(uint64_t *tokens, size_t cap) {
    if (!tokens || cap == 0 || event_pipe[0] < 0) {
        return 0;
    }
    uint64_t out = 0;
    while (out < cap) {
        uint64_t value = 0;
        ssize_t got = read(event_pipe[0], &value, sizeof(value));
        if (got != (ssize_t)sizeof(value)) {
            break;
        }
        tokens[out] = value;
        out++;
    }
    return out;
}

static xcb_atom_t notify_atom(xcb_connection_t *conn, const char *name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(conn, cookie, NULL);
    if (!reply) {
        return XCB_ATOM_NONE;
    }
    xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

static uint32_t notify_window_pid(xcb_connection_t *conn, xcb_window_t window, xcb_atom_t pid_atom) {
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

static xcb_window_t notify_find_window(xcb_connection_t *conn, xcb_window_t parent, xcb_atom_t pid_atom, uint32_t pid, int depth) {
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
        if (notify_window_pid(conn, child, pid_atom) == pid) {
            found = child;
            break;
        }
        found = notify_find_window(conn, child, pid_atom, pid, depth - 1);
    }
    free(reply);
    return found;
}

static xcb_window_t notify_pid_window(xcb_connection_t *conn, xcb_window_t root, xcb_atom_t client_list, xcb_atom_t pid_atom, uint32_t pid) {
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, root, client_list, XCB_ATOM_WINDOW, 0, 4096);
    xcb_get_property_reply_t *reply = xcb_get_property_reply(conn, cookie, NULL);
    xcb_window_t found = XCB_WINDOW_NONE;
    if (reply) {
        if (xcb_get_property_value_length(reply) >= 4) {
            xcb_window_t *windows = (xcb_window_t *)xcb_get_property_value(reply);
            int count = xcb_get_property_value_length(reply) / 4;
            for (int i = 0; i < count; i++) {
                if (notify_window_pid(conn, windows[i], pid_atom) == pid) {
                    found = windows[i];
                    break;
                }
            }
        }
        free(reply);
    }
    if (found == XCB_WINDOW_NONE) {
        found = notify_find_window(conn, root, pid_atom, pid, 3);
    }
    return found;
}

void hearth_notify_activate(void) {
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
    xcb_atom_t client_list = notify_atom(conn, "_NET_CLIENT_LIST");
    xcb_atom_t pid_atom = notify_atom(conn, "_NET_WM_PID");
    xcb_atom_t active_atom = notify_atom(conn, "_NET_ACTIVE_WINDOW");
    if (client_list != XCB_ATOM_NONE && pid_atom != XCB_ATOM_NONE) {
        xcb_window_t window = notify_pid_window(conn, root, client_list, pid_atom, (uint32_t)getpid());
        if (window != XCB_WINDOW_NONE) {
            if (active_atom != XCB_ATOM_NONE) {
                xcb_client_message_event_t event;
                memset(&event, 0, sizeof(event));
                event.response_type = XCB_CLIENT_MESSAGE;
                event.format = 32;
                event.window = window;
                event.type = active_atom;
                event.data.data32[0] = 1;
                event.data.data32[1] = XCB_CURRENT_TIME;
                event.data.data32[2] = 0;
                event.data.data32[3] = 0;
                event.data.data32[4] = 0;
                xcb_send_event(conn, 0, root,
                    XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                    (const char *)&event);
            }
            xcb_map_window(conn, window);
            xcb_set_input_focus(conn, XCB_INPUT_FOCUS_PARENT, window, XCB_CURRENT_TIME);
            xcb_flush(conn);
        }
    }
    xcb_disconnect(conn);
}
