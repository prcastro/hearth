#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>

#define BUS_NAME "org.freedesktop.portal.Desktop"
#define BUS_PATH "/org/freedesktop/portal/desktop"
#define CAST "org.freedesktop.portal.ScreenCast"
#define REQUEST "org.freedesktop.portal.Request"
#define SESSION "org.freedesktop.portal.Session"
#define MONITOR_OR_WINDOW 3u
#define MAX_DIMENSION 16384u
#define MAX_FRAME_BYTES (256ull * 1024ull * 1024ull)
#define REPLY_MS 5000u
#define REPEAT_MS 1000u
#define STALL_LIMIT_MS 5000u

typedef struct DBusConnection DBusConnection;
typedef struct DBusMessage DBusMessage;
typedef struct {
    void *opaque[16];
} DBusMessageIter;

enum { SESSION_BUS = 0 };
enum { METHOD_RETURN = 2, METHOD_ERROR = 3, SIGNAL = 4 };

#define DBUS_FUNCTIONS(X) \
    X(uint32_t, dbus_threads_init_default, (void)) \
    X(DBusConnection *, dbus_bus_get_private, (int, void *)) \
    X(const char *, dbus_bus_get_unique_name, (DBusConnection *)) \
    X(void, dbus_bus_add_match, (DBusConnection *, const char *, void *)) \
    X(void, dbus_connection_set_exit_on_disconnect, (DBusConnection *, uint32_t)) \
    X(uint32_t, dbus_connection_get_unix_fd, (DBusConnection *, int *)) \
    X(uint32_t, dbus_connection_read_write, (DBusConnection *, int)) \
    X(DBusMessage *, dbus_connection_pop_message, (DBusConnection *)) \
    X(uint32_t, dbus_connection_send, (DBusConnection *, DBusMessage *, uint32_t *)) \
    X(void, dbus_connection_flush, (DBusConnection *)) \
    X(void, dbus_connection_close, (DBusConnection *)) \
    X(void, dbus_connection_unref, (DBusConnection *)) \
    X(DBusMessage *, dbus_message_new_method_call, (const char *, const char *, const char *, const char *)) \
    X(void, dbus_message_unref, (DBusMessage *)) \
    X(int, dbus_message_get_type, (DBusMessage *)) \
    X(uint32_t, dbus_message_get_reply_serial, (DBusMessage *)) \
    X(const char *, dbus_message_get_path, (DBusMessage *)) \
    X(const char *, dbus_message_get_sender, (DBusMessage *)) \
    X(uint32_t, dbus_message_is_signal, (DBusMessage *, const char *, const char *)) \
    X(uint32_t, dbus_message_iter_init, (DBusMessage *, DBusMessageIter *)) \
    X(void, dbus_message_iter_init_append, (DBusMessage *, DBusMessageIter *)) \
    X(uint32_t, dbus_message_iter_append_basic, (DBusMessageIter *, int, const void *)) \
    X(uint32_t, dbus_message_iter_open_container, (DBusMessageIter *, int, const char *, DBusMessageIter *)) \
    X(uint32_t, dbus_message_iter_close_container, (DBusMessageIter *, DBusMessageIter *)) \
    X(int, dbus_message_iter_get_arg_type, (DBusMessageIter *)) \
    X(void, dbus_message_iter_get_basic, (DBusMessageIter *, void *)) \
    X(uint32_t, dbus_message_iter_next, (DBusMessageIter *)) \
    X(void, dbus_message_iter_recurse, (DBusMessageIter *, DBusMessageIter *))

#define PIPEWIRE_FUNCTIONS(X) \
    X(pw_init) \
    X(pw_thread_loop_new) \
    X(pw_thread_loop_get_loop) \
    X(pw_thread_loop_start) \
    X(pw_thread_loop_stop) \
    X(pw_thread_loop_destroy) \
    X(pw_context_new) \
    X(pw_context_connect_fd) \
    X(pw_context_destroy) \
    X(pw_core_disconnect) \
    X(pw_properties_new) \
    X(pw_properties_set) \
    X(pw_stream_new) \
    X(pw_stream_add_listener) \
    X(pw_stream_connect) \
    X(pw_stream_dequeue_buffer) \
    X(pw_stream_queue_buffer) \
    X(pw_stream_destroy)

static struct {
#define DECLARE(result, name, parameters) result (*name) parameters;
    DBUS_FUNCTIONS(DECLARE)
#undef DECLARE
} bus;

static struct {
#define DECLARE(name) __typeof__(name) *name;
    PIPEWIRE_FUNCTIONS(DECLARE)
#undef DECLARE
} pw;

typedef struct {
    uint32_t red, green, blue;
} ColorMasks;

typedef struct {
    pthread_t thread;
    int stop;
    atomic_bool ended;
    char token[48];
    char session[256];
    char owner[256];
    DBusConnection *connection;

    struct pw_thread_loop *loop;
    struct pw_context *context;
    struct pw_core *core;
    struct pw_stream *stream;
    struct spa_hook core_listener, stream_listener;

    pthread_mutex_t frame_lock;
    struct spa_video_info_raw format;
    struct pw_buffer *held;
    bool fresh, started;
    uint64_t repeat_at, stalled_at;
} Portal;

typedef struct {
    void *base;
    size_t size;
    const uint8_t *pixels;
} Mapping;

typedef struct {
    uint32_t node;
    uint64_t serial;
} StreamTarget;

void hearth_screen_fit(const uint8_t *data, uint32_t width, uint32_t height, uint32_t stride,
                       uint32_t red, uint32_t green, uint32_t blue, uint8_t *rgba);

static bool libraries_ready;

static void load_libraries(void)
{
    void *dbus = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    void *pipewire = dlopen("libpipewire-0.3.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!dbus || !pipewire) return;
#define LOAD(result, name, parameters) \
    if (!(bus.name = (__typeof__(bus.name))dlsym(dbus, #name))) return;
    DBUS_FUNCTIONS(LOAD)
#undef LOAD
#define LOAD(name) \
    if (!(pw.name = (__typeof__(pw.name))dlsym(pipewire, #name))) return;
    PIPEWIRE_FUNCTIONS(LOAD)
#undef LOAD
    if (!bus.dbus_threads_init_default()) return;
    pw.pw_init(NULL, NULL);
    libraries_ready = true;
}

static uint64_t monotonic_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

static bool color_masks(enum spa_video_format format, ColorMasks *masks)
{
    switch (format) {
        case SPA_VIDEO_FORMAT_BGRx:
        case SPA_VIDEO_FORMAT_BGRA:
            *masks = (ColorMasks){0x00ff0000, 0x0000ff00, 0x000000ff};
            return true;
        case SPA_VIDEO_FORMAT_RGBx:
        case SPA_VIDEO_FORMAT_RGBA:
            *masks = (ColorMasks){0x000000ff, 0x0000ff00, 0x00ff0000};
            return true;
        case SPA_VIDEO_FORMAT_xRGB:
        case SPA_VIDEO_FORMAT_ARGB:
            *masks = (ColorMasks){0x0000ff00, 0x00ff0000, 0xff000000};
            return true;
        case SPA_VIDEO_FORMAT_xBGR:
        case SPA_VIDEO_FORMAT_ABGR:
            *masks = (ColorMasks){0xff000000, 0x00ff0000, 0x0000ff00};
            return true;
        case SPA_VIDEO_FORMAT_xRGB_210LE:
        case SPA_VIDEO_FORMAT_ARGB_210LE:
            *masks = (ColorMasks){0x3ff00000, 0x000ffc00, 0x000003ff};
            return true;
        case SPA_VIDEO_FORMAT_xBGR_210LE:
        case SPA_VIDEO_FORMAT_ABGR_210LE:
            *masks = (ColorMasks){0x000003ff, 0x000ffc00, 0x3ff00000};
            return true;
        default:
            return false;
    }
}

static void on_core_error(void *data, uint32_t id, int sequence, int result, const char *message)
{
    (void)sequence;
    (void)result;
    (void)message;
    Portal *portal = data;
    if (id == PW_ID_CORE) atomic_store(&portal->ended, true);
}

static void on_state_changed(void *data, enum pw_stream_state old, enum pw_stream_state state, const char *error)
{
    (void)error;
    Portal *portal = data;
    if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) {
        atomic_store(&portal->ended, true);
    }
    pthread_mutex_lock(&portal->frame_lock);
    if (old == PW_STREAM_STATE_STREAMING) {
        portal->stalled_at = monotonic_ms();
    } else if (state == PW_STREAM_STATE_STREAMING && portal->started) {
        portal->stalled_at = 0;
    }
    pthread_mutex_unlock(&portal->frame_lock);
}

static void on_param_changed(void *data, uint32_t id, const struct spa_pod *param)
{
    Portal *portal = data;
    if (id != SPA_PARAM_Format || !param) return;
    struct spa_video_info_raw format = {0};
    uint32_t type = 0, subtype = 0;
    ColorMasks masks;
    if (spa_format_parse(param, &type, &subtype) < 0 || type != SPA_MEDIA_TYPE_video ||
        subtype != SPA_MEDIA_SUBTYPE_raw || spa_format_video_raw_parse(param, &format) < 0 ||
        !color_masks(format.format, &masks) || format.size.width == 0 || format.size.height == 0 ||
        format.size.width > MAX_DIMENSION || format.size.height > MAX_DIMENSION) {
        atomic_store(&portal->ended, true);
        return;
    }
    pthread_mutex_lock(&portal->frame_lock);
    portal->format = format;
    pthread_mutex_unlock(&portal->frame_lock);
}

static void on_add_buffer(void *data, struct pw_buffer *buffer)
{
    (void)data;
    Mapping *mapping = calloc(1, sizeof(*mapping));
    buffer->user_data = mapping;
    if (!mapping || buffer->buffer->n_datas == 0) return;
    struct spa_data *plane = &buffer->buffer->datas[0];
    if (plane->type == SPA_DATA_MemPtr) {
        mapping->pixels = plane->data;
        return;
    }
    struct stat file;
    uint64_t end = (uint64_t)plane->mapoffset + plane->maxsize;
    if (plane->type != SPA_DATA_MemFd || plane->maxsize == 0 || fstat((int)plane->fd, &file) ||
        file.st_size < 0 || end > (uint64_t)file.st_size) return;
    uint32_t start = plane->mapoffset % (uint32_t)sysconf(_SC_PAGESIZE);
    size_t size = (size_t)plane->maxsize + start;
    void *base = mmap(NULL, size, PROT_READ, MAP_SHARED, (int)plane->fd, plane->mapoffset - start);
    if (base == MAP_FAILED) return;
    *mapping = (Mapping){base, size, (const uint8_t *)base + start};
}

static bool buffer_has_picture(struct pw_buffer *buffer)
{
    struct spa_buffer *content = buffer->buffer;
    if (content->n_datas == 0) return false;
    struct spa_chunk *chunk = content->datas[0].chunk;
    if (chunk->size == 0 || (chunk->flags & SPA_CHUNK_FLAG_CORRUPTED)) return false;
    struct spa_meta_header *header = spa_buffer_find_meta_data(content, SPA_META_Header, sizeof(*header));
    return !header || !(header->flags & SPA_META_HEADER_FLAG_CORRUPTED);
}

static void on_process(void *data)
{
    Portal *portal = data;
    pthread_mutex_lock(&portal->frame_lock);
    struct pw_buffer *next;
    while ((next = pw.pw_stream_dequeue_buffer(portal->stream))) {
        Mapping *mapping = next->user_data;
        bool mapped = mapping && mapping->pixels;
        if (!mapped) atomic_store(&portal->ended, true);
        if (!mapped || !buffer_has_picture(next)) {
            pw.pw_stream_queue_buffer(portal->stream, next);
            continue;
        }
        if (portal->held) pw.pw_stream_queue_buffer(portal->stream, portal->held);
        portal->held = next;
        portal->fresh = true;
        portal->started = true;
        portal->stalled_at = 0;
    }
    pthread_mutex_unlock(&portal->frame_lock);
}

static void on_remove_buffer(void *data, struct pw_buffer *buffer)
{
    Portal *portal = data;
    pthread_mutex_lock(&portal->frame_lock);
    if (portal->held == buffer) {
        portal->held = NULL;
        portal->fresh = false;
    }
    Mapping *mapping = buffer->user_data;
    buffer->user_data = NULL;
    if (mapping && mapping->base) munmap(mapping->base, mapping->size);
    free(mapping);
    pthread_mutex_unlock(&portal->frame_lock);
}

static const struct pw_core_events core_events = {
    PW_VERSION_CORE_EVENTS,
    .error = on_core_error,
};

static const struct pw_stream_events stream_events = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_state_changed,
    .param_changed = on_param_changed,
    .process = on_process,
    .add_buffer = on_add_buffer,
    .remove_buffer = on_remove_buffer,
};

static const struct spa_pod *offered_format(struct spa_pod_builder *builder, bool limit_rate)
{
    struct spa_pod_frame object;
    spa_pod_builder_push_object(builder, &object, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
    spa_pod_builder_add(builder,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(13, SPA_VIDEO_FORMAT_BGRx,
            SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRA, SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_RGBA,
            SPA_VIDEO_FORMAT_xRGB, SPA_VIDEO_FORMAT_ARGB, SPA_VIDEO_FORMAT_xBGR, SPA_VIDEO_FORMAT_ABGR,
            SPA_VIDEO_FORMAT_xRGB_210LE, SPA_VIDEO_FORMAT_ARGB_210LE,
            SPA_VIDEO_FORMAT_xBGR_210LE, SPA_VIDEO_FORMAT_ABGR_210LE),
        SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&SPA_RECTANGLE(1920, 1080),
            &SPA_RECTANGLE(1, 1), &SPA_RECTANGLE(MAX_DIMENSION, MAX_DIMENSION)),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&SPA_FRACTION(0, 1),
            &SPA_FRACTION(0, 1), &SPA_FRACTION(1000, 1)),
        0);
    if (limit_rate) {
        spa_pod_builder_add(builder, SPA_FORMAT_VIDEO_maxFramerate,
            SPA_POD_CHOICE_RANGE_Fraction(&SPA_FRACTION(30, 1), &SPA_FRACTION(1, 1), &SPA_FRACTION(30, 1)), 0);
    }
    return spa_pod_builder_pop(builder, &object);
}

static bool connect_stream(Portal *portal, uint32_t node)
{
    uint8_t storage[4096];
    struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(storage, sizeof(storage));
    const struct spa_pod *params[6];
    uint32_t count = 0;
    params[count++] = offered_format(&builder, true);
    params[count++] = offered_format(&builder, false);
    params[count++] = spa_pod_builder_add_object(&builder, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
        SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr)));
    const struct { uint32_t type, size; } metadata[] = {
        {SPA_META_Header, sizeof(struct spa_meta_header)},
        {SPA_META_VideoCrop, sizeof(struct spa_meta_region)},
        {SPA_META_VideoTransform, sizeof(struct spa_meta_videotransform)},
    };
    for (size_t i = 0; i < SPA_N_ELEMENTS(metadata); i++) {
        params[count++] = spa_pod_builder_add_object(&builder, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
            SPA_PARAM_META_type, SPA_POD_Id(metadata[i].type),
            SPA_PARAM_META_size, SPA_POD_Int((int32_t)metadata[i].size));
    }
    enum pw_stream_flags flags = PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_DONT_RECONNECT;
    return pw.pw_stream_connect(portal->stream, PW_DIRECTION_INPUT, node, flags, params, count) >= 0;
}

static bool start_stream(Portal *portal, int remote, StreamTarget target)
{
    portal->loop = pw.pw_thread_loop_new("hearth-screen", NULL);
    if (portal->loop) {
        portal->context = pw.pw_context_new(pw.pw_thread_loop_get_loop(portal->loop), NULL, 0);
    }
    if (!portal->context) {
        close(remote);
        return false;
    }
    portal->core = pw.pw_context_connect_fd(portal->context, remote, NULL, 0);
    if (!portal->core) return false;
    pw_core_add_listener(portal->core, &portal->core_listener, &core_events, portal);

    struct pw_properties *properties = pw.pw_properties_new(PW_KEY_MEDIA_TYPE, "Video",
        PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen", "node.dont-fallback", "true", NULL);
    if (!properties) return false;
    uint32_t node = target.node;
    if (target.serial) {
        char serial[24];
        snprintf(serial, sizeof(serial), "%llu", (unsigned long long)target.serial);
        pw.pw_properties_set(properties, "target.object", serial);
        node = PW_ID_ANY;
    }
    portal->stream = pw.pw_stream_new(portal->core, "Hearth screen sharing", properties);
    if (!portal->stream) return false;
    pw.pw_stream_add_listener(portal->stream, &portal->stream_listener, &stream_events, portal);

    portal->stalled_at = monotonic_ms();
    return connect_stream(portal, node) && pw.pw_thread_loop_start(portal->loop) >= 0;
}

static void stop_stream(Portal *portal)
{
    if (portal->loop) pw.pw_thread_loop_stop(portal->loop);
    if (portal->stream) pw.pw_stream_destroy(portal->stream);
    if (portal->core) pw.pw_core_disconnect(portal->core);
    if (portal->context) pw.pw_context_destroy(portal->context);
    if (portal->loop) pw.pw_thread_loop_destroy(portal->loop);
}

static bool from_portal(Portal *portal, DBusMessage *message)
{
    const char *sender = bus.dbus_message_get_sender(message);
    return sender && portal->owner[0] && !strcmp(sender, portal->owner);
}

static DBusMessage *next_message(Portal *portal, uint64_t deadline)
{
    int fd;
    if (!bus.dbus_connection_get_unix_fd(portal->connection, &fd)) return NULL;
    while (!atomic_load(&portal->ended)) {
        uint32_t connected = bus.dbus_connection_read_write(portal->connection, 0);
        DBusMessage *message = bus.dbus_connection_pop_message(portal->connection);
        if (message) {
            const char *path = bus.dbus_message_get_path(message);
            if (!portal->session[0] || !path || strcmp(path, portal->session) ||
                !bus.dbus_message_is_signal(message, SESSION, "Closed") || !from_portal(portal, message)) return message;
            bus.dbus_message_unref(message);
            atomic_store(&portal->ended, true);
            return NULL;
        }
        if (!connected) {
            atomic_store(&portal->ended, true);
            return NULL;
        }
        uint64_t now = monotonic_ms();
        if (now >= deadline) return NULL;
        uint64_t wait = deadline - now < 250 ? deadline - now : 250;
        struct pollfd ready[] = {{.fd = fd, .events = POLLIN}, {.fd = portal->stop, .events = POLLIN}};
        poll(ready, 2, (int)wait);
        if (ready[1].revents) atomic_store(&portal->ended, true);
    }
    return NULL;
}

static DBusMessage *new_call(const char *method, DBusMessageIter *arguments)
{
    DBusMessage *call = bus.dbus_message_new_method_call(BUS_NAME, BUS_PATH, CAST, method);
    if (call) bus.dbus_message_iter_init_append(call, arguments);
    return call;
}

static void append_option(DBusMessageIter *options, const char *key, int type, const void *value)
{
    DBusMessageIter entry, variant;
    char signature[] = {(char)type, 0};
    bus.dbus_message_iter_open_container(options, 'e', NULL, &entry);
    bus.dbus_message_iter_append_basic(&entry, 's', &key);
    bus.dbus_message_iter_open_container(&entry, 'v', signature, &variant);
    bus.dbus_message_iter_append_basic(&variant, type, value);
    bus.dbus_message_iter_close_container(&entry, &variant);
    bus.dbus_message_iter_close_container(options, &entry);
}

static bool returned_path_matches(DBusMessage *reply, const char *expected)
{
    DBusMessageIter arguments;
    const char *path;
    if (!bus.dbus_message_iter_init(reply, &arguments) ||
        bus.dbus_message_iter_get_arg_type(&arguments) != 'o') return false;
    bus.dbus_message_iter_get_basic(&arguments, &path);
    return !strcmp(path, expected);
}

static DBusMessage *send_request(Portal *portal, DBusMessage *call, const char *request_path)
{
    uint32_t serial = 0;
    uint32_t sent = bus.dbus_connection_send(portal->connection, call, &serial);
    bus.dbus_message_unref(call);
    if (!sent) return NULL;
    bus.dbus_connection_flush(portal->connection);
    DBusMessage *response = NULL;
    bool accepted = false;
    uint64_t deadline = monotonic_ms() + REPLY_MS;
    while (!accepted || (request_path && !response)) {
        DBusMessage *message = next_message(portal, accepted ? UINT64_MAX : deadline);
        if (!message) break;
        int type = bus.dbus_message_get_type(message);
        const char *path = bus.dbus_message_get_path(message);
        if ((type == METHOD_RETURN || type == METHOD_ERROR) &&
            bus.dbus_message_get_reply_serial(message) == serial) {
            if (type == METHOD_ERROR || (request_path && !returned_path_matches(message, request_path))) {
                bus.dbus_message_unref(message);
                break;
            }
            accepted = true;
            if (!request_path) return message;
        } else if (type == SIGNAL && !response && request_path && path && !strcmp(path, request_path) &&
                   from_portal(portal, message) && bus.dbus_message_is_signal(message, REQUEST, "Response")) {
            response = message;
            continue;
        }
        bus.dbus_message_unref(message);
    }
    if (accepted) return response;
    if (response) bus.dbus_message_unref(response);
    return NULL;
}

static DBusMessage *call_bus(Portal *portal, const char *method)
{
    static const char daemon[] = "org.freedesktop.DBus";
    DBusMessage *call = bus.dbus_message_new_method_call(daemon, "/org/freedesktop/DBus", daemon, method);
    if (!call) return NULL;
    DBusMessageIter arguments;
    const char *name = BUS_NAME;
    uint32_t flags = 0;
    bus.dbus_message_iter_init_append(call, &arguments);
    bus.dbus_message_iter_append_basic(&arguments, 's', &name);
    if (!strcmp(method, "StartServiceByName")) bus.dbus_message_iter_append_basic(&arguments, 'u', &flags);
    return send_request(portal, call, NULL);
}

static bool find_owner(Portal *portal)
{
    DBusMessage *started = call_bus(portal, "StartServiceByName");
    if (started) bus.dbus_message_unref(started);
    DBusMessage *reply = call_bus(portal, "GetNameOwner");
    if (!reply) return false;
    DBusMessageIter arguments;
    if (bus.dbus_message_iter_init(reply, &arguments) && bus.dbus_message_iter_get_arg_type(&arguments) == 's') {
        const char *owner;
        bus.dbus_message_iter_get_basic(&arguments, &owner);
        if (strlen(owner) < sizeof(portal->owner)) snprintf(portal->owner, sizeof(portal->owner), "%s", owner);
    }
    bus.dbus_message_unref(reply);
    return portal->owner[0] != 0;
}

static bool find_result(DBusMessageIter *entries, const char *wanted, DBusMessageIter *value)
{
    for (; bus.dbus_message_iter_get_arg_type(entries) == 'e'; bus.dbus_message_iter_next(entries)) {
        DBusMessageIter entry;
        const char *key;
        bus.dbus_message_iter_recurse(entries, &entry);
        if (bus.dbus_message_iter_get_arg_type(&entry) != 's') return false;
        bus.dbus_message_iter_get_basic(&entry, &key);
        if (strcmp(key, wanted) || !bus.dbus_message_iter_next(&entry) ||
            bus.dbus_message_iter_get_arg_type(&entry) != 'v') continue;
        bus.dbus_message_iter_recurse(&entry, value);
        return true;
    }
    return false;
}

static bool granted_results(DBusMessage *response, DBusMessageIter *entries)
{
    DBusMessageIter arguments;
    uint32_t code;
    if (!bus.dbus_message_iter_init(response, &arguments) ||
        bus.dbus_message_iter_get_arg_type(&arguments) != 'u') return false;
    bus.dbus_message_iter_get_basic(&arguments, &code);
    if (code != 0 || !bus.dbus_message_iter_next(&arguments) ||
        bus.dbus_message_iter_get_arg_type(&arguments) != 'a') return false;
    bus.dbus_message_iter_recurse(&arguments, entries);
    return true;
}

static DBusMessage *ask(Portal *portal, const char *method)
{
    char token[80], path[256], sender[128];
    snprintf(token, sizeof(token), "%s_%s", portal->token, method);
    const char *name = bus.dbus_bus_get_unique_name(portal->connection);
    if (!name) return NULL;
    snprintf(sender, sizeof(sender), "%s", name + (*name == ':'));
    for (char *c = sender; *c; c++) {
        if (*c == '.') *c = '_';
    }
    snprintf(path, sizeof(path), BUS_PATH "/request/%s/%s", sender, token);

    DBusMessageIter arguments, options;
    DBusMessage *call = new_call(method, &arguments);
    if (!call) return NULL;
    const char *session = portal->session, *parent = "", *token_text = token, *session_token = portal->token;
    bool create = !strcmp(method, "CreateSession");
    if (!create) bus.dbus_message_iter_append_basic(&arguments, 'o', &session);
    if (!strcmp(method, "Start")) bus.dbus_message_iter_append_basic(&arguments, 's', &parent);
    bus.dbus_message_iter_open_container(&arguments, 'a', "{sv}", &options);
    append_option(&options, "handle_token", 's', &token_text);
    if (create) append_option(&options, "session_handle_token", 's', &session_token);
    if (!strcmp(method, "SelectSources")) {
        uint32_t types = MONITOR_OR_WINDOW, multiple = 0;
        append_option(&options, "types", 'u', &types);
        append_option(&options, "multiple", 'b', &multiple);
    }
    bus.dbus_message_iter_close_container(&arguments, &options);
    return send_request(portal, call, path);
}

static bool create_session(Portal *portal)
{
    DBusMessage *response = ask(portal, "CreateSession");
    if (!response) return false;
    DBusMessageIter entries, value;
    bool created = false;
    if (granted_results(response, &entries) && find_result(&entries, "session_handle", &value)) {
        int type = bus.dbus_message_iter_get_arg_type(&value);
        if (type == 's' || type == 'o') {
            const char *path;
            bus.dbus_message_iter_get_basic(&value, &path);
            created = !strncmp(path, BUS_PATH "/session/", sizeof(BUS_PATH "/session/") - 1) &&
                strlen(path) < sizeof(portal->session);
            if (created) snprintf(portal->session, sizeof(portal->session), "%s", path);
        }
    }
    bus.dbus_message_unref(response);
    return created;
}

static bool select_sources(Portal *portal)
{
    DBusMessage *response = ask(portal, "SelectSources");
    if (!response) return false;
    DBusMessageIter entries;
    bool selected = granted_results(response, &entries);
    bus.dbus_message_unref(response);
    return selected;
}

static bool choose_stream(Portal *portal, StreamTarget *target)
{
    DBusMessage *response = ask(portal, "Start");
    if (!response) return false;
    DBusMessageIter entries, value, streams, fields, properties, serial;
    bool chosen = false;
    if (granted_results(response, &entries) && find_result(&entries, "streams", &value) &&
        bus.dbus_message_iter_get_arg_type(&value) == 'a') {
        bus.dbus_message_iter_recurse(&value, &streams);
        if (bus.dbus_message_iter_get_arg_type(&streams) == 'r') {
            bus.dbus_message_iter_recurse(&streams, &fields);
            if (bus.dbus_message_iter_get_arg_type(&fields) == 'u') {
                bus.dbus_message_iter_get_basic(&fields, &target->node);
                chosen = true;
                if (bus.dbus_message_iter_next(&fields) && bus.dbus_message_iter_get_arg_type(&fields) == 'a') {
                    bus.dbus_message_iter_recurse(&fields, &properties);
                    if (find_result(&properties, "pipewire-serial", &serial) &&
                        bus.dbus_message_iter_get_arg_type(&serial) == 't') {
                        bus.dbus_message_iter_get_basic(&serial, &target->serial);
                    }
                }
            }
        }
    }
    bus.dbus_message_unref(response);
    return chosen;
}

static int open_remote(Portal *portal)
{
    DBusMessageIter arguments, options;
    DBusMessage *call = new_call("OpenPipeWireRemote", &arguments);
    if (!call) return -1;
    const char *session = portal->session;
    bus.dbus_message_iter_append_basic(&arguments, 'o', &session);
    bus.dbus_message_iter_open_container(&arguments, 'a', "{sv}", &options);
    bus.dbus_message_iter_close_container(&arguments, &options);
    DBusMessage *reply = send_request(portal, call, NULL);
    if (!reply) return -1;
    int remote = -1;
    if (bus.dbus_message_iter_init(reply, &arguments) && bus.dbus_message_iter_get_arg_type(&arguments) == 'h') {
        bus.dbus_message_iter_get_basic(&arguments, &remote);
    }
    bus.dbus_message_unref(reply);
    return remote;
}

static void close_session(Portal *portal)
{
    if (!portal->session[0]) return;
    DBusMessage *call = bus.dbus_message_new_method_call(BUS_NAME, portal->session, SESSION, "Close");
    if (!call) return;
    bus.dbus_connection_send(portal->connection, call, NULL);
    bus.dbus_connection_flush(portal->connection);
    bus.dbus_message_unref(call);
}

static void share_until_stopped(Portal *portal)
{
    bus.dbus_bus_add_match(portal->connection,
        "type='signal',sender='" BUS_NAME "',interface='" REQUEST "',member='Response'", NULL);
    bus.dbus_bus_add_match(portal->connection,
        "type='signal',sender='" BUS_NAME "',interface='" SESSION "',member='Closed'", NULL);
    StreamTarget target = {0};
    if (!find_owner(portal) || !create_session(portal) || !select_sources(portal) || !choose_stream(portal, &target)) return;
    int remote = open_remote(portal);
    if (remote < 0 || !start_stream(portal, remote, target)) return;
    DBusMessage *message;
    while ((message = next_message(portal, UINT64_MAX))) bus.dbus_message_unref(message);
}

static void *run_portal(void *data)
{
    Portal *portal = data;
    portal->connection = bus.dbus_bus_get_private(SESSION_BUS, NULL);
    if (portal->connection) {
        bus.dbus_connection_set_exit_on_disconnect(portal->connection, 0);
        share_until_stopped(portal);
        atomic_store(&portal->ended, true);
        stop_stream(portal);
        close_session(portal);
        bus.dbus_connection_close(portal->connection);
        bus.dbus_connection_unref(portal->connection);
    }
    atomic_store(&portal->ended, true);
    return NULL;
}

void *hearth_portal_open(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    static atomic_uint opened;
    pthread_once(&once, load_libraries);
    if (!libraries_ready) return NULL;
    Portal *portal = calloc(1, sizeof(*portal));
    if (!portal) return NULL;
    snprintf(portal->token, sizeof(portal->token), "hearth_%d_%u", getpid(), atomic_fetch_add(&opened, 1));
    pthread_mutex_init(&portal->frame_lock, NULL);
    portal->stop = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (portal->stop >= 0 && !pthread_create(&portal->thread, NULL, run_portal, portal)) return portal;
    if (portal->stop >= 0) close(portal->stop);
    pthread_mutex_destroy(&portal->frame_lock);
    free(portal);
    return NULL;
}

static uint32_t *upright(const uint8_t *pixels, uint32_t width, uint32_t height, uint32_t stride, uint32_t transform)
{
    int64_t right = 4, down = stride;
    int64_t last_column = (int64_t)(width - 1) * 4, last_row = (int64_t)(height - 1) * stride;
    int64_t first, along, next;
    switch (transform) {
        case SPA_META_TRANSFORMATION_270: first = last_column, along = down, next = -right; break;
        case SPA_META_TRANSFORMATION_180: first = last_row + last_column, along = -right, next = -down; break;
        case SPA_META_TRANSFORMATION_90: first = last_row, along = -down, next = right; break;
        case SPA_META_TRANSFORMATION_Flipped: first = last_column, along = -right, next = down; break;
        case SPA_META_TRANSFORMATION_Flipped90: first = 0, along = down, next = right; break;
        case SPA_META_TRANSFORMATION_Flipped180: first = last_row, along = right, next = -down; break;
        case SPA_META_TRANSFORMATION_Flipped270: first = last_row + last_column, along = -down, next = -right; break;
        default: return NULL;
    }
    uint32_t *turned = malloc((size_t)width * height * 4);
    if (!turned) return NULL;
    bool sideways = transform & 1;
    uint32_t columns = sideways ? height : width, rows = sideways ? width : height;
    for (uint32_t y = 0; y < rows; y++) {
        for (uint32_t x = 0; x < columns; x++) {
            memcpy(&turned[(size_t)y * columns + x], pixels + first + y * next + x * along, 4);
        }
    }
    return turned;
}

static bool convert_held(Portal *portal, uint8_t *rgba)
{
    struct spa_buffer *content = portal->held->buffer;
    struct spa_data *plane = &content->datas[0];
    uint32_t width = portal->format.size.width, height = portal->format.size.height;
    if (plane->chunk->stride < 0) return false;
    uint32_t stride = plane->chunk->stride ? (uint32_t)plane->chunk->stride : width * 4;
    uint64_t offset = plane->chunk->offset;
    uint64_t bytes = (uint64_t)stride * (height - 1) + (uint64_t)width * 4;
    ColorMasks masks;
    if (!color_masks(portal->format.format, &masks) || stride < width * 4 || bytes > MAX_FRAME_BYTES ||
        offset > plane->maxsize || bytes > plane->maxsize - offset) return false;
    const uint8_t *pixels = ((Mapping *)portal->held->user_data)->pixels + offset;
    struct spa_meta_region *crop = spa_buffer_find_meta_data(content, SPA_META_VideoCrop, sizeof(*crop));
    if (crop && spa_meta_region_is_valid(crop)) {
        int64_t x = crop->region.position.x, y = crop->region.position.y;
        if (x < 0 || y < 0 || x + crop->region.size.width > width || y + crop->region.size.height > height) return false;
        pixels += (uint64_t)y * stride + (uint64_t)x * 4;
        width = crop->region.size.width;
        height = crop->region.size.height;
    }
    struct spa_meta_videotransform *turn = spa_buffer_find_meta_data(content, SPA_META_VideoTransform, sizeof(*turn));
    uint32_t transform = turn ? turn->transform : SPA_META_TRANSFORMATION_None;
    uint32_t *turned = NULL;
    if (transform != SPA_META_TRANSFORMATION_None) {
        turned = upright(pixels, width, height, stride, transform);
        if (!turned) return false;
        if (transform & 1) {
            uint32_t columns = height;
            height = width;
            width = columns;
        }
        pixels = (const uint8_t *)turned;
        stride = width * 4;
    }
    hearth_screen_fit(pixels, width, height, stride, masks.red, masks.green, masks.blue, rgba);
    free(turned);
    return true;
}

int32_t hearth_portal_grab(void *handle, uint8_t *rgba, uint64_t len)
{
    Portal *portal = handle;
    if (!portal || !rgba || len != 1280 * 720 * 4 || atomic_load(&portal->ended)) return 0;
    int32_t result = -1;
    pthread_mutex_lock(&portal->frame_lock);
    uint64_t now = monotonic_ms();
    if (portal->stalled_at && now - portal->stalled_at > STALL_LIMIT_MS) {
        result = 0;
    } else if (portal->held && (portal->fresh || now >= portal->repeat_at)) {
        result = convert_held(portal, rgba) ? 1 : 0;
        portal->fresh = false;
        portal->repeat_at = now + REPEAT_MS;
    }
    pthread_mutex_unlock(&portal->frame_lock);
    return result;
}

void hearth_portal_close(void *handle)
{
    Portal *portal = handle;
    if (!portal) return;
    eventfd_write(portal->stop, 1);
    pthread_join(portal->thread, NULL);
    close(portal->stop);
    pthread_mutex_destroy(&portal->frame_lock);
    free(portal);
}
