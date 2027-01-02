#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <dlfcn.h>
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

#define TEST_TOKEN 42ULL
#define TEST_TOKEN_LIMIT (1ULL << 61)
#define TEST_TOKEN_MASK (TEST_TOKEN_LIMIT - 1ULL)
#define TEST_STATUS_PICKED 0u
#define TEST_STATUS_CANCELLED 1u
#define TEST_STATUS_UNAVAILABLE 2u
#define TEST_STATUS_FAILED 3u
#define TEST_SERVICE "org.freedesktop.portal.Desktop"
#define TEST_PATH "/org/freedesktop/portal/desktop"
#define TEST_IFACE "org.freedesktop.portal.FileChooser"
#define TEST_REQUEST_IFACE "org.freedesktop.portal.Request"

int32_t hearth_picker_start(void);
void hearth_picker_stop(void);
uint64_t hearth_picker_open(uint64_t token, uint64_t host, const uint8_t *title, size_t title_len, uint64_t sound);
void hearth_picker_cancel(uint64_t token);
uint64_t hearth_picker_take(uint64_t *out, size_t cap);
uint64_t hearth_picker_result_len(uint64_t token);
uint64_t hearth_picker_result_copy(uint64_t token, uint8_t *out, size_t cap);
void hearth_picker_result_free(uint64_t token);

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
typedef void (*TFnErrorFree)(TDBusError *);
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
typedef void (*TFnIterInitAppend)(void *, TDBusIter *);
typedef uint32_t (*TFnIterAppend)(TDBusIter *, int, const void *);
typedef uint32_t (*TFnOpenContainer)(TDBusIter *, int, const char *, TDBusIter *);
typedef uint32_t (*TFnCloseContainer)(TDBusIter *, TDBusIter *);
typedef int (*TFnIterArgType)(TDBusIter *);
typedef void (*TFnIterGetBasic)(TDBusIter *, void *);
typedef uint32_t (*TFnIterNext)(TDBusIter *);
typedef void (*TFnIterRecurse)(TDBusIter *, TDBusIter *);
typedef int (*TFnMessageType)(void *);
typedef const char *(*TFnMessageField)(void *);
typedef void *(*TFnNewReturn)(void *);
typedef void *(*TFnNewSignal)(const char *, const char *, const char *);
typedef void *(*TFnNewError)(void *, const char *, const char *);
typedef void (*TFnMessageUnref)(void *);

typedef struct {
    void *lib;
    TFnThreadsInit threads_init;
    TFnError error_init;
    TFnErrorFree error_free;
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
    TFnOpenContainer iter_open_container;
    TFnCloseContainer iter_close_container;
    TFnIterArgType iter_arg_type;
    TFnIterGetBasic iter_get_basic;
    TFnIterNext iter_next;
    TFnIterRecurse iter_recurse;
    TFnMessageType message_type;
    TFnMessageField message_member;
    TFnMessageField message_interface;
    TFnMessageField message_path;
    TFnMessageField message_sender;
    TFnNewReturn new_method_return;
    TFnNewSignal new_signal;
    TFnNewError new_error;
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
        && load_sym((void **)&api->iter_open_container, lib, "dbus_message_iter_open_container")
        && load_sym((void **)&api->iter_close_container, lib, "dbus_message_iter_close_container")
        && load_sym((void **)&api->iter_arg_type, lib, "dbus_message_iter_get_arg_type")
        && load_sym((void **)&api->iter_get_basic, lib, "dbus_message_iter_get_basic")
        && load_sym((void **)&api->iter_next, lib, "dbus_message_iter_next")
        && load_sym((void **)&api->iter_recurse, lib, "dbus_message_iter_recurse")
        && load_sym((void **)&api->message_type, lib, "dbus_message_get_type")
        && load_sym((void **)&api->message_member, lib, "dbus_message_get_member")
        && load_sym((void **)&api->message_interface, lib, "dbus_message_get_interface")
        && load_sym((void **)&api->message_path, lib, "dbus_message_get_path")
        && load_sym((void **)&api->message_sender, lib, "dbus_message_get_sender")
        && load_sym((void **)&api->new_method_return, lib, "dbus_message_new_method_return")
        && load_sym((void **)&api->new_signal, lib, "dbus_message_new_signal")
        && load_sym((void **)&api->new_error, lib, "dbus_message_new_error")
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

static long long monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000ll + (long long)ts.tv_nsec / 1000000ll;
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

typedef struct {
    bool token;
    bool multiple;
    bool modal;
    bool filters;
    int filter_groups;
    bool png_glob;
    bool jpg_glob;
    bool jpeg_glob;
    bool png_mime;
    bool jpeg_mime;
    bool wav_glob;
    bool mp3_glob;
    bool bad_pair;
} OpenChecks;

static void note_filter_pair(OpenChecks *checks, uint32_t kind, const char *pattern) {
    if (!pattern) {
        checks->bad_pair = true;
        return;
    }
    if (kind == 0u && strcmp(pattern, "*.[pP][nN][gG]") == 0) {
        checks->png_glob = true;
    } else if (kind == 0u && strcmp(pattern, "*.[jJ][pP][gG]") == 0) {
        checks->jpg_glob = true;
    } else if (kind == 0u && strcmp(pattern, "*.[jJ][pP][eE][gG]") == 0) {
        checks->jpeg_glob = true;
    } else if (kind == 1u && strcmp(pattern, "image/png") == 0) {
        checks->png_mime = true;
    } else if (kind == 1u && strcmp(pattern, "image/jpeg") == 0) {
        checks->jpeg_mime = true;
    } else if (kind == 0u && strcmp(pattern, "*.[wW][aA][vV]") == 0) {
        checks->wav_glob = true;
    } else if (kind == 0u && strcmp(pattern, "*.[mM][pP]3") == 0) {
        checks->mp3_glob = true;
    } else {
        checks->bad_pair = true;
    }
}

static bool parse_filters(TApi *api, TDBusIter *variant, OpenChecks *checks) {
    if (api->iter_arg_type(variant) != 'a') {
        return false;
    }
    TDBusIter filters;
    api->iter_recurse(variant, &filters);
    while (api->iter_arg_type(&filters) == 'r') {
        TDBusIter group;
        api->iter_recurse(&filters, &group);
        if (api->iter_arg_type(&group) != 's') {
            return false;
        }
        const char *name = NULL;
        api->iter_get_basic(&group, &name);
        if (!name) {
            return false;
        }
        if (api->iter_next(&group) == 0 || api->iter_arg_type(&group) != 'a') {
            return false;
        }
        TDBusIter pairs;
        api->iter_recurse(&group, &pairs);
        while (api->iter_arg_type(&pairs) == 'r') {
            TDBusIter pair;
            api->iter_recurse(&pairs, &pair);
            if (api->iter_arg_type(&pair) != 'u') {
                return false;
            }
            uint32_t kind = 0;
            api->iter_get_basic(&pair, &kind);
            if (api->iter_next(&pair) == 0 || api->iter_arg_type(&pair) != 's') {
                return false;
            }
            const char *pattern = NULL;
            api->iter_get_basic(&pair, &pattern);
            note_filter_pair(checks, kind, pattern);
            if (api->iter_next(&pairs) == 0) {
                break;
            }
        }
        checks->filter_groups++;
        if (api->iter_next(&filters) == 0) {
            break;
        }
    }
    return true;
}

static bool validate_openfile(TApi *api, void *message, char *handle_token, size_t token_cap, bool sound) {
    TDBusIter iter;
    if (api->iter_init(message, &iter) == 0) {
        return false;
    }
    if (api->iter_arg_type(&iter) != 's') {
        return false;
    }
    const char *parent = NULL;
    api->iter_get_basic(&iter, &parent);
    if (!parent) {
        return false;
    }
    if (api->iter_next(&iter) == 0 || api->iter_arg_type(&iter) != 's') {
        return false;
    }
    const char *title = NULL;
    api->iter_get_basic(&iter, &title);
    const char *expected_title = sound ? "Choose a sound" : "Choose an image";
    if (!title || strcmp(title, expected_title) != 0) {
        fprintf(stderr, "fake: bad title [%s]\n", title ? title : "(null)");
        return false;
    }
    if (api->iter_next(&iter) == 0 || api->iter_arg_type(&iter) != 'a') {
        return false;
    }
    TDBusIter options;
    api->iter_recurse(&iter, &options);
    OpenChecks checks;
    memset(&checks, 0, sizeof(checks));
    bool bad = false;
    while (api->iter_arg_type(&options) == 'e') {
        TDBusIter entry;
        api->iter_recurse(&options, &entry);
        if (api->iter_arg_type(&entry) != 's') {
            bad = true;
            break;
        }
        const char *key = NULL;
        api->iter_get_basic(&entry, &key);
        if (!key || api->iter_next(&entry) == 0 || api->iter_arg_type(&entry) != 'v') {
            bad = true;
            break;
        }
        TDBusIter variant;
        api->iter_recurse(&entry, &variant);
        if (strcmp(key, "handle_token") == 0) {
            if (api->iter_arg_type(&variant) != 's') {
                bad = true;
                break;
            }
            const char *value = NULL;
            api->iter_get_basic(&variant, &value);
            if (!value || strlen(value) >= token_cap) {
                bad = true;
                break;
            }
            memcpy(handle_token, value, strlen(value) + 1u);
            checks.token = true;
        } else if (strcmp(key, "multiple") == 0) {
            if (api->iter_arg_type(&variant) != 'b') {
                bad = true;
                break;
            }
            uint32_t value = 1;
            api->iter_get_basic(&variant, &value);
            if (value != 0u) {
                bad = true;
                break;
            }
            checks.multiple = true;
        } else if (strcmp(key, "modal") == 0) {
            if (api->iter_arg_type(&variant) != 'b') {
                bad = true;
                break;
            }
            uint32_t value = 0;
            api->iter_get_basic(&variant, &value);
            if (value == 0u) {
                bad = true;
                break;
            }
            checks.modal = true;
        } else if (strcmp(key, "filters") == 0) {
            if (!parse_filters(api, &variant, &checks)) {
                bad = true;
                break;
            }
            checks.filters = true;
        }
        if (api->iter_next(&options) == 0) {
            break;
        }
    }
    bool bad_filters = sound
        ? checks.filter_groups != 1 || checks.bad_pair || !checks.wav_glob || !checks.mp3_glob
            || checks.png_glob || checks.jpg_glob || checks.jpeg_glob
            || checks.png_mime || checks.jpeg_mime
        : checks.filter_groups != 3 || checks.bad_pair || checks.wav_glob || checks.mp3_glob
            || !checks.png_glob || !checks.jpg_glob || !checks.jpeg_glob
            || !checks.png_mime || !checks.jpeg_mime;
    if (bad || !checks.token || !checks.multiple || !checks.modal || !checks.filters || bad_filters) {
        fprintf(stderr, "fake: bad OpenFile options token=%d multiple=%d modal=%d filters=%d groups=%d\n",
            checks.token, checks.multiple, checks.modal, checks.filters, checks.filter_groups);
        return false;
    }
    if (strncmp(handle_token, "hearth_", 7) != 0) {
        return false;
    }
    const char *p = handle_token + 7;
    bool digits = false;
    while (*p >= '0' && *p <= '9') {
        digits = true;
        p++;
    }
    if (!digits || *p != '_' || (strcmp(p + 1, "42") != 0 && strcmp(p + 1, "43") != 0)) {
        fprintf(stderr, "fake: bad handle_token [%s]\n", handle_token);
        return false;
    }
    return true;
}

static bool send_handle_reply(TApi *api, void *conn, void *call, const char *handle) {
    void *reply = api->new_method_return(call);
    if (!reply) {
        return false;
    }
    TDBusIter iter;
    api->iter_init_append(reply, &iter);
    const char *arg = handle;
    bool ok = api->iter_append(&iter, 'o', &arg) != 0;
    uint32_t serial = 0;
    if (ok) {
        ok = api->send(conn, reply, &serial) != 0;
    }
    api->message_unref(reply);
    if (ok) {
        api->flush(conn);
    }
    return ok;
}

static bool send_response(
    TApi *api,
    void *conn,
    const char *handle,
    uint32_t response,
    const char *uri,
    int result_kind
) {
    void *signal = api->new_signal(handle, TEST_REQUEST_IFACE, "Response");
    if (!signal) {
        return false;
    }
    TDBusIter iter;
    api->iter_init_append(signal, &iter);
    bool ok = api->iter_append(&iter, 'u', &response) != 0;
    TDBusIter results;
    if (ok) {
        ok = api->iter_open_container(&iter, 'a', "{sv}", &results) != 0;
    }
    if (ok && result_kind != 0) {
        TDBusIter entry;
        ok = api->iter_open_container(&results, 'e', NULL, &entry) != 0;
        const char *key = result_kind == 3 ? "other" : "uris";
        if (ok) {
            ok = api->iter_append(&entry, 's', &key) != 0;
        }
        TDBusIter variant;
        const char *signature = result_kind == 3 ? "s" : "as";
        if (ok) {
            ok = api->iter_open_container(&entry, 'v', signature, &variant) != 0;
        }
        if (ok && result_kind == 3) {
            const char *value = "x";
            ok = api->iter_append(&variant, 's', &value) != 0
                && api->iter_close_container(&entry, &variant) != 0;
        } else if (ok) {
            TDBusIter uris;
            ok = api->iter_open_container(&variant, 'a', "s", &uris) != 0;
            if (ok && result_kind == 1 && uri) {
                const char *value = uri;
                ok = api->iter_append(&uris, 's', &value) != 0;
            }
            if (ok) {
                ok = api->iter_close_container(&variant, &uris) != 0;
            }
            if (ok) {
                ok = api->iter_close_container(&entry, &variant) != 0;
            }
        }
        if (ok) {
            ok = api->iter_close_container(&results, &entry) != 0;
        }
    }
    if (ok) {
        ok = api->iter_close_container(&iter, &results) != 0;
    }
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

static bool send_no_chooser(TApi *api, void *conn, void *call) {
    void *reply = api->new_error(call, "org.freedesktop.DBus.Error.UnknownMethod", "No such interface");
    if (!reply) {
        return false;
    }
    uint32_t serial = 0;
    bool ok = api->send(conn, reply, &serial) != 0;
    api->message_unref(reply);
    api->flush(conn);
    return ok;
}

static bool make_portal_handle(const char *sender, const char *token, char *out, size_t cap) {
    if (!sender || sender[0] != ':') {
        return false;
    }
    char safe[128];
    size_t used = 0;
    for (const char *p = sender + 1; *p; p++) {
        char c = *p == '.' ? '_' : *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
        if (used + 1u >= sizeof(safe)) {
            return false;
        }
        safe[used++] = c;
    }
    safe[used] = '\0';
    int written = snprintf(out, cap, "/org/freedesktop/portal/desktop/request/%s/%s", safe, token);
    return written > 0 && (size_t)written < cap;
}

static int run_fake(const char *scenario) {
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
    int owned = api.request_name(conn, TEST_SERVICE, 0u, &err);
    if (owned != 1) {
        clear_err(&api, &err);
        fprintf(stderr, "fake: name owner failed %d\n", owned);
        return 2;
    }
    void *spoof = NULL;
    if (strcmp(scenario, "spoof") == 0) {
        setup_err(&api, &err);
        spoof = api.bus_get(0, &err);
        if (!spoof || api.error_is_set(&err) != 0) {
            clear_err(&api, &err);
            fprintf(stderr, "fake: spoof connect failed\n");
            return 2;
        }
        api.exit_on_disconnect(spoof, 0);
    }
    bool sound = strcmp(scenario, "sound") == 0;
    bool stall_open = strcmp(scenario, "stall-openfile") == 0 || strcmp(scenario, "open-timeout") == 0;
    bool stall_response = strcmp(scenario, "stall-response") == 0;
    bool cancel_active = strcmp(scenario, "cancel") == 0;
    bool reopen = strcmp(scenario, "reopen") == 0;
    bool done = false;
    int result = 0;
    char active_handle[512];
    active_handle[0] = '\0';
    int loops = 0;
    while (!done && loops < 400) {
        loops++;
        if (api.read_write(conn, 50) == 0) {
            break;
        }
        for (;;) {
            void *message = api.pop_message(conn);
            if (!message) {
                break;
            }
            int type = api.message_type(message);
            const char *member = api.message_member(message);
            const char *iface = api.message_interface(message);
            const char *path = api.message_path(message);
            if (type == 1 && member && iface && path) {
                if (strcmp(member, "OpenFile") == 0 && strcmp(iface, TEST_IFACE) == 0
                    && strcmp(path, TEST_PATH) == 0) {
                    char token[128];
                    token[0] = '\0';
                    if (!validate_openfile(&api, message, token, sizeof(token), sound)) {
                        result = 1;
                        done = true;
                        api.message_unref(message);
                        break;
                    }
                    const char *sender = api.message_sender(message);
                    if (!sender || !make_portal_handle(sender, token, active_handle, sizeof(active_handle))) {
                        fprintf(stderr, "fake: bad sender or handle\n");
                        result = 1;
                        done = true;
                        api.message_unref(message);
                        break;
                    }
                    if (stall_open) {
                        api.message_unref(message);
                        continue;
                    }
                    if (strcmp(scenario, "no-chooser") == 0) {
                        result = send_no_chooser(&api, conn, message) ? 0 : 1;
                        api.message_unref(message);
                        sleep_ms(40);
                        done = true;
                        break;
                    }
                    if (strcmp(scenario, "early-response") == 0
                        && !send_response(&api, conn, active_handle, 0, "file:///tmp/early.png", 1)) {
                        result = 1;
                    }
                    if (strcmp(scenario, "slow-open") == 0) {
                        sleep_ms(1400);
                    }
                    if (strcmp(scenario, "other-handle") == 0) {
                        snprintf(active_handle, sizeof(active_handle), "%s/other", TEST_PATH);
                    }
                    if (!send_handle_reply(&api, conn, message, active_handle)) {
                        api.message_unref(message);
                        result = 1;
                        done = true;
                        break;
                    }
                    api.message_unref(message);
                    if (cancel_active) {
                        continue;
                    }
                    if (stall_response || (reopen && strcmp(strrchr(token, '_'), "_42") == 0)) {
                        continue;
                    }
                    if (strcmp(scenario, "early-response") == 0 || strcmp(scenario, "vanish") == 0) {
                        sleep_ms(40);
                        done = true;
                        break;
                    }
                    sleep_ms(strcmp(scenario, "ok") == 0 ? 400 : 20);
                    if (strcmp(scenario, "response1") == 0 || strcmp(scenario, "response2") == 0) {
                        uint32_t response = strcmp(scenario, "response1") == 0 ? 1u : 2u;
                        if (!send_response(&api, conn, active_handle, response, NULL, 0)) {
                            result = 1;
                        }
                    } else if (strcmp(scenario, "bad-empty") == 0) {
                        if (!send_response(&api, conn, active_handle, 0, NULL, 0)) {
                            result = 1;
                        }
                    } else if (strcmp(scenario, "bad-empty-uris") == 0) {
                        if (!send_response(&api, conn, active_handle, 0, NULL, 2)) {
                            result = 1;
                        }
                    } else if (strcmp(scenario, "bad-other") == 0) {
                        if (!send_response(&api, conn, active_handle, 0, NULL, 3)) {
                            result = 1;
                        }
                    } else if (strcmp(scenario, "spoof") == 0) {
                        if (!send_response(&api, spoof, active_handle, 0, "file:///tmp/spoof.png", 1)
                            || !send_response(&api, conn, "/org/freedesktop/portal/desktop/request/wrong/path", 0, "file:///tmp/wrong.png", 1)) {
                            result = 1;
                        }
                        sleep_ms(40);
                        if (!send_response(&api, conn, active_handle, 0, "file:///tmp/real.png", 1)) {
                            result = 1;
                        }
                    } else if (strcmp(scenario, "bad-long") == 0) {
                        size_t len = 131200u;
                        char *long_uri = malloc(len + 16u);
                        if (!long_uri) {
                            result = 1;
                        } else {
                            memcpy(long_uri, "file:///", 8);
                            memset(long_uri + 8, 'a', len);
                            long_uri[8 + len] = '\0';
                            if (!send_response(&api, conn, active_handle, 0, long_uri, 1)) {
                                result = 1;
                            }
                            free(long_uri);
                        }
                    } else {
                        const char *uri = "file:///tmp/My%20Shot%20%C3%A9.png";
                        if (strcmp(scenario, "localhost") == 0) {
                            uri = "file://localhost/tmp/a%20b.png";
                        } else if (strcmp(scenario, "bad-https") == 0) {
                            uri = "https://example.com/x.png";
                        } else if (strcmp(scenario, "bad-host") == 0) {
                            uri = "file://remote/tmp/x.png";
                        } else if (strcmp(scenario, "bad-percent") == 0) {
                            uri = "file:///tmp/a%2.png";
                        } else if (strcmp(scenario, "bad-nul") == 0) {
                            uri = "file:///tmp/a%00b.png";
                        } else if (sound) {
                            uri = "file:///tmp/My%20Sound%20%C3%A9.mp3";
                        }
                        if (!send_response(&api, conn, active_handle, 0, uri, 1)) {
                            result = 1;
                        }
                    }
                    sleep_ms(40);
                    done = true;
                    break;
                } else if (strcmp(member, "Close") == 0 && strcmp(iface, TEST_REQUEST_IFACE) == 0) {
                    if (cancel_active && active_handle[0] != '\0' && strcmp(path, active_handle) == 0) {
                        done = true;
                    }
                    api.message_unref(message);
                    break;
                }
            }
            api.message_unref(message);
        }
        if (cancel_active && done) {
            break;
        }
        if (stall_open || stall_response) {
            sleep_ms(20);
        }
    }
    if (cancel_active && !done) {
        fprintf(stderr, "fake: no Close received\n");
        result = 1;
    }
    if (reopen && !done) {
        fprintf(stderr, "fake: second request missing\n");
        result = 1;
    }
    if (stall_open || stall_response) {
        result = 0;
    }
    api.flush(conn);
    if (spoof) {
        api.close_connection(spoof);
        api.unref_connection(spoof);
    }
    api.close_connection(conn);
    api.unref_connection(conn);
    return result;
}

typedef struct {
    bool ok;
    unsigned status;
    char path[512];
} PickOutcome;

static bool take_one(uint64_t token, PickOutcome *out) {
    uint64_t raw = 0;
    while (hearth_picker_take(&raw, 1) == 1) {
        uint64_t got_token = raw & TEST_TOKEN_MASK;
        if (got_token != token) {
            continue;
        }
        out->ok = true;
        out->status = (unsigned)(raw >> 61);
        out->path[0] = '\0';
        if (out->status == TEST_STATUS_PICKED) {
            uint64_t len = hearth_picker_result_len(token);
            if (len == 0 || len >= sizeof(out->path)) {
                hearth_picker_result_free(token);
                out->status = TEST_STATUS_FAILED;
                return true;
            }
            uint64_t copied = hearth_picker_result_copy(token, (uint8_t *)out->path, sizeof(out->path) - 1u);
            hearth_picker_result_free(token);
            if (copied != len) {
                out->status = TEST_STATUS_FAILED;
                return true;
            }
            out->path[copied] = '\0';
        }
        return true;
    }
    return false;
}

static bool wait_event(uint64_t token, int timeout_ms, PickOutcome *out) {
    int waited = 0;
    while (waited < timeout_ms) {
        if (take_one(token, out)) {
            return true;
        }
        sleep_ms(10);
        waited += 10;
    }
    return false;
}

static int open_picker(uint64_t *open_ms, bool sound) {
    long long before = monotonic_ms();
    const char *title = sound ? "Choose a sound" : "Choose an image";
    uint64_t opened = hearth_picker_open(TEST_TOKEN, 0u, (const uint8_t *)title, strlen(title), sound ? 1u : 0u);
    long long after = monotonic_ms();
    if (open_ms) {
        *open_ms = opened ? (uint64_t)(after - before) : 0u;
    }
    return opened ? 0 : 1;
}

static int client_normal(const char *scenario) {
    if (hearth_picker_start() < 0) {
        fprintf(stderr, "client %s: start failed\n", scenario);
        return 1;
    }
    uint64_t open_ms = 0;
    if (open_picker(&open_ms, strcmp(scenario, "sound") == 0) != 0) {
        fprintf(stderr, "client %s: open failed\n", scenario);
        hearth_picker_stop();
        return 1;
    }
    if (strcmp(scenario, "ok") == 0) {
        if (open_ms >= 200u) {
            fprintf(stderr, "client ok: open blocked %llu ms\n", (unsigned long long)open_ms);
            hearth_picker_stop();
            return 1;
        }
        PickOutcome early;
        memset(&early, 0, sizeof(early));
        if (take_one(TEST_TOKEN, &early)) {
            fprintf(stderr, "client ok: response arrived before delay\n");
            hearth_picker_stop();
            return 1;
        }
    }
    uint64_t wanted = TEST_TOKEN;
    if (strcmp(scenario, "reopen") == 0) {
        const char *title = "Choose an image";
        sleep_ms(200);
        hearth_picker_cancel(TEST_TOKEN);
        PickOutcome cancelled;
        memset(&cancelled, 0, sizeof(cancelled));
        wanted = TEST_TOKEN + 1u;
        if (!hearth_picker_open(wanted, 0u, (const uint8_t *)title, strlen(title), 0u)
            || !wait_event(TEST_TOKEN, 2000, &cancelled) || cancelled.status != TEST_STATUS_CANCELLED) {
            fprintf(stderr, "client reopen: first request not cancelled\n");
            hearth_picker_stop();
            return 1;
        }
    }
    int expected = TEST_STATUS_PICKED;
    const char *expected_path = NULL;
    if (strcmp(scenario, "early-response") == 0) {
        expected_path = "/tmp/early.png";
    } else if (strcmp(scenario, "ok") == 0 || strcmp(scenario, "slow-open") == 0
        || strcmp(scenario, "other-handle") == 0 || strcmp(scenario, "activated") == 0
        || strcmp(scenario, "reopen") == 0) {
        expected_path = "/tmp/My Shot \xC3\xA9.png";
    } else if (strcmp(scenario, "localhost") == 0) {
        expected_path = "/tmp/a b.png";
    } else if (strcmp(scenario, "spoof") == 0) {
        expected_path = "/tmp/real.png";
    } else if (strcmp(scenario, "sound") == 0) {
        expected_path = "/tmp/My Sound \xC3\xA9.mp3";
    } else if (strcmp(scenario, "response1") == 0 || strcmp(scenario, "cancel") == 0) {
        expected = TEST_STATUS_CANCELLED;
    } else if (strcmp(scenario, "response2") == 0 || strcmp(scenario, "no-chooser") == 0
        || strcmp(scenario, "open-timeout") == 0) {
        expected = TEST_STATUS_UNAVAILABLE;
    } else {
        expected = TEST_STATUS_FAILED;
    }
    if (strcmp(scenario, "cancel") == 0) {
        sleep_ms(300);
        hearth_picker_cancel(TEST_TOKEN);
    }
    PickOutcome out;
    memset(&out, 0, sizeof(out));
    if (!wait_event(wanted, 6000, &out)) {
        fprintf(stderr, "client %s: no event\n", scenario);
        hearth_picker_stop();
        return 1;
    }
    if ((int)out.status != expected) {
        fprintf(stderr, "client %s: status %u expected %d\n", scenario, out.status, expected);
        hearth_picker_stop();
        return 1;
    }
    if (expected_path && strcmp(out.path, expected_path) != 0) {
        fprintf(stderr, "client %s: path [%s] expected [%s]\n", scenario, out.path, expected_path);
        hearth_picker_stop();
        return 1;
    }
    if (strcmp(scenario, "cancel") == 0 || strcmp(scenario, "spoof") == 0) {
        sleep_ms(250);
        PickOutcome extra;
        memset(&extra, 0, sizeof(extra));
        if (take_one(TEST_TOKEN, &extra)) {
            fprintf(stderr, "client %s: unexpected second event\n", scenario);
            hearth_picker_stop();
            return 1;
        }
    }
    hearth_picker_stop();
    return 0;
}

static int client_no_service(void) {
    if (hearth_picker_start() < 0) {
        fprintf(stderr, "client no-service: start failed\n");
        return 1;
    }
    if (open_picker(NULL, false) != 0) {
        fprintf(stderr, "client no-service: open failed\n");
        hearth_picker_stop();
        return 1;
    }
    PickOutcome out;
    memset(&out, 0, sizeof(out));
    int rc = 0;
    if (!wait_event(TEST_TOKEN, 3000, &out) || out.status != TEST_STATUS_UNAVAILABLE) {
        fprintf(stderr, "client no-service: missing Unavailable\n");
        rc = 1;
    }
    hearth_picker_stop();
    return rc;
}

static int client_stall(const char *scenario) {
    if (hearth_picker_start() < 0) {
        fprintf(stderr, "client %s: start failed\n", scenario);
        return 1;
    }
    if (open_picker(NULL, false) != 0) {
        fprintf(stderr, "client %s: open failed\n", scenario);
        hearth_picker_stop();
        return 1;
    }
    sleep_ms(strcmp(scenario, "stall-openfile") == 0 ? 150 : 250);
    long long started = monotonic_ms();
    hearth_picker_stop();
    long long elapsed = monotonic_ms() - started;
    hearth_picker_stop();
    if (elapsed >= 500) {
        fprintf(stderr, "client %s: stop took %lld ms\n", scenario, elapsed);
        return 1;
    }
    printf("STALL_%s_OK %lld\n", strcmp(scenario, "stall-openfile") == 0 ? "OPEN" : "RESPONSE", elapsed);
    fflush(stdout);
    return 0;
}

static int run_client(const char *scenario) {
    if (strcmp(scenario, "stall-openfile") == 0 || strcmp(scenario, "stall-response") == 0) {
        return client_stall(scenario);
    }
    return client_normal(scenario);
}

static pid_t spawn_fake(const char *self, const char *scenario) {
    pid_t pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        char *const args[4] = { (char *)self, (char *)"fake", (char *)scenario, NULL };
        execv(self, args);
        _exit(127);
    }
    sleep_ms(180);
    return pid;
}

static int run_pair(const char *self, const char *scenario, bool stalled) {
    pid_t pid = spawn_fake(self, scenario);
    if (pid < 0) {
        fprintf(stderr, "parent: fork fake %s failed\n", scenario);
        return 1;
    }
    int rc = run_client(scenario);
    if (stalled) {
        kill(pid, SIGTERM);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        fprintf(stderr, "parent: wait fake %s failed\n", scenario);
        return 1;
    }
    if (!stalled && (!WIFEXITED(status) || WEXITSTATUS(status) != 0)) {
        fprintf(stderr, "parent: fake %s failed with status %d\n", scenario, status);
        return 1;
    }
    if (rc != 0) {
        return 1;
    }
    printf("%s_OK\n", scenario);
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "fake") == 0) {
        return run_fake(argv[2]);
    }
    if (argc >= 2 && strcmp(argv[1], "activated") == 0) {
        if (client_normal("activated") != 0) {
            return 1;
        }
        printf("activated_OK\n");
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "all") == 0) {
        if (client_no_service() != 0) {
            return 1;
        }
        printf("no-service_OK\n");
        fflush(stdout);
        const char *normal[] = {
            "ok",
            "sound",
            "localhost",
            "response1",
            "response2",
            "bad-empty",
            "bad-empty-uris",
            "bad-other",
            "bad-https",
            "bad-host",
            "bad-percent",
            "bad-nul",
            "bad-long",
            "spoof",
            "cancel",
            "reopen",
            "no-chooser",
            "early-response",
            "slow-open",
            "other-handle",
            "vanish"
        };
        for (unsigned int i = 0; i < sizeof(normal) / sizeof(normal[0]); i++) {
            if (run_pair(argv[0], normal[i], false) != 0) {
                return 1;
            }
        }
        if (run_pair(argv[0], "open-timeout", true) != 0) {
            return 1;
        }
        if (run_pair(argv[0], "stall-openfile", true) != 0) {
            return 1;
        }
        if (run_pair(argv[0], "stall-response", true) != 0) {
            return 1;
        }
        printf("ALL_OK\n");
        return 0;
    }
    fprintf(stderr, "usage: picker_linux_test all | activated\n");
    return 2;
}
