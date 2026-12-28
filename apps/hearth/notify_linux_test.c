#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <dlfcn.h>
#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define TEST_DROPPED_BIT (1ULL << 63)
#define TEST_SERVICE "org.freedesktop.Notifications"
#define TEST_PATH "/org/freedesktop/Notifications"
#define TEST_IFACE "org.freedesktop.Notifications"

int32_t hearth_notify_start(void);
void hearth_notify_stop(void);
uint64_t hearth_notify_send(uint64_t token, const uint8_t *summary, size_t summary_len, const uint8_t *body, size_t body_len);
uint64_t hearth_notify_take(uint64_t *tokens, size_t cap);

typedef struct {
    const char *name;
    const char *message;
    unsigned int flags;
    void *padding;
} TDBusError;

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
} TDBusIter;

typedef uint32_t (*TFnThreadsInit)(void);
typedef void (*TFnError)(TDBusError *);
typedef uint32_t (*TFnErrorSet)(const TDBusError *);
typedef void *(*TFnBusGet)(int, TDBusError *);
typedef void (*TFnExitOnDisc)(void *, uint32_t);
typedef int (*TFnRequestName)(void *, const char *, uint32_t, TDBusError *);
typedef uint32_t (*TFnReadWrite)(void *, int);
typedef void *(*TFnPopMessage)(void *);
typedef uint32_t (*TFnSend)(void *, void *, uint32_t *);
typedef void (*TFnFlush)(void *);
typedef void (*TFnClose)(void *);
typedef void (*TFnUnref)(void *);
typedef void *(*TFnNewCall)(const char *, const char *, const char *, const char *);
typedef uint32_t (*TFnIterInit)(void *, TDBusIter *);
typedef uint32_t (*TFnIterInitAppend)(void *, TDBusIter *);
typedef uint32_t (*TFnIterAppend)(TDBusIter *, int, const void *);
typedef int (*TFnIterArgType)(TDBusIter *);
typedef void (*TFnIterGetBasic)(TDBusIter *, void *);
typedef uint32_t (*TFnIterNext)(TDBusIter *);
typedef void (*TFnIterRecurse)(TDBusIter *, TDBusIter *);
typedef int (*TFnMessageType)(void *);
typedef const char *(*TFnMessageField)(void *);
typedef void *(*TFnNewReturn)(void *);
typedef void *(*TFnNewSignal)(const char *, const char *, const char *);
typedef void (*TFnMessageUnref)(void *);

typedef struct {
    void *lib;
    TFnThreadsInit threads_init;
    TFnError error_init;
    TFnError error_free;
    TFnErrorSet error_is_set;
    TFnBusGet bus_get;
    TFnExitOnDisc exit_on_disconnect;
    TFnRequestName request_name;
    TFnReadWrite read_write;
    TFnPopMessage pop_message;
    TFnSend send;
    TFnFlush flush;
    TFnClose close_connection;
    TFnUnref unref_connection;
    TFnNewCall new_method_call;
    TFnIterInit iter_init;
    TFnIterInitAppend iter_init_append;
    TFnIterAppend iter_append;
    TFnIterArgType iter_arg_type;
    TFnIterGetBasic iter_get_basic;
    TFnIterNext iter_next;
    TFnIterRecurse iter_recurse;
    TFnMessageType message_type;
    TFnMessageField message_member;
    TFnNewReturn new_method_return;
    TFnNewSignal new_signal;
    TFnMessageUnref message_unref;
} TApi;

static bool load_sym(void **out, void *lib, const char *name) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return false;
    }
    *out = sym;
    return true;
}

static bool load_api(TApi *api) {
    memset(api, 0, sizeof(*api));
    void *lib = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        lib = dlopen("libdbus-1.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!lib) {
        return false;
    }
    api->lib = lib;
    bool ok = load_sym((void **)&api->threads_init, lib, "dbus_threads_init_default")
        && load_sym((void **)&api->error_init, lib, "dbus_error_init")
        && load_sym((void **)&api->error_free, lib, "dbus_error_free")
        && load_sym((void **)&api->error_is_set, lib, "dbus_error_is_set")
        && load_sym((void **)&api->bus_get, lib, "dbus_bus_get_private")
        && load_sym((void **)&api->exit_on_disconnect, lib, "dbus_connection_set_exit_on_disconnect")
        && load_sym((void **)&api->request_name, lib, "dbus_bus_request_name")
        && load_sym((void **)&api->read_write, lib, "dbus_connection_read_write")
        && load_sym((void **)&api->pop_message, lib, "dbus_connection_pop_message")
        && load_sym((void **)&api->send, lib, "dbus_connection_send")
        && load_sym((void **)&api->flush, lib, "dbus_connection_flush")
        && load_sym((void **)&api->close_connection, lib, "dbus_connection_close")
        && load_sym((void **)&api->unref_connection, lib, "dbus_connection_unref")
        && load_sym((void **)&api->new_method_call, lib, "dbus_message_new_method_call")
        && load_sym((void **)&api->iter_init, lib, "dbus_message_iter_init")
        && load_sym((void **)&api->iter_init_append, lib, "dbus_message_iter_init_append")
        && load_sym((void **)&api->iter_append, lib, "dbus_message_iter_append_basic")
        && load_sym((void **)&api->iter_arg_type, lib, "dbus_message_iter_get_arg_type")
        && load_sym((void **)&api->iter_get_basic, lib, "dbus_message_iter_get_basic")
        && load_sym((void **)&api->iter_next, lib, "dbus_message_iter_next")
        && load_sym((void **)&api->iter_recurse, lib, "dbus_message_iter_recurse")
        && load_sym((void **)&api->message_type, lib, "dbus_message_get_type")
        && load_sym((void **)&api->message_member, lib, "dbus_message_get_member")
        && load_sym((void **)&api->new_method_return, lib, "dbus_message_new_method_return")
        && load_sym((void **)&api->new_signal, lib, "dbus_message_new_signal")
        && load_sym((void **)&api->message_unref, lib, "dbus_message_unref");
    if (ok && api->threads_init() == 0) {
        ok = false;
    }
    return ok;
}

static void sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static void setup_err(TApi *api, TDBusError *err) {
    memset(err, 0, sizeof(*err));
    api->error_init(err);
}

static void clear_err(TApi *api, TDBusError *err) {
    if (api->error_is_set(err) != 0) {
        api->error_free(err);
    }
}

static bool iter_next_string(TApi *api, TDBusIter *iter, const char **out) {
    if (api->iter_next(iter) == 0 || api->iter_arg_type(iter) != 's') {
        return false;
    }
    api->iter_get_basic(iter, out);
    return *out != NULL;
}

static bool parse_notify(TApi *api, void *message, char **summary, char **body, bool *default_action) {
    TDBusIter iter;
    if (api->iter_init(message, &iter) == 0) {
        return false;
    }
    const char *text = NULL;
    if (api->iter_arg_type(&iter) != 's') {
        return false;
    }
    api->iter_get_basic(&iter, &text);
    if (api->iter_next(&iter) == 0 || api->iter_arg_type(&iter) != 'u') {
        return false;
    }
    uint32_t replaces = 0;
    api->iter_get_basic(&iter, &replaces);
    if (!iter_next_string(api, &iter, &text)) {
        return false;
    }
    const char *raw_summary = NULL;
    if (!iter_next_string(api, &iter, &raw_summary)) {
        return false;
    }
    const char *raw_body = NULL;
    if (!iter_next_string(api, &iter, &raw_body)) {
        return false;
    }
    if (api->iter_next(&iter) == 0 || api->iter_arg_type(&iter) != 'a') {
        return false;
    }
    TDBusIter actions;
    api->iter_recurse(&iter, &actions);
    const char *action = NULL;
    if (api->iter_arg_type(&actions) != 's') {
        return false;
    }
    api->iter_get_basic(&actions, &action);
    bool suppress_sound = false;
    if (api->iter_next(&iter) == 0 || api->iter_arg_type(&iter) != 'a') {
        return false;
    }
    TDBusIter hints;
    api->iter_recurse(&iter, &hints);
    while (api->iter_arg_type(&hints) == 'e') {
        TDBusIter entry;
        api->iter_recurse(&hints, &entry);
        if (api->iter_arg_type(&entry) != 's') {
            return false;
        }
        const char *key = NULL;
        api->iter_get_basic(&entry, &key);
        if (api->iter_next(&entry) == 0 || api->iter_arg_type(&entry) != 'v') {
            return false;
        }
        TDBusIter variant;
        api->iter_recurse(&entry, &variant);
        if (key && strcmp(key, "suppress-sound") == 0) {
            if (api->iter_arg_type(&variant) != 'b') {
                return false;
            }
            uint32_t value = 0;
            api->iter_get_basic(&variant, &value);
            suppress_sound = value != 0;
        }
        if (api->iter_next(&hints) == 0) {
            break;
        }
    }
    *default_action = action && strcmp(action, "default") == 0 && suppress_sound;
    *summary = strdup(raw_summary);
    *body = strdup(raw_body);
    return *summary != NULL && *body != NULL;
}

static bool send_reply(TApi *api, void *conn, void *call, uint32_t id) {
    void *reply = api->new_method_return(call);
    if (!reply) {
        return false;
    }
    TDBusIter iter;
    api->iter_init_append(reply, &iter);
    bool ok = api->iter_append(&iter, 'u', &id) != 0;
    uint32_t serial = 0;
    if (ok) {
        ok = api->send(conn, reply, &serial) != 0;
    }
    api->message_unref(reply);
    return ok;
}

static bool send_action(TApi *api, void *conn, const char *path, uint32_t id, const char *action) {
    void *signal = api->new_signal(path, TEST_IFACE, "ActionInvoked");
    if (!signal) {
        return false;
    }
    TDBusIter iter;
    api->iter_init_append(signal, &iter);
    const char *action_arg = action;
    bool ok = api->iter_append(&iter, 'u', &id) != 0
        && api->iter_append(&iter, 's', &action_arg) != 0;
    uint32_t serial = 0;
    if (ok) {
        ok = api->send(conn, signal, &serial) != 0;
    }
    api->message_unref(signal);
    if (ok) {
        api->flush(conn);
    }
    return ok;
}

static int fake_click(void) {
    TApi api;
    if (!load_api(&api)) {
        fprintf(stderr, "fake: libdbus unavailable\n");
        return 2;
    }
    TDBusError err;
    setup_err(&api, &err);
    void *conn = api.bus_get(0, &err);
    if (!conn || api.error_is_set(&err) != 0) {
        clear_err(&api, &err);
        fprintf(stderr, "fake: connect failed\n");
        return 2;
    }
    api.exit_on_disconnect(conn, 0);
    setup_err(&api, &err);
    int owned = api.request_name(conn, TEST_SERVICE, 0, &err);
    if (owned != 1) {
        clear_err(&api, &err);
        fprintf(stderr, "fake: name owner failed %d\n", owned);
        return 2;
    }
    setup_err(&api, &err);
    void *spoof = api.bus_get(0, &err);
    if (!spoof || api.error_is_set(&err) != 0) {
        clear_err(&api, &err);
        fprintf(stderr, "fake: spoof connect failed\n");
        return 2;
    }
    api.exit_on_disconnect(spoof, 0);
    int handled = 0;
    int loops = 0;
    while (handled < 2 && loops < 100) {
        loops++;
        if (api.read_write(conn, 50) == 0) {
            break;
        }
        for (;;) {
            void *message = api.pop_message(conn);
            if (!message) {
                break;
            }
            if (api.message_type(message) == 1 && api.message_member(message)
                && strcmp(api.message_member(message), "Notify") == 0) {
                char *summary = NULL;
                char *body = NULL;
                bool default_action = false;
                bool parsed = parse_notify(&api, message, &summary, &body, &default_action);
                handled++;
                uint32_t id = handled == 1 ? 7u : 8u;
                bool expect = parsed && default_action;
                if (handled == 1) {
                    expect = expect && strcmp(summary, "general") == 0
                        && strcmp(body, "New message from &lt;b&gt;Ann &amp; Co&lt;/b&gt;") == 0;
                } else {
                    expect = expect && strcmp(summary, "design") == 0 && strcmp(body, "second") == 0;
                }
                if (!expect) {
                    fprintf(stderr, "fake: bad Notify payload: summary=[%s] body=[%s]\n",
                        summary ? summary : "(null)", body ? body : "(null)");
                    free(summary);
                    free(body);
                    api.message_unref(message);
                    return 1;
                }
                free(summary);
                free(body);
                if (!send_reply(&api, conn, message, id)) {
                    fprintf(stderr, "fake: reply failed\n");
                    api.message_unref(message);
                    return 1;
                }
                if (handled == 1) {
                    if (!send_action(&api, spoof, TEST_PATH, id, "default")) {
                        fprintf(stderr, "fake: spoof action failed\n");
                        api.message_unref(message);
                        return 1;
                    }
                    if (!send_action(&api, conn, "/wrong", id, "default")) {
                        fprintf(stderr, "fake: wrong path action failed\n");
                        api.message_unref(message);
                        return 1;
                    }
                } else {
                    if (!send_action(&api, conn, TEST_PATH, id, "other")) {
                        fprintf(stderr, "fake: wrong action failed\n");
                        api.message_unref(message);
                        return 1;
                    }
                    if (!send_action(&api, conn, TEST_PATH, id, "default")) {
                        fprintf(stderr, "fake: action failed\n");
                        api.message_unref(message);
                        return 1;
                    }
                }
            }
            api.message_unref(message);
        }
    }
    api.flush(conn);
    sleep_ms(300);
    api.close_connection(spoof);
    api.unref_connection(spoof);
    api.close_connection(conn);
    api.unref_connection(conn);
    if (handled != 2) {
        fprintf(stderr, "fake: handled %d\n", handled);
        return 1;
    }
    printf("FAKE_OK\n");
    fflush(stdout);
    return 0;
}

static int fake_replace(void) {
    TApi api;
    if (!load_api(&api)) {
        return 2;
    }
    TDBusError err;
    setup_err(&api, &err);
    void *first = api.bus_get(0, &err);
    if (!first || api.error_is_set(&err) != 0) {
        clear_err(&api, &err);
        return 2;
    }
    api.exit_on_disconnect(first, 0);
    setup_err(&api, &err);
    if (api.request_name(first, TEST_SERVICE, 1u, &err) != 1) {
        clear_err(&api, &err);
        return 2;
    }
    int loops = 0;
    while (loops < 100) {
        loops++;
        if (api.read_write(first, 50) == 0) {
            break;
        }
        for (;;) {
            void *message = api.pop_message(first);
            if (!message) {
                break;
            }
            if (api.message_type(message) == 1 && api.message_member(message)
                && strcmp(api.message_member(message), "Notify") == 0) {
                setup_err(&api, &err);
                void *second = api.bus_get(0, &err);
                if (!second || api.error_is_set(&err) != 0) {
                    clear_err(&api, &err);
                    api.message_unref(message);
                    return 1;
                }
                api.exit_on_disconnect(second, 0);
                setup_err(&api, &err);
                int replaced = api.request_name(second, TEST_SERVICE, 2u, &err);
                if (replaced != 1) {
                    clear_err(&api, &err);
                    api.message_unref(message);
                    return 1;
                }
                bool replied = send_reply(&api, first, message, 7u);
                api.message_unref(message);
                api.flush(first);
                if (!replied || !send_action(&api, second, TEST_PATH, 7u, "default")) {
                    return 1;
                }
                sleep_ms(300);
                api.flush(second);
                api.close_connection(second);
                api.unref_connection(second);
                api.close_connection(first);
                api.unref_connection(first);
                printf("FAKE_OK\n");
                fflush(stdout);
                return 0;
            }
            api.message_unref(message);
        }
    }
    api.close_connection(first);
    api.unref_connection(first);
    return 1;
}

static int fake_stall(void) {
    TApi api;
    if (!load_api(&api)) {
        return 2;
    }
    TDBusError err;
    setup_err(&api, &err);
    void *conn = api.bus_get(0, &err);
    if (!conn || api.error_is_set(&err) != 0) {
        clear_err(&api, &err);
        return 2;
    }
    api.exit_on_disconnect(conn, 0);
    setup_err(&api, &err);
    if (api.request_name(conn, TEST_SERVICE, 0u, &err) != 1) {
        clear_err(&api, &err);
        return 2;
    }
    for (int i = 0; i < 200; i++) {
        if (api.read_write(conn, 25) == 0) {
            break;
        }
        for (;;) {
            void *message = api.pop_message(conn);
            if (!message) {
                break;
            }
            api.message_unref(message);
        }
    }
    api.close_connection(conn);
    api.unref_connection(conn);
    return 0;
}

static int fake_disconnect(void) {
    TApi api;
    if (!load_api(&api)) {
        return 2;
    }
    TDBusError err;
    setup_err(&api, &err);
    void *conn = api.bus_get(0, &err);
    if (!conn || api.error_is_set(&err) != 0) {
        clear_err(&api, &err);
        return 2;
    }
    api.exit_on_disconnect(conn, 0);
    setup_err(&api, &err);
    if (api.request_name(conn, TEST_SERVICE, 0, &err) != 1) {
        clear_err(&api, &err);
        return 2;
    }
    int loops = 0;
    while (loops < 100) {
        loops++;
        if (api.read_write(conn, 50) == 0) {
            break;
        }
        for (;;) {
            void *message = api.pop_message(conn);
            if (!message) {
                break;
            }
            if (api.message_type(message) == 1 && api.message_member(message)
                && strcmp(api.message_member(message), "Notify") == 0) {
                bool replied = send_reply(&api, conn, message, 7u);
                api.message_unref(message);
                api.flush(conn);
                api.close_connection(conn);
                api.unref_connection(conn);
                printf("FAKE_OK\n");
                fflush(stdout);
                return replied ? 0 : 1;
            }
            api.message_unref(message);
        }
    }
    api.close_connection(conn);
    api.unref_connection(conn);
    return 1;
}

static int wait_event(uint64_t want_token, bool want_dropped, int timeout_ms) {
    int waited = 0;
    while (waited < timeout_ms) {
        uint64_t values[16] = { 0 };
        uint64_t count = hearth_notify_take(values, 16);
        for (uint64_t i = 0; i < count; i++) {
            bool dropped = (values[i] & TEST_DROPPED_BIT) != 0;
            uint64_t token = values[i] & ~TEST_DROPPED_BIT;
            if (token == want_token && dropped == want_dropped) {
                return 0;
            }
        }
        sleep_ms(20);
        waited += 20;
    }
    return 1;
}

static int client_fail(void) {
    if (hearth_notify_start() < 0) {
        fprintf(stderr, "client: start failed\n");
        return 1;
    }
    const char *summary = "general";
    const char *body = "New message";
    if (!hearth_notify_send(1, (const uint8_t *)summary, strlen(summary), (const uint8_t *)body, strlen(body))) {
        fprintf(stderr, "client: queue failed\n");
        return 1;
    }
    int rc = wait_event(1, true, 3000);
    hearth_notify_stop();
    hearth_notify_stop();
    if (rc != 0) {
        fprintf(stderr, "client: missing dropped event\n");
        return 1;
    }
    printf("FAIL_OK\n");
    fflush(stdout);
    return 0;
}

static int client_click(void) {
    if (hearth_notify_start() < 0) {
        fprintf(stderr, "client: start failed\n");
        return 1;
    }
    const char *summary = "general";
    const char *body = "New message from <b>Ann & Co</b>";
    if (!hearth_notify_send(42, (const uint8_t *)summary, strlen(summary), (const uint8_t *)body, strlen(body))) {
        fprintf(stderr, "client: first queue failed\n");
        return 1;
    }
    const char *summary2 = "design";
    const char *body2 = "second";
    if (!hearth_notify_send(43, (const uint8_t *)summary2, strlen(summary2), (const uint8_t *)body2, strlen(body2))) {
        fprintf(stderr, "client: second queue failed\n");
        return 1;
    }
    uint64_t first = 0;
    int waited = 0;
    while (waited < 4000) {
        uint64_t values[16] = { 0 };
        uint64_t count = hearth_notify_take(values, 16);
        for (uint64_t i = 0; i < count; i++) {
            if (first == 0) {
                first = values[i];
            }
        }
        if (first != 0) {
            break;
        }
        sleep_ms(20);
        waited += 20;
    }
    if (first != 43) {
        fprintf(stderr, "client: wrong first event %llu\n", (unsigned long long)first);
        hearth_notify_stop();
        return 1;
    }
    int leaked = 0;
    for (int i = 0; i < 10; i++) {
        uint64_t values[16] = { 0 };
        uint64_t count = hearth_notify_take(values, 16);
        for (uint64_t j = 0; j < count; j++) {
            uint64_t token = values[j] & ~TEST_DROPPED_BIT;
            if (token == 42) {
                leaked = 1;
            }
        }
        sleep_ms(20);
    }
    hearth_notify_stop();
    if (leaked) {
        fprintf(stderr, "client: unverified action was delivered\n");
        return 1;
    }
    printf("CLICK_OK\n");
    fflush(stdout);
    return 0;
}

static int client_disconnect(void) {
    if (hearth_notify_start() < 0) {
        fprintf(stderr, "client: start failed\n");
        return 1;
    }
    const char *summary = "general";
    const char *body = "New message";
    if (!hearth_notify_send(44, (const uint8_t *)summary, strlen(summary), (const uint8_t *)body, strlen(body))) {
        fprintf(stderr, "client: queue failed\n");
        return 1;
    }
    int rc = wait_event(44, true, 4000);
    hearth_notify_stop();
    if (rc != 0) {
        fprintf(stderr, "client: missing dropped event\n");
        return 1;
    }
    printf("DISCONNECT_OK\n");
    fflush(stdout);
    return 0;
}

static int client_replace(void) {
    if (hearth_notify_start() < 0) {
        return 1;
    }
    const char *summary = "general";
    const char *body = "New message";
    if (!hearth_notify_send(45, (const uint8_t *)summary, strlen(summary), (const uint8_t *)body, strlen(body))) {
        return 1;
    }
    int dropped = wait_event(45, true, 4000);
    int activated = 0;
    for (int i = 0; i < 15; i++) {
        uint64_t values[16] = { 0 };
        uint64_t count = hearth_notify_take(values, 16);
        for (uint64_t j = 0; j < count; j++) {
            uint64_t token = values[j] & ~TEST_DROPPED_BIT;
            if (token == 45 && (values[j] & TEST_DROPPED_BIT) == 0) {
                activated = 1;
            }
        }
        sleep_ms(20);
    }
    hearth_notify_stop();
    if (dropped != 0 || activated) {
        fprintf(stderr, "client: replacement bound stale notification id\n");
        return 1;
    }
    printf("REPLACE_OK\n");
    fflush(stdout);
    return 0;
}

static long long monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000ll + (long long)ts.tv_nsec / 1000000ll;
}

static int pin_one_cpu(void) {
    cpu_set_t allowed;
    if (sched_getaffinity(0, sizeof(allowed), &allowed) != 0) {
        return 0;
    }
    for (int cpu = 0; cpu < CPU_SETSIZE; cpu++) {
        if (CPU_ISSET(cpu, &allowed)) {
            cpu_set_t one;
            CPU_ZERO(&one);
            CPU_SET(cpu, &one);
            return sched_setaffinity(0, sizeof(one), &one) == 0;
        }
    }
    return 0;
}

static int client_stall_shutdown(void) {
    pin_one_cpu();
    if (hearth_notify_start() < 0) {
        return 1;
    }
    const char *summary = "general";
    const char *body = "New message";
    for (uint64_t token = 1; token <= 64u; token++) {
        if (!hearth_notify_send(token, (const uint8_t *)summary, strlen(summary), (const uint8_t *)body, strlen(body))) {
            return 1;
        }
    }
    sleep_ms(100);
    long long started = monotonic_ms();
    hearth_notify_stop();
    long long elapsed = monotonic_ms() - started;
    if (elapsed >= 3000) {
        fprintf(stderr, "client: stalled shutdown took %lld ms\n", elapsed);
        return 1;
    }
    printf("STALL_OK %lld\n", elapsed);
    fflush(stdout);
    return 0;
}

static int run_stall(const char *self) {
    pid_t pid = fork();
    if (pid < 0) {
        return 1;
    }
    if (pid == 0) {
        char *const args[3] = { (char *)self, "fake-stall", NULL };
        execv(self, args);
        _exit(127);
    }
    sleep_ms(250);
    int rc = client_stall_shutdown();
    kill(pid, SIGTERM);
    int status = 0;
    waitpid(pid, &status, 0);
    return rc;
}

static int run_replace(const char *self) {
    pid_t pid = fork();
    if (pid < 0) {
        return 1;
    }
    if (pid == 0) {
        char *const args[3] = { (char *)self, "fake-replace", NULL };
        execv(self, args);
        _exit(127);
    }
    sleep_ms(250);
    int rc = client_replace();
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        return 1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "child fake-replace failed\n");
        return 1;
    }
    return rc;
}

static int run_child(const char *self, const char *mode, const char *expect) {
    pid_t pid = fork();
    if (pid < 0) {
        return 1;
    }
    if (pid == 0) {
        char *const args[3] = { (char *)self, (char *)mode, NULL };
        execv(self, args);
        _exit(127);
    }
    sleep_ms(250);
    int rc = strcmp(mode, "fake-click") == 0 ? client_click() : client_disconnect();
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        return 1;
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr, "child %s failed\n", mode);
        return 1;
    }
    if (rc != 0) {
        return 1;
    }
    (void)expect;
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "fake-click") == 0) {
        return fake_click();
    }
    if (argc >= 2 && strcmp(argv[1], "fake-disconnect") == 0) {
        return fake_disconnect();
    }
    if (argc >= 2 && strcmp(argv[1], "fake-replace") == 0) {
        return fake_replace();
    }
    if (argc >= 2 && strcmp(argv[1], "fake-stall") == 0) {
        return fake_stall();
    }
    if (argc >= 2 && strcmp(argv[1], "client-replace") == 0) {
        return client_replace();
    }
    if (argc >= 2 && strcmp(argv[1], "client-stall") == 0) {
        return client_stall_shutdown();
    }
    if (argc >= 2 && strcmp(argv[1], "all") == 0) {
        if (client_fail() != 0) {
            return 1;
        }
        if (run_child(argv[0], "fake-click", "CLICK_OK") != 0) {
            return 1;
        }
        if (run_child(argv[0], "fake-disconnect", "DISCONNECT_OK") != 0) {
            return 1;
        }
        if (run_replace(argv[0]) != 0) {
            return 1;
        }
        if (run_stall(argv[0]) != 0) {
            return 1;
        }
        printf("ALL_OK\n");
        return 0;
    }
    fprintf(stderr, "usage: notify_linux_test all\n");
    return 2;
}
