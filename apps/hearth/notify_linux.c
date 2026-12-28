#define _POSIX_C_SOURCE 200809L

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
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

typedef void (*FnVoid)(void);
typedef void (*FnError)(HNotifError *);
typedef int (*FnErrorSet)(const HNotifError *);
typedef void *(*FnBusGet)(int, HNotifError *);
typedef void (*FnExitOnDisc)(void *, uint32_t);
typedef void (*FnAddMatch)(void *, const char *, HNotifError *);
typedef void (*FnFlush)(void *);
typedef int (*FnGetFd)(void *, int *);
typedef int (*FnReadWrite)(void *, int);
typedef void *(*FnPopMessage)(void *);
typedef void (*FnClose)(void *);
typedef void (*FnUnref)(void *);
typedef int (*FnIsConnected)(void *);
typedef void *(*FnNewCall)(const char *, const char *, const char *, const char *);
typedef void (*FnInitAppend)(void *, HNotifIter *);
typedef int (*FnOpenContainer)(HNotifIter *, int, const char *, HNotifIter *);
typedef int (*FnAppendBasic)(HNotifIter *, int, const void *);
typedef int (*FnCloseContainer)(HNotifIter *, HNotifIter *);
typedef void *(*FnSendBlock)(void *, void *, int, HNotifError *);
typedef int (*FnMessageType)(void *);
typedef const char *(*FnMessageField)(void *);
typedef int (*FnIterInit)(void *, HNotifIter *);
typedef int (*FnIterArgType)(HNotifIter *);
typedef void (*FnIterGetBasic)(HNotifIter *, void *);
typedef int (*FnIterNext)(HNotifIter *);

typedef struct {
    void *lib;
    FnVoid threads_init;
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
static NotifyApi api;
static bool api_loaded = false;
static bool api_ready = false;
static NotifyBind binds[NOTIFY_MAX_BINDS];
static unsigned int bind_next = 0;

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
        && load_symbol((void **)&api.iter_init, lib, "dbus_message_iter_init")
        && load_symbol((void **)&api.iter_get_arg_type, lib, "dbus_message_iter_get_arg_type")
        && load_symbol((void **)&api.iter_get_basic, lib, "dbus_message_iter_get_basic")
        && load_symbol((void **)&api.iter_next, lib, "dbus_message_iter_next");
    api_ready = ok;
    if (ok) {
        api.threads_init();
    }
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

static void free_job(NotifyJob *job) {
    if (!job) {
        return;
    }
    free(job->summary);
    free(job->body);
    free(job);
}

static void wake_worker(void) {
    uint8_t one = 1;
    ssize_t written = write(request_pipe[1], &one, 1);
    (void)written;
}

static void bind_remove(uint32_t id) {
    for (unsigned int i = 0; i < NOTIFY_MAX_BINDS; i++) {
        if (binds[i].used && binds[i].id == id) {
            binds[i].used = 0;
            binds[i].token = 0;
        }
    }
}

static void bind_add(uint32_t id, uint64_t token) {
    bind_remove(id);
    unsigned int index = bind_next;
    for (unsigned int i = 0; i < NOTIFY_MAX_BINDS; i++) {
        unsigned int at = (bind_next + i) % NOTIFY_MAX_BINDS;
        if (!binds[at].used) {
            index = at;
            break;
        }
    }
    binds[index].id = id;
    binds[index].token = token;
    binds[index].used = 1;
    bind_next = (index + 1) % NOTIFY_MAX_BINDS;
}

static bool bind_token(uint32_t id, uint64_t *token) {
    for (unsigned int i = 0; i < NOTIFY_MAX_BINDS; i++) {
        if (binds[i].used && binds[i].id == id) {
            *token = binds[i].token;
            return true;
        }
    }
    return false;
}

static void emit_token(uint64_t token) {
    if (event_pipe[1] < 0) {
        return;
    }
    ssize_t written = write(event_pipe[1], &token, sizeof(token));
    (void)written;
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
    if (api.error_is_set(err)) {
        api.error_free(err);
    }
}

static void *notify_connect(void) {
    HNotifError err;
    setup_error(&err);
    void *conn = api.bus_get_private(0, &err);
    if (!conn || api.error_is_set(&err)) {
        clear_error(&err);
        if (conn) {
            api.connection_close(conn);
            api.connection_unref(conn);
        }
        return NULL;
    }
    api.exit_on_disconnect(conn, 0);
    HNotifError match_err;
    setup_error(&match_err);
    api.add_match(conn, "type='signal',interface='org.freedesktop.Notifications',member='ActionInvoked'", &match_err);
    clear_error(&match_err);
    setup_error(&match_err);
    api.add_match(conn, "type='signal',interface='org.freedesktop.Notifications',member='NotificationClosed'", &match_err);
    clear_error(&match_err);
    api.flush(conn);
    return conn;
}

static bool read_uint_string(void *message, uint32_t *number, const char **text) {
    HNotifIter iter;
    if (!api.iter_init(message, &iter)) {
        return false;
    }
    if (api.iter_get_arg_type(&iter) != 'u') {
        return false;
    }
    api.iter_get_basic(&iter, number);
    if (!api.iter_next(&iter) || api.iter_get_arg_type(&iter) != 's') {
        return false;
    }
    api.iter_get_basic(&iter, text);
    return true;
}

static void drain_messages(void *conn) {
    for (;;) {
        void *message = api.pop_message(conn);
        if (!message) {
            break;
        }
        if (api.message_get_type(message) == 4) {
            const char *iface = api.message_get_interface(message);
            const char *member = api.message_get_member(message);
            if (iface && member && strcmp(iface, "org.freedesktop.Notifications") == 0) {
                if (strcmp(member, "ActionInvoked") == 0) {
                    uint32_t id = 0;
                    const char *action = NULL;
                    if (read_uint_string(message, &id, &action) && action
                        && (strcmp(action, "default") == 0 || action[0] == '\0')) {
                        uint64_t token = 0;
                        if (bind_token(id, &token)) {
                            bind_remove(id);
                            emit_token(token);
                        }
                    }
                } else if (strcmp(member, "NotificationClosed") == 0) {
                    HNotifIter iter;
                    if (api.iter_init(message, &iter) && api.iter_get_arg_type(&iter) == 'u') {
                        uint32_t id = 0;
                        api.iter_get_basic(&iter, &id);
                        bind_remove(id);
                    }
                }
            }
        }
        api.message_unref(message);
    }
}

static bool send_notification(void *conn, NotifyJob *job) {
    void *message = api.new_method_call(
        "org.freedesktop.Notifications",
        "/org/freedesktop/Notifications",
        "org.freedesktop.Notifications",
        "Notify"
    );
    if (!message) {
        return false;
    }
    HNotifIter iter;
    api.iter_init_append(message, &iter);
    bool ok = append_string(&iter, "Hearth")
        && append_uint(&iter, 0)
        && append_string(&iter, "")
        && append_string(&iter, job->summary)
        && append_string(&iter, job->body);
    HNotifIter actions;
    if (ok) {
        ok = api.iter_open_container(&iter, 'a', "s", &actions) != 0
            && append_string(&actions, "default")
            && append_string(&actions, "")
            && api.iter_close_container(&iter, &actions) != 0;
    }
    HNotifIter hints;
    if (ok) {
        ok = api.iter_open_container(&iter, 'a', "{sv}", &hints) != 0
            && api.iter_close_container(&iter, &hints) != 0;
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
        if (api.iter_init(reply, &reply_iter) && api.iter_get_arg_type(&reply_iter) == 'u') {
            uint32_t id = 0;
            api.iter_get_basic(&reply_iter, &id);
            bind_add(id, job->token);
            sent = true;
        }
    }
    if (reply) {
        api.message_unref(reply);
    }
    clear_error(&err);
    return sent;
}

static void *notify_worker(void *unused) {
    (void)unused;
    void *conn = NULL;
    int conn_fd = -1;
    for (;;) {
        NotifyJob *batch = NULL;
        pthread_mutex_lock(&notify_lock);
        batch = job_head;
        job_head = NULL;
        job_tail = NULL;
        job_count = 0;
        pthread_mutex_unlock(&notify_lock);
        if (batch && !conn) {
            conn = notify_connect();
            conn_fd = -1;
            if (conn && !api.get_unix_fd(conn, &conn_fd)) {
                conn_fd = -1;
            }
        }
        while (batch) {
            NotifyJob *next = batch->next;
            batch->next = NULL;
            if (conn) {
                send_notification(conn, batch);
            }
            free_job(batch);
            batch = next;
        }
        if (conn && conn_fd >= 0) {
            if (api.read_write(conn, 0) == 0 || api.is_connected(conn) == 0) {
                api.connection_close(conn);
                api.connection_unref(conn);
                conn = NULL;
                conn_fd = -1;
            } else {
                drain_messages(conn);
            }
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
                api.connection_close(conn);
                api.connection_unref(conn);
                conn = NULL;
                conn_fd = -1;
                continue;
            }
            drain_messages(conn);
        }
        int request_index = count - 1;
        if ((fds[request_index].revents & POLLIN) != 0) {
            uint8_t drain[64];
            for (;;) {
                ssize_t got = read(request_pipe[0], drain, sizeof(drain));
                if (got <= 0) {
                    break;
                }
            }
        }
        if (conn && api.is_connected(conn) == 0) {
            api.connection_close(conn);
            api.connection_unref(conn);
            conn = NULL;
            conn_fd = -1;
        }
    }
    return NULL;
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
    if (pipe(event_pipe) != 0) {
        pthread_mutex_unlock(&notify_start_lock);
        return -1;
    }
    if (pipe(request_pipe) != 0) {
        close(event_pipe[0]);
        close(event_pipe[1]);
        event_pipe[0] = -1;
        event_pipe[1] = -1;
        pthread_mutex_unlock(&notify_start_lock);
        return -1;
    }
    for (int i = 0; i < 2; i++) {
        fcntl(event_pipe[i], F_SETFL, fcntl(event_pipe[i], F_GETFL, 0) | O_NONBLOCK);
        fcntl(request_pipe[i], F_SETFL, fcntl(request_pipe[i], F_GETFL, 0) | O_NONBLOCK);
        fcntl(event_pipe[i], F_SETFD, FD_CLOEXEC);
        fcntl(request_pipe[i], F_SETFD, FD_CLOEXEC);
    }
    memset(binds, 0, sizeof(binds));
    pthread_t worker;
    if (pthread_create(&worker, NULL, notify_worker, NULL) != 0) {
        close(event_pipe[0]);
        close(event_pipe[1]);
        close(request_pipe[0]);
        close(request_pipe[1]);
        event_pipe[0] = -1;
        event_pipe[1] = -1;
        request_pipe[0] = -1;
        request_pipe[1] = -1;
        pthread_mutex_unlock(&notify_start_lock);
        return -1;
    }
    pthread_detach(worker);
    started = true;
    int32_t fd = event_pipe[0];
    pthread_mutex_unlock(&notify_start_lock);
    return fd;
}

uint64_t hearth_notify_send(uint64_t token, const uint8_t *summary, size_t summary_len, const uint8_t *body, size_t body_len) {
    if (token == 0 || !started || request_pipe[1] < 0) {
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
    wake_worker();
    return 1;
}

uint64_t hearth_notify_take(uint64_t *tokens, size_t cap) {
    if (!tokens || cap == 0 || event_pipe[0] < 0) {
        return 0;
    }
    uint64_t out = 0;
    while (out < cap) {
        uint64_t token = 0;
        ssize_t got = read(event_pipe[0], &token, sizeof(token));
        if (got != (ssize_t)sizeof(token)) {
            break;
        }
        tokens[out] = token;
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
