#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "media_handles.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <xcb/xcb.h>
#include <xcb/xcbext.h>
#include <sys/uio.h>

void *hearth_portal_open(void);
int32_t hearth_portal_grab(void *handle, uint8_t *rgba, uint64_t len);
void hearth_portal_close(void *handle);
#endif

#define SCREEN_WIDTH 1280u
#define SCREEN_HEIGHT 720u
#define SCREEN_RGBA_BYTES (SCREEN_WIDTH * SCREEN_HEIGHT * 4u)
#define SCREEN_MAX_NAME 120u
#define SCREEN_MAX_SOURCES 64u
#define SCREEN_MAX_DIM 16384u
#define SCREEN_MAX_SOURCE_BYTES (64ull * 1024ull * 1024ull)
#define SCREEN_ID_PORTAL 4u
#define SCREEN_ID_WINDOW (1ull << 63)
#define SCREEN_MAX_NODES 256u

typedef struct {
    uint64_t id;
    const char *name;
    int x_half;
    int y_half;
} FixedSource;

static const FixedSource SCREEN_REGIONS[] = {
    { 1, "Entire screen", 0, 0 },
    { 2, "Left half", -1, 0 },
    { 3, "Right half", 1, 0 },
    { 5, "Top half", 0, -1 },
    { 6, "Bottom half", 0, 1 },
    { 7, "Top left quarter", -1, -1 },
    { 8, "Top right quarter", 1, -1 },
    { 9, "Bottom left quarter", -1, 1 },
    { 10, "Bottom right quarter", 1, 1 },
};

typedef struct {
    uint32_t mask;
    uint32_t shift;
    uint32_t max;
} Channel;

typedef struct {
    uint32_t bpp;
    uint32_t scanline_pad;
    uint32_t depth;
    int big_endian;
    Channel red;
    Channel green;
    Channel blue;
} PixelFormat;

typedef struct Capture {
    int32_t source_x;
    int32_t source_y;
    uint32_t width;
    uint32_t height;
    uint32_t root_width;
    uint32_t root_height;
    PixelFormat format;
#ifndef _WIN32
    void *portal;
    xcb_connection_t *connection;
    xcb_window_t window;
    xcb_drawable_t drawable;
    uint8_t composite_opcode;
#endif
} Capture;

static void put_u32_le(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value & 0xffu);
    out[1] = (uint8_t)((value >> 8) & 0xffu);
    out[2] = (uint8_t)((value >> 16) & 0xffu);
    out[3] = (uint8_t)((value >> 24) & 0xffu);
}

static void put_u64_le(uint8_t *out, uint64_t value)
{
    put_u32_le(out, (uint32_t)(value & 0xffffffffu));
    put_u32_le(out + 4, (uint32_t)(value >> 32));
}

static int append_source(uint8_t *out, uint64_t capacity, uint64_t *offset, uint64_t *count, uint64_t id, const char *name, size_t name_len)
{
    if (id == 0 || name_len == 0 || name_len > SCREEN_MAX_NAME || *count >= SCREEN_MAX_SOURCES) {
        return 0;
    }
    uint64_t need = 12ull + name_len;
    if (*offset > capacity || need > capacity - *offset) {
        return 0;
    }
    put_u64_le(out + *offset, id);
    put_u32_le(out + *offset + 8, (uint32_t)name_len);
    memcpy(out + *offset + 12, name, name_len);
    *offset += need;
    *count += 1;
    return 1;
}

#ifndef _WIN32
static int utf8_sequence(const uint8_t *input, size_t available, size_t *length)
{
    if (available == 0) {
        return 0;
    }
    uint8_t first = input[0];
    if (first == 0) {
        return 0;
    }
    if (first < 0x80u) {
        *length = 1;
        return 1;
    }
    if (first >= 0xc2u && first <= 0xdfu) {
        if (available < 2 || (input[1] & 0xc0u) != 0x80u) {
            return 0;
        }
        *length = 2;
        return 1;
    }
    if (first >= 0xe0u && first <= 0xefu) {
        if (available < 3 || (input[1] & 0xc0u) != 0x80u || (input[2] & 0xc0u) != 0x80u) {
            return 0;
        }
        if ((first == 0xe0u && input[1] < 0xa0u) || (first == 0xedu && input[1] >= 0xa0u)) {
            return 0;
        }
        *length = 3;
        return 1;
    }
    if (first >= 0xf0u && first <= 0xf4u) {
        if (available < 4 || (input[1] & 0xc0u) != 0x80u || (input[2] & 0xc0u) != 0x80u || (input[3] & 0xc0u) != 0x80u) {
            return 0;
        }
        if ((first == 0xf0u && input[1] < 0x90u) || (first == 0xf4u && input[1] >= 0x90u)) {
            return 0;
        }
        *length = 4;
        return 1;
    }
    return 0;
}

static size_t clean_name(const uint8_t *input, size_t input_len, char *out, size_t out_cap)
{
    if (out_cap == 0) {
        return 0;
    }
    size_t written = 0;
    size_t at = 0;
    while (at < input_len && written + 1 < out_cap) {
        size_t step = 1;
        if (!utf8_sequence(input + at, input_len - at, &step)) {
            if (written + 1 >= out_cap) {
                break;
            }
            out[written++] = '?';
            at += 1;
            continue;
        }
        if (step == 1 && (input[at] < 0x20u || input[at] == 0x7fu)) {
            if (written + 1 >= out_cap) {
                break;
            }
            out[written++] = ' ';
            at += 1;
            continue;
        }
        if (written + step >= out_cap) {
            break;
        }
        memcpy(out + written, input + at, step);
        written += step;
        at += step;
    }
    size_t start = 0;
    while (start < written && out[start] == ' ') {
        start += 1;
    }
    size_t clean = 0;
    int previous_space = 1;
    for (size_t i = start; i < written; i++) {
        if (out[i] == ' ') {
            if (previous_space) {
                continue;
            }
            previous_space = 1;
            out[clean++] = ' ';
        } else {
            previous_space = 0;
            out[clean++] = out[i];
        }
    }
    while (clean > 0 && out[clean - 1] == ' ') {
        clean -= 1;
    }
    out[clean] = 0;
    return clean;
}
#endif

static Channel channel_from_mask(uint32_t mask)
{
    Channel channel = { 0, 0, 0 };
    if (mask == 0) {
        return channel;
    }
    while (((mask >> channel.shift) & 1u) == 0) {
        channel.shift += 1;
    }
    channel.mask = mask;
    channel.max = mask >> channel.shift;
    return channel;
}

static int channel_value(Channel channel, uint32_t pixel, uint8_t *out)
{
    if (channel.max == 0) {
        *out = 0;
        return 0;
    }
    uint32_t value = (pixel & channel.mask) >> channel.shift;
    if (channel.max == 255u) {
        *out = (uint8_t)value;
    } else {
        *out = (uint8_t)((value * 255u + channel.max / 2u) / channel.max);
    }
    return 1;
}

static uint32_t read_pixel(const uint8_t *data, size_t offset, uint32_t bpp, int big_endian)
{
    if (bpp == 32) {
        if (big_endian) {
            return ((uint32_t)data[offset] << 24) | ((uint32_t)data[offset + 1] << 16) | ((uint32_t)data[offset + 2] << 8) | (uint32_t)data[offset + 3];
        }
        return (uint32_t)data[offset] | ((uint32_t)data[offset + 1] << 8) | ((uint32_t)data[offset + 2] << 16) | ((uint32_t)data[offset + 3] << 24);
    }
    if (bpp == 24) {
        if (big_endian) {
            return ((uint32_t)data[offset] << 16) | ((uint32_t)data[offset + 1] << 8) | (uint32_t)data[offset + 2];
        }
        return (uint32_t)data[offset] | ((uint32_t)data[offset + 1] << 8) | ((uint32_t)data[offset + 2] << 16);
    }
    if (bpp == 16) {
        if (big_endian) {
            return ((uint32_t)data[offset] << 8) | (uint32_t)data[offset + 1];
        }
        return (uint32_t)data[offset] | ((uint32_t)data[offset + 1] << 8);
    }
    return 0;
}

typedef struct {
    uint32_t x0;
    uint32_t x1;
    uint32_t weight;
} XSample;

typedef struct {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
} Rgb;

static Rgb source_rgb(const uint8_t *data, uint32_t x, uint32_t y, uint32_t stride, const PixelFormat *format)
{
    uint32_t pixel = read_pixel(data, (size_t)y * stride + (size_t)x * (format->bpp / 8u), format->bpp, format->big_endian);
    Rgb color = { 0, 0, 0 };
    channel_value(format->red, pixel, &color.red);
    channel_value(format->green, pixel, &color.green);
    channel_value(format->blue, pixel, &color.blue);
    return color;
}

static uint32_t blend_channel(uint32_t a, uint32_t b, uint32_t weight)
{
    return (a * (65536u - weight) + b * weight) >> 16;
}

static void scale_fit_rgba(const uint8_t *data, uint32_t width, uint32_t height, uint32_t stride, const PixelFormat *format, uint8_t *out)
{
    memset(out, 0, SCREEN_RGBA_BYTES);
    for (size_t i = 0; i < SCREEN_WIDTH * SCREEN_HEIGHT; i++) {
        out[i * 4 + 3] = 255;
    }
    if (width == 0 || height == 0) {
        return;
    }
    uint32_t dest_w = 0;
    uint32_t dest_h = 0;
    uint64_t source_scaled = (uint64_t)width * SCREEN_HEIGHT;
    uint64_t dest_scaled = (uint64_t)height * SCREEN_WIDTH;
    if (source_scaled >= dest_scaled) {
        dest_w = SCREEN_WIDTH;
        dest_h = (uint32_t)(((uint64_t)height * SCREEN_WIDTH + width / 2u) / width);
    } else {
        dest_h = SCREEN_HEIGHT;
        dest_w = (uint32_t)(((uint64_t)width * SCREEN_HEIGHT + height / 2u) / height);
    }
    if (dest_w == 0) {
        dest_w = 1;
    }
    if (dest_h == 0) {
        dest_h = 1;
    }
    if (dest_w > SCREEN_WIDTH) {
        dest_w = SCREEN_WIDTH;
    }
    if (dest_h > SCREEN_HEIGHT) {
        dest_h = SCREEN_HEIGHT;
    }
    uint32_t offset_x = (SCREEN_WIDTH - dest_w) / 2u;
    uint32_t offset_y = (SCREEN_HEIGHT - dest_h) / 2u;
    XSample samples[SCREEN_WIDTH];
    for (uint32_t dx = 0; dx < dest_w; dx++) {
        int64_t projected = (((int64_t)(2u * dx + 1u) * width * 32768) / dest_w) - 32768;
        if (projected < 0) {
            projected = 0;
        }
        int64_t maximum = ((int64_t)width - 1) * 65536;
        if (projected > maximum) {
            projected = maximum;
        }
        uint32_t x0 = (uint32_t)(projected >> 16);
        uint32_t frac = (uint32_t)(projected & 65535);
        uint32_t x1 = x0 + 1u < width ? x0 + 1u : x0;
        samples[dx].x0 = x0;
        samples[dx].x1 = x1;
        samples[dx].weight = frac;
    }
    for (uint32_t dy = 0; dy < dest_h; dy++) {
        int64_t projected = (((int64_t)(2u * dy + 1u) * height * 32768) / dest_h) - 32768;
        if (projected < 0) {
            projected = 0;
        }
        int64_t maximum = ((int64_t)height - 1) * 65536;
        if (projected > maximum) {
            projected = maximum;
        }
        uint32_t y0 = (uint32_t)(projected >> 16);
        uint32_t wy = (uint32_t)(projected & 65535);
        uint32_t y1 = y0 + 1u < height ? y0 + 1u : y0;
        uint8_t *row = out + ((size_t)(offset_y + dy) * SCREEN_WIDTH + offset_x) * 4u;
        for (uint32_t dx = 0; dx < dest_w; dx++) {
            Rgb c00 = source_rgb(data, samples[dx].x0, y0, stride, format);
            Rgb c10 = source_rgb(data, samples[dx].x1, y0, stride, format);
            Rgb c01 = source_rgb(data, samples[dx].x0, y1, stride, format);
            Rgb c11 = source_rgb(data, samples[dx].x1, y1, stride, format);
            uint32_t wx = samples[dx].weight;
            row[dx * 4 + 0] = (uint8_t)blend_channel(blend_channel(c00.red, c10.red, wx), blend_channel(c01.red, c11.red, wx), wy);
            row[dx * 4 + 1] = (uint8_t)blend_channel(blend_channel(c00.green, c10.green, wx), blend_channel(c01.green, c11.green, wx), wy);
            row[dx * 4 + 2] = (uint8_t)blend_channel(blend_channel(c00.blue, c10.blue, wx), blend_channel(c01.blue, c11.blue, wx), wy);
        }
    }
}

static int region_rect(uint64_t id, uint32_t width, uint32_t height, Capture *capture)
{
    if (!width || !height || width > SCREEN_MAX_DIM || height > SCREEN_MAX_DIM) return 0;
    for (size_t i = 0; i < sizeof(SCREEN_REGIONS) / sizeof(*SCREEN_REGIONS); i++) {
        const FixedSource *region = &SCREEN_REGIONS[i];
        if (region->id != id) continue;
        capture->root_width = width;
        capture->root_height = height;
        capture->source_x = region->x_half > 0 ? width / 2 : 0;
        capture->source_y = region->y_half > 0 ? height / 2 : 0;
        capture->width = region->x_half < 0 ? width / 2 : width - capture->source_x;
        capture->height = region->y_half < 0 ? height / 2 : height - capture->source_y;
        return capture->width && capture->height;
    }
    return 0;
}

#ifndef _WIN32
void hearth_screen_fit(const uint8_t *data, uint32_t width, uint32_t height, uint32_t stride,
                       uint32_t red, uint32_t green, uint32_t blue, uint8_t *rgba)
{
    PixelFormat format = {
        .bpp = 32,
        .scanline_pad = 32,
        .depth = 24,
        .red = channel_from_mask(red),
        .green = channel_from_mask(green),
        .blue = channel_from_mask(blue),
    };
    scale_fit_rgba(data, width, height, stride, &format, rgba);
}
#endif

static int source_bytes_fit(uint32_t width, uint32_t height, uint32_t bpp, uint32_t scanline_pad, uint64_t *row_bytes)
{
    if (width == 0 || height == 0 || width > SCREEN_MAX_DIM || height > SCREEN_MAX_DIM) {
        return 0;
    }
    if (bpp != 16u && bpp != 24u && bpp != 32u) {
        return 0;
    }
    uint32_t pad = scanline_pad == 0 ? 32u : scanline_pad;
    if (pad < bpp) {
        return 0;
    }
    uint64_t bits = (uint64_t)width * bpp;
    uint64_t padded = ((bits + pad - 1u) / pad) * pad;
    uint64_t stride = padded / 8u;
    if (stride == 0 || stride > SCREEN_MAX_SOURCE_BYTES || (uint64_t)height > SCREEN_MAX_SOURCE_BYTES / stride) {
        return 0;
    }
    *row_bytes = stride;
    return 1;
}

static void list_regions(uint8_t *out, uint64_t capacity, uint64_t *offset, uint64_t *count,
                         uint32_t width, uint32_t height, int entire)
{
    for (size_t i = 0; i < sizeof(SCREEN_REGIONS) / sizeof(*SCREEN_REGIONS); i++) {
        const FixedSource *region = &SCREEN_REGIONS[i];
        if ((region->id == 1) != entire) continue;
        Capture area = {0};
        uint64_t stride;
        if (!region_rect(region->id, width, height, &area) ||
            !source_bytes_fit(area.width, area.height, 32, 32, &stride)) continue;
        append_source(out, capacity, offset, count, region->id, region->name, strlen(region->name));
    }
}

#ifndef _WIN32
static int is_wayland(void)
{
    const char *session = getenv("XDG_SESSION_TYPE");
    if (session != NULL && strcmp(session, "wayland") == 0) {
        return 1;
    }
    if (session != NULL && strcmp(session, "x11") == 0) {
        return 0;
    }
    const char *wayland = getenv("WAYLAND_DISPLAY");
    return wayland != NULL && wayland[0] != 0;
}

static xcb_screen_t *pick_screen(xcb_connection_t *connection, int screen_number)
{
    xcb_screen_iterator_t iterator = xcb_setup_roots_iterator(xcb_get_setup(connection));
    for (int index = 0; iterator.rem > 0; index++) {
        if (index == screen_number) {
            return iterator.data;
        }
        xcb_screen_next(&iterator);
    }
    return NULL;
}

static int format_from_visual(const xcb_setup_t *setup, xcb_screen_t *screen, uint8_t depth, xcb_visualid_t visual_id, PixelFormat *format)
{
    uint32_t bpp = 0;
    uint32_t scanline_pad = 0;
    xcb_format_iterator_t formats = xcb_setup_pixmap_formats_iterator(setup);
    for (; formats.rem > 0; xcb_format_next(&formats)) {
        if (formats.data->depth == depth) {
            bpp = formats.data->bits_per_pixel;
            scanline_pad = formats.data->scanline_pad;
            break;
        }
    }
    if (bpp != 16u && bpp != 24u && bpp != 32u) {
        return 0;
    }
    xcb_depth_iterator_t depths = xcb_screen_allowed_depths_iterator(screen);
    for (; depths.rem > 0; xcb_depth_next(&depths)) {
        if (depths.data->depth != depth) {
            continue;
        }
        xcb_visualtype_iterator_t visuals = xcb_depth_visuals_iterator(depths.data);
        for (; visuals.rem > 0; xcb_visualtype_next(&visuals)) {
            if (visuals.data->visual_id != visual_id) {
                continue;
            }
            if (visuals.data->_class != XCB_VISUAL_CLASS_TRUE_COLOR &&
                visuals.data->_class != XCB_VISUAL_CLASS_DIRECT_COLOR) {
                return 0;
            }
            format->bpp = bpp;
            format->scanline_pad = scanline_pad;
            format->depth = depth;
            format->big_endian = setup->image_byte_order == XCB_IMAGE_ORDER_MSB_FIRST;
            format->red = channel_from_mask(visuals.data->red_mask);
            format->green = channel_from_mask(visuals.data->green_mask);
            format->blue = channel_from_mask(visuals.data->blue_mask);
            return format->red.max != 0 && format->green.max != 0 && format->blue.max != 0;
        }
    }
    return 0;
}

typedef struct {
    uint8_t major_opcode;
    uint8_t minor_opcode;
    uint16_t length;
    uint32_t first;
    uint8_t second;
    uint8_t pad[3];
} CompositeWindowRequest;

typedef struct {
    uint8_t major_opcode;
    uint8_t minor_opcode;
    uint16_t length;
    uint32_t first;
    uint32_t second;
} CompositePixmapRequest;

typedef struct {
    uint8_t major_opcode;
    uint8_t minor_opcode;
    uint16_t length;
    uint32_t major_version;
    uint32_t minor_version;
} CompositeVersionRequest;

typedef struct {
    uint8_t response_type;
    uint8_t pad0;
    uint16_t sequence;
    uint32_t length;
    uint32_t major_version;
    uint32_t minor_version;
    uint8_t pad[16];
} CompositeVersionReply;

static unsigned int send_composite(xcb_connection_t *connection, uint8_t opcode, void *data, size_t length, int expects_reply, int flags)
{
    struct iovec vector[3];
    xcb_protocol_request_t request;
    request.count = 1;
    request.ext = NULL;
    request.opcode = opcode;
    request.isvoid = expects_reply ? 0 : 1;
    vector[2].iov_base = data;
    vector[2].iov_len = length;
    return xcb_send_request(connection, flags, &vector[2], &request);
}

static int query_composite(xcb_connection_t *connection, uint8_t *major_opcode)
{
    static const char name[] = "Composite";
    xcb_query_extension_reply_t *extension = xcb_query_extension_reply(connection, xcb_query_extension(connection, sizeof(name) - 1u, name), NULL);
    if (extension == NULL) {
        return 0;
    }
    int present = extension->present != 0;
    uint8_t opcode = extension->major_opcode;
    free(extension);
    if (!present || opcode == 0) {
        return 0;
    }
    CompositeVersionRequest version;
    memset(&version, 0, sizeof(version));
    version.major_opcode = opcode;
    version.minor_opcode = 0;
    version.length = sizeof(version) / 4u;
    version.major_version = 0;
    version.minor_version = 4;
    unsigned int sequence = send_composite(connection, opcode, &version, sizeof(version), 1, 0);
    if (sequence == 0) {
        return 0;
    }
    xcb_generic_error_t *error = NULL;
    CompositeVersionReply *reply = xcb_wait_for_reply(connection, sequence, &error);
    int ok = reply != NULL && error == NULL && reply->response_type == 1 && reply->major_version == 0;
    free(reply);
    free(error);
    if (!ok) {
        return 0;
    }
    *major_opcode = opcode;
    return 1;
}

static int composite_void(xcb_connection_t *connection, uint8_t opcode, void *data, size_t length)
{
    unsigned int sequence = send_composite(connection, opcode, data, length, 0, XCB_REQUEST_CHECKED);
    if (sequence == 0) {
        return 0;
    }
    xcb_void_cookie_t cookie = { sequence };
    xcb_generic_error_t *error = xcb_request_check(connection, cookie);
    if (error != NULL) {
        free(error);
        return 0;
    }
    return 1;
}

static int redirect_window(xcb_connection_t *connection, uint8_t opcode, xcb_window_t window)
{
    CompositeWindowRequest request;
    memset(&request, 0, sizeof(request));
    request.major_opcode = opcode;
    request.minor_opcode = 1;
    request.length = sizeof(request) / 4u;
    request.first = window;
    request.second = 0;
    return composite_void(connection, opcode, &request, sizeof(request));
}

static int name_window_pixmap(xcb_connection_t *connection, uint8_t opcode, xcb_window_t window, xcb_drawable_t pixmap)
{
    CompositePixmapRequest request;
    memset(&request, 0, sizeof(request));
    request.major_opcode = opcode;
    request.minor_opcode = 6;
    request.length = sizeof(request) / 4u;
    request.first = window;
    request.second = pixmap;
    return composite_void(connection, opcode, &request, sizeof(request));
}

static int read_title(xcb_connection_t *connection, xcb_window_t window, xcb_atom_t property, char *out, size_t out_cap)
{
    xcb_get_property_reply_t *reply = xcb_get_property_reply(connection, xcb_get_property(connection, 0, window, property, XCB_ATOM_ANY, 0, 32), NULL);
    if (reply == NULL) {
        return 0;
    }
    int valid = reply->format == 8 && reply->value_len > 0;
    size_t length = 0;
    if (valid) {
        length = clean_name(xcb_get_property_value(reply), (size_t)xcb_get_property_value_length(reply), out, out_cap);
    }
    free(reply);
    return length > 0;
}

static xcb_atom_t intern_atom(xcb_connection_t *connection, const char *name)
{
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(connection, xcb_intern_atom(connection, 0, (uint16_t)strlen(name), name), NULL);
    if (reply == NULL) {
        return XCB_ATOM_NONE;
    }
    xcb_atom_t atom = reply->atom;
    free(reply);
    return atom;
}

typedef struct {
    xcb_connection_t *connection;
    xcb_screen_t *screen;
    uint64_t prefix;
} WindowChoices;

static pthread_mutex_t choices_lock = PTHREAD_MUTEX_INITIALIZER;
static WindowChoices choices;

static WindowChoices take_choices(uint64_t id)
{
    WindowChoices selected = {0};
    pthread_mutex_lock(&choices_lock);
    if (!id || choices.prefix == (id & ~UINT64_C(0xffffffff))) {
        selected = choices;
        choices = (WindowChoices){0};
    }
    pthread_mutex_unlock(&choices_lock);
    return selected;
}

static int window_intact(xcb_connection_t *connection, xcb_window_t window)
{
    xcb_generic_event_t *event;
    int intact = 1;
    while ((event = xcb_poll_for_queued_event(connection))) {
        if (event->response_type == XCB_DESTROY_NOTIFY &&
            ((xcb_destroy_notify_event_t *)event)->window == window) intact = 0;
        if (event->response_type == XCB_UNMAP_NOTIFY &&
            ((xcb_unmap_notify_event_t *)event)->window == window) intact = 0;
        free(event);
    }
    return intact && !xcb_connection_has_error(connection);
}

static void list_x11_windows(WindowChoices list, uint8_t *out, uint64_t capacity, uint64_t *offset, uint64_t *count)
{
    xcb_connection_t *connection = list.connection;
    xcb_screen_t *screen = list.screen;
    uint8_t opcode = 0;
    if (!query_composite(connection, &opcode)) {
        return;
    }
    xcb_atom_t net_wm_name = intern_atom(connection, "_NET_WM_NAME");
    xcb_query_tree_reply_t *root_tree = xcb_query_tree_reply(connection, xcb_query_tree(connection, screen->root), NULL);
    if (root_tree == NULL) {
        return;
    }
    xcb_window_t stack[SCREEN_MAX_NODES];
    size_t stack_len = 0;
    xcb_window_t *children = xcb_query_tree_children(root_tree);
    int child_count = xcb_query_tree_children_length(root_tree);
    for (int i = child_count - 1; i >= 0 && stack_len < SCREEN_MAX_NODES; i--) {
        stack[stack_len++] = children[i];
    }
    free(root_tree);
    for (size_t visited = 0; stack_len && visited < SCREEN_MAX_NODES && *count < SCREEN_MAX_SOURCES; visited++) {
        xcb_window_t window = stack[--stack_len];
        xcb_generic_error_t *attributes_error = NULL;
        xcb_get_window_attributes_reply_t *attributes = xcb_get_window_attributes_reply(connection, xcb_get_window_attributes(connection, window), &attributes_error);
        free(attributes_error);
        if (attributes == NULL) {
            continue;
        }
        int usable = attributes->_class == XCB_WINDOW_CLASS_INPUT_OUTPUT && attributes->map_state == XCB_MAP_STATE_VIEWABLE && !attributes->override_redirect;
        free(attributes);
        xcb_generic_error_t *geometry_error = NULL;
        xcb_get_geometry_reply_t *geometry = xcb_get_geometry_reply(connection, xcb_get_geometry(connection, window), &geometry_error);
        free(geometry_error);
        if (geometry == NULL) {
            continue;
        }
        int within_bounds = geometry->width >= 16u && geometry->height >= 16u && geometry->width <= SCREEN_MAX_DIM && geometry->height <= SCREEN_MAX_DIM;
        free(geometry);
        if (usable && within_bounds) {
            uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
            xcb_void_cookie_t watch = xcb_change_window_attributes_checked(connection, window, XCB_CW_EVENT_MASK, &mask);
            xcb_generic_error_t *error = xcb_request_check(connection, watch);
            if (error) {
                free(error);
                continue;
            }
            char name[SCREEN_MAX_NAME + 1];
            int titled = 0;
            if (net_wm_name != XCB_ATOM_NONE) {
                titled = read_title(connection, window, net_wm_name, name, sizeof(name));
            }
            if (!titled) {
                titled = read_title(connection, window, XCB_ATOM_WM_NAME, name, sizeof(name));
            }
            if (titled) {
                uint64_t id = list.prefix | window;
                if (!append_source(out, capacity, offset, count, id, name, strlen(name))) {
                    continue;
                }
            }
        }
        xcb_query_tree_reply_t *tree = xcb_query_tree_reply(connection, xcb_query_tree(connection, window), NULL);
        if (tree == NULL) {
            continue;
        }
        xcb_window_t *nested = xcb_query_tree_children(tree);
        int nested_count = xcb_query_tree_children_length(tree);
        for (int i = nested_count - 1; i >= 0 && stack_len < SCREEN_MAX_NODES; i--) {
            stack[stack_len++] = nested[i];
        }
        free(tree);
    }
}

static uint64_t list_x11(uint8_t *out, uint64_t capacity)
{
    int screen_number = 0;
    xcb_connection_t *connection = xcb_connect(NULL, &screen_number);
    if (connection == NULL || xcb_connection_has_error(connection)) {
        if (connection != NULL) {
            xcb_disconnect(connection);
        }
        return 0;
    }
    xcb_screen_t *screen = pick_screen(connection, screen_number);
    if (screen == NULL || screen->width_in_pixels == 0 || screen->height_in_pixels == 0) {
        xcb_disconnect(connection);
        return 0;
    }
    uint64_t offset = 0;
    uint64_t count = 0;
    list_regions(out, capacity, &offset, &count, screen->width_in_pixels, screen->height_in_pixels, 1);
    static atomic_uint generation;
    uint64_t prefix = SCREEN_ID_WINDOW | ((uint64_t)atomic_fetch_add(&generation, 1) << 32);
    WindowChoices list = {connection, screen, prefix};
    list_x11_windows(list, out, capacity, &offset, &count);
    list_regions(out, capacity, &offset, &count, screen->width_in_pixels, screen->height_in_pixels, 0);
    pthread_mutex_lock(&choices_lock);
    WindowChoices previous = choices;
    choices = list;
    pthread_mutex_unlock(&choices_lock);
    if (previous.connection) xcb_disconnect(previous.connection);
    return offset;
}

static uint64_t list_wayland(uint8_t *out, uint64_t capacity)
{
    static const char portal_name[] = "Choose a screen or window\xE2\x80\xA6";
    uint64_t offset = 0;
    uint64_t count = 0;
    if (!append_source(out, capacity, &offset, &count, SCREEN_ID_PORTAL, portal_name, sizeof(portal_name) - 1u)) {
        return 0;
    }
    return offset;
}
#endif

#ifdef _WIN32
static uint64_t list_windows(uint8_t *out, uint64_t capacity)
{
    int width = GetSystemMetrics(SM_CXSCREEN);
    int height = GetSystemMetrics(SM_CYSCREEN);
    if (width <= 0 || height <= 0) {
        return 0;
    }
    uint64_t offset = 0;
    uint64_t count = 0;
    list_regions(out, capacity, &offset, &count, width, height, 1);
    list_regions(out, capacity, &offset, &count, width, height, 0);
    return offset;
}
#endif

void hearth_screen_dismiss(void)
{
#ifndef _WIN32
    WindowChoices list = take_choices(0);
    if (list.connection) xcb_disconnect(list.connection);
#endif
}

uint64_t hearth_screen_list(uint8_t *out, uint64_t out_len)
{
    if (out == NULL || out_len == 0) {
        return 0;
    }
#ifdef _WIN32
    return list_windows(out, out_len);
#else
    if (is_wayland()) {
        return list_wayland(out, out_len);
    }
    return list_x11(out, out_len);
#endif
}

#ifndef _WIN32
static int open_x11_region(uint64_t region, Capture *capture)
{
    int screen_number = 0;
    xcb_connection_t *connection = xcb_connect(NULL, &screen_number);
    if (connection == NULL || xcb_connection_has_error(connection)) {
        if (connection != NULL) {
            xcb_disconnect(connection);
        }
        return 0;
    }
    xcb_screen_t *screen = pick_screen(connection, screen_number);
    if (screen == NULL) {
        xcb_disconnect(connection);
        return 0;
    }
    PixelFormat format;
    if (!format_from_visual(xcb_get_setup(connection), screen, screen->root_depth, screen->root_visual, &format)) {
        xcb_disconnect(connection);
        return 0;
    }
    xcb_get_geometry_reply_t *geometry = xcb_get_geometry_reply(connection, xcb_get_geometry(connection, screen->root), NULL);
    if (geometry == NULL) {
        xcb_disconnect(connection);
        return 0;
    }
    uint32_t root_width = geometry->width;
    uint32_t root_height = geometry->height;
    free(geometry);
    uint64_t stride = 0;
    if (!region_rect(region, root_width, root_height, capture) ||
        !source_bytes_fit(capture->width, capture->height, format.bpp, format.scanline_pad, &stride)) {
        xcb_disconnect(connection);
        return 0;
    }
    capture->format = format;
    capture->connection = connection;
    capture->drawable = screen->root;
    return 1;
}

static int open_x11_window(uint64_t id, Capture *capture)
{
    xcb_window_t window = (xcb_window_t)id;
    if (!window) return 0;
    WindowChoices list = take_choices(id);
    xcb_connection_t *connection = list.connection;
    xcb_screen_t *screen = list.screen;
    if (!connection) return 0;
    uint8_t composite_opcode = 0;
    if (!query_composite(connection, &composite_opcode)) {
        xcb_disconnect(connection);
        return 0;
    }
    xcb_generic_error_t *attributes_error = NULL;
    xcb_get_window_attributes_reply_t *attributes = xcb_get_window_attributes_reply(connection, xcb_get_window_attributes(connection, window), &attributes_error);
    free(attributes_error);
    if (attributes == NULL) {
        xcb_disconnect(connection);
        return 0;
    }
    int usable = attributes->_class == XCB_WINDOW_CLASS_INPUT_OUTPUT && attributes->map_state == XCB_MAP_STATE_VIEWABLE &&
                 (attributes->your_event_mask & XCB_EVENT_MASK_STRUCTURE_NOTIFY);
    xcb_visualid_t visual = attributes->visual;
    free(attributes);
    if (!usable) {
        xcb_disconnect(connection);
        return 0;
    }
    xcb_generic_error_t *geometry_error = NULL;
    xcb_get_geometry_reply_t *geometry = xcb_get_geometry_reply(connection, xcb_get_geometry(connection, window), &geometry_error);
    free(geometry_error);
    if (geometry == NULL) {
        xcb_disconnect(connection);
        return 0;
    }
    uint8_t depth = geometry->depth;
    uint32_t width = geometry->width;
    uint32_t height = geometry->height;
    free(geometry);
    PixelFormat format;
    if (!format_from_visual(xcb_get_setup(connection), screen, depth, visual, &format)) {
        xcb_disconnect(connection);
        return 0;
    }
    uint64_t stride = 0;
    if (!source_bytes_fit(width, height, format.bpp, format.scanline_pad, &stride)) {
        xcb_disconnect(connection);
        return 0;
    }
    xcb_drawable_t pixmap = xcb_generate_id(connection);
    if (!name_window_pixmap(connection, composite_opcode, window, pixmap)) {
        if (!redirect_window(connection, composite_opcode, window)) {
            xcb_disconnect(connection);
            return 0;
        }
        pixmap = xcb_generate_id(connection);
        if (!name_window_pixmap(connection, composite_opcode, window, pixmap)) {
            xcb_disconnect(connection);
            return 0;
        }
    }
    if (!window_intact(connection, window)) {
        xcb_disconnect(connection);
        return 0;
    }
    capture->width = width;
    capture->height = height;
    capture->format = format;
    capture->connection = connection;
    capture->window = window;
    capture->drawable = pixmap;
    capture->composite_opcode = composite_opcode;
    return 1;
}

static int grab_x11(Capture *capture, uint8_t *rgba)
{
    if (capture->connection == NULL || xcb_connection_has_error(capture->connection)) {
        return 0;
    }
    xcb_drawable_t drawable = capture->drawable;
    int32_t x = 0;
    int32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    if (capture->window) {
        xcb_get_geometry_cookie_t geometry_cookie = xcb_get_geometry(capture->connection, capture->window);
        xcb_get_window_attributes_cookie_t attributes_cookie = xcb_get_window_attributes(capture->connection, capture->window);
        xcb_generic_error_t *geometry_error = NULL;
        xcb_get_geometry_reply_t *geometry = xcb_get_geometry_reply(capture->connection, geometry_cookie, &geometry_error);
        free(geometry_error);
        xcb_generic_error_t *attributes_error = NULL;
        xcb_get_window_attributes_reply_t *attributes = xcb_get_window_attributes_reply(capture->connection, attributes_cookie, &attributes_error);
        free(attributes_error);
        if (geometry == NULL || attributes == NULL) {
            free(geometry);
            free(attributes);
            return 0;
        }
        int viewable = attributes->_class == XCB_WINDOW_CLASS_INPUT_OUTPUT && attributes->map_state == XCB_MAP_STATE_VIEWABLE &&
                       (attributes->your_event_mask & XCB_EVENT_MASK_STRUCTURE_NOTIFY);
        uint32_t current_width = geometry->width;
        uint32_t current_height = geometry->height;
        free(geometry);
        free(attributes);
        if (!viewable) {
            return 0;
        }
        uint64_t stride = 0;
        if (!source_bytes_fit(current_width, current_height, capture->format.bpp, capture->format.scanline_pad, &stride)) {
            return 0;
        }
        if (current_width != capture->width || current_height != capture->height) {
            xcb_free_pixmap(capture->connection, capture->drawable);
            xcb_drawable_t next_pixmap = xcb_generate_id(capture->connection);
            if (!name_window_pixmap(capture->connection, capture->composite_opcode, capture->window, next_pixmap)) {
                return 0;
            }
            capture->drawable = next_pixmap;
            capture->width = current_width;
            capture->height = current_height;
            drawable = next_pixmap;
        }
        width = current_width;
        height = current_height;
        x = 0;
        y = 0;
    } else {
        xcb_get_geometry_reply_t *root = xcb_get_geometry_reply(capture->connection,
            xcb_get_geometry(capture->connection, drawable), NULL);
        int same = root && root->width == capture->root_width && root->height == capture->root_height;
        free(root);
        if (!same) return 0;
        width = capture->width;
        height = capture->height;
        x = capture->source_x;
        y = capture->source_y;
    }
    if (x < -32768 || x > 32767 || y < -32768 || y > 32767 || width == 0 || height == 0 || width > 65535u || height > 65535u) {
        return 0;
    }
    uint64_t stride = 0;
    if (!source_bytes_fit(width, height, capture->format.bpp, capture->format.scanline_pad, &stride)) {
        return 0;
    }
    xcb_generic_error_t *image_error = NULL;
    xcb_get_image_reply_t *image = xcb_get_image_reply(capture->connection, xcb_get_image(capture->connection, XCB_IMAGE_FORMAT_Z_PIXMAP, drawable, (int16_t)x, (int16_t)y, (uint16_t)width, (uint16_t)height, 0xffffffffu), &image_error);
    if (image == NULL || image_error != NULL || image->depth != capture->format.depth) {
        free(image);
        free(image_error);
        return 0;
    }
    int data_length = xcb_get_image_data_length(image);
    if (data_length < 0 || (uint64_t)data_length < stride * height ||
        (capture->window && !window_intact(capture->connection, capture->window))) {
        free(image);
        free(image_error);
        return 0;
    }
    scale_fit_rgba(xcb_get_image_data(image), width, height, (uint32_t)stride, &capture->format, rgba);
    free(image);
    free(image_error);
    return 1;
}
#endif

static void close_capture(Capture *capture)
{
#ifndef _WIN32
    if (capture->portal) hearth_portal_close(capture->portal);
    if (capture->connection) xcb_disconnect(capture->connection);
#endif
    free(capture);
}

uint64_t hearth_screen_open(uint64_t id)
{
    if (id == 0) {
        return 0;
    }
    Capture *capture = (Capture *)calloc(1, sizeof(Capture));
    if (capture == NULL) {
        return 0;
    }
#ifdef _WIN32
    if ((id & SCREEN_ID_WINDOW) != 0 || id == SCREEN_ID_PORTAL) {
        free(capture);
        return 0;
    }
    int screen_width = GetSystemMetrics(SM_CXSCREEN);
    int screen_height = GetSystemMetrics(SM_CYSCREEN);
    if (screen_width <= 0 || screen_height <= 0) {
        free(capture);
        return 0;
    }
    uint64_t stride = 0;
    if (!region_rect(id, screen_width, screen_height, capture) ||
        !source_bytes_fit(capture->width, capture->height, 32u, 32u, &stride)) {
        free(capture);
        return 0;
    }
    capture->format.bpp = 32;
    capture->format.scanline_pad = 32;
    capture->format.depth = 24;
    capture->format.big_endian = 0;
    capture->format.red = channel_from_mask(0x00ff0000u);
    capture->format.green = channel_from_mask(0x0000ff00u);
    capture->format.blue = channel_from_mask(0x000000ffu);
#else
    if (is_wayland()) {
        if (id != SCREEN_ID_PORTAL || !(capture->portal = hearth_portal_open())) {
            free(capture);
            return 0;
        }
    } else if ((id & SCREEN_ID_WINDOW) != 0) {
        if (!open_x11_window(id, capture)) {
            free(capture);
            return 0;
        }
    } else {
        if (id == SCREEN_ID_PORTAL || !open_x11_region(id, capture)) {
            free(capture);
            return 0;
        }
    }
#endif
    uint64_t handle = media_register(capture, CAPTURE);
    if (!handle) close_capture(capture);
    return handle;
}

#ifdef _WIN32
static int grab_windows(Capture *capture, uint8_t *rgba)
{
    if (GetSystemMetrics(SM_CXSCREEN) != (int)capture->root_width ||
        GetSystemMetrics(SM_CYSCREEN) != (int)capture->root_height) return 0;
    uint64_t stride = 0;
    if (!source_bytes_fit(capture->width, capture->height, 32u, 32u, &stride)) {
        return 0;
    }
    uint8_t *pixels = (uint8_t *)malloc((size_t)(stride * capture->height));
    if (pixels == NULL) {
        return 0;
    }
    HDC screen_dc = GetDC(NULL);
    if (screen_dc == NULL) {
        free(pixels);
        return 0;
    }
    HDC memory_dc = CreateCompatibleDC(screen_dc);
    if (memory_dc == NULL) {
        ReleaseDC(NULL, screen_dc);
        free(pixels);
        return 0;
    }
    HBITMAP bitmap = CreateCompatibleBitmap(screen_dc, (int)capture->width, (int)capture->height);
    if (bitmap == NULL) {
        DeleteDC(memory_dc);
        ReleaseDC(NULL, screen_dc);
        free(pixels);
        return 0;
    }
    HGDIOBJ previous = SelectObject(memory_dc, bitmap);
    int copied = previous != NULL && previous != (HGDIOBJ)HGDI_ERROR && BitBlt(memory_dc, 0, 0, (int)capture->width, (int)capture->height, screen_dc, capture->source_x, capture->source_y, SRCCOPY);
    if (previous != NULL && previous != (HGDIOBJ)HGDI_ERROR) {
        SelectObject(memory_dc, previous);
    }
    BITMAPINFO info;
    memset(&info, 0, sizeof(info));
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = (LONG)capture->width;
    info.bmiHeader.biHeight = -(LONG)capture->height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    int lines = 0;
    if (copied) {
        lines = GetDIBits(memory_dc, bitmap, 0, (UINT)capture->height, pixels, &info, DIB_RGB_COLORS);
    }
    DeleteObject(bitmap);
    DeleteDC(memory_dc);
    ReleaseDC(NULL, screen_dc);
    if (!copied || lines != (int)capture->height) {
        free(pixels);
        return 0;
    }
    scale_fit_rgba(pixels, capture->width, capture->height, (uint32_t)stride, &capture->format, rgba);
    free(pixels);
    return 1;
}
#endif

int32_t hearth_screen_grab(uint64_t handle, uint8_t *rgba, uint64_t rgba_len)
{
    if (!rgba || rgba_len != SCREEN_RGBA_BYTES) return 0;
    MediaSlot *slot = media_acquire(handle, CAPTURE);
    if (!slot) return 0;
    Capture *capture = slot->ptr;
#ifdef _WIN32
    int result = grab_windows(capture, rgba);
#else
    int result = capture->portal ? hearth_portal_grab(capture->portal, rgba, rgba_len) : grab_x11(capture, rgba);
#endif
    media_release(slot);
    return result;
}

void hearth_screen_close(uint64_t handle)
{
    Capture *capture = media_remove(handle, CAPTURE);
    if (capture) close_capture(capture);
}
