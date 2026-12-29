#ifndef _WIN32
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif
#include "media_handles.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mfreadwrite.h>
#include <mferror.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#endif

#define CAMERA_WIDTH 1280u
#define CAMERA_HEIGHT 720u
#define CAMERA_RGBA_BYTES ((uint64_t)CAMERA_WIDTH * CAMERA_HEIGHT * 4u)
#define CAMERA_MAX_NAME 120u
#define CAMERA_MAX_SOURCES 64u
#define CAMERA_MAX_DIM 4096u
#define CAMERA_MAX_SOURCE_BYTES (64ull * 1024ull * 1024ull)
#define CAMERA_MAX_BUFFERS 4u
#define CAMERA_TEST_ID 0x5445535400000001ull
#define CAMERA_LIST_BYTES 16384u

static atomic_int camera_open_handles = 0;

#ifdef _WIN32
static int camera_mf_ready(void);
#endif

typedef struct {
    int synthetic;
    uint64_t test_start_ns;
    int test_palette;
    uint32_t width;
    uint32_t height;
#ifndef _WIN32
    int fd;
    uint32_t bytesperline;
    uint32_t sizeimage;
    uint32_t buffer_count;
    void *buffers[CAMERA_MAX_BUFFERS];
    size_t buffer_lengths[CAMERA_MAX_BUFFERS];
    uint32_t pixelformat;
#else
    IMFSourceReader *reader;
    IMFMediaSource *source;
    int32_t default_stride;
#endif
} CameraCapture;

static uint64_t camera_now_ns(void)
{
#ifdef _WIN32
    LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0) return 0u;
    QueryPerformanceCounter(&counter);
    uint64_t seconds = (uint64_t)(counter.QuadPart / frequency.QuadPart);
    uint64_t remainder = (uint64_t)(counter.QuadPart % frequency.QuadPart);
    return seconds * 1000000000ull + (remainder * 1000000000ull) / (uint64_t)frequency.QuadPart;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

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
    if (id == 0 || name_len == 0 || name_len > CAMERA_MAX_NAME || *count >= CAMERA_MAX_SOURCES) return 0;
    uint64_t need = 12ull + (uint64_t)name_len;
    if (*offset > capacity || need > capacity - *offset) return 0;
    put_u64_le(out + *offset, id);
    put_u32_le(out + *offset + 8, (uint32_t)name_len);
    memcpy(out + *offset + 12, name, name_len);
    *offset += need;
    *count += 1;
    return 1;
}

static int utf8_sequence(const uint8_t *input, size_t available, size_t *length)
{
    if (available == 0) return 0;
    uint8_t first = input[0];
    if (first == 0) return 0;
    if (first < 0x80u) {
        *length = 1;
        return 1;
    }
    if (first >= 0xc2u && first <= 0xdfu) {
        if (available < 2 || (input[1] & 0xc0u) != 0x80u) return 0;
        *length = 2;
        return 1;
    }
    if (first >= 0xe0u && first <= 0xefu) {
        if (available < 3 || (input[1] & 0xc0u) != 0x80u || (input[2] & 0xc0u) != 0x80u) return 0;
        if ((first == 0xe0u && input[1] < 0xa0u) || (first == 0xedu && input[1] >= 0xa0u)) return 0;
        *length = 3;
        return 1;
    }
    if (first >= 0xf0u && first <= 0xf4u) {
        if (available < 4 || (input[1] & 0xc0u) != 0x80u || (input[2] & 0xc0u) != 0x80u || (input[3] & 0xc0u) != 0x80u) return 0;
        if ((first == 0xf0u && input[1] < 0x90u) || (first == 0xf4u && input[1] >= 0x90u)) return 0;
        *length = 4;
        return 1;
    }
    return 0;
}

static size_t clean_name(const uint8_t *input, size_t input_len, char *out, size_t out_cap)
{
    if (out_cap == 0) return 0;
    size_t written = 0;
    size_t at = 0;
    while (at < input_len && written + 1 < out_cap) {
        size_t step = 1;
        if (!utf8_sequence(input + at, input_len - at, &step)) {
            if (written + 1 >= out_cap) break;
            out[written++] = '?';
            at += 1;
            continue;
        }
        if (step == 1 && (input[at] < 0x20u || input[at] == 0x7fu)) {
            if (written + 1 >= out_cap) break;
            out[written++] = ' ';
            at += 1;
            continue;
        }
        if (written + step >= out_cap) break;
        memcpy(out + written, input + at, step);
        written += step;
        at += step;
    }
    size_t start = 0;
    while (start < written && out[start] == ' ') start += 1;
    size_t clean = 0;
    int previous_space = 1;
    for (size_t i = start; i < written; i++) {
        if (out[i] == ' ') {
            if (previous_space) continue;
            previous_space = 1;
            out[clean++] = ' ';
        } else {
            previous_space = 0;
            out[clean++] = out[i];
        }
    }
    while (clean > 0 && out[clean - 1] == ' ') clean -= 1;
    out[clean] = 0;
    return clean;
}

static uint8_t clamp_component(int value)
{
    if (value <= 0) return 0u;
    if (value >= 255 * 256) return 255u;
    return (uint8_t)(value >> 8);
}

static int fit_extent(uint32_t source_w, uint32_t source_h, uint32_t *dest_w, uint32_t *dest_h, uint32_t *offset_x, uint32_t *offset_y)
{
    if (source_w == 0 || source_h == 0 || source_w > CAMERA_MAX_DIM || source_h > CAMERA_MAX_DIM) return 0;
    uint32_t w = 0;
    uint32_t h = 0;
    uint64_t source_scaled = (uint64_t)source_w * CAMERA_HEIGHT;
    uint64_t dest_scaled = (uint64_t)source_h * CAMERA_WIDTH;
    if (source_scaled >= dest_scaled) {
        w = CAMERA_WIDTH;
        h = (uint32_t)(((uint64_t)source_h * CAMERA_WIDTH + source_w / 2u) / source_w);
    } else {
        h = CAMERA_HEIGHT;
        w = (uint32_t)(((uint64_t)source_w * CAMERA_HEIGHT + source_h / 2u) / source_h);
    }
    if (w == 0) w = 1;
    if (h == 0) h = 1;
    if (w > CAMERA_WIDTH) w = CAMERA_WIDTH;
    if (h > CAMERA_HEIGHT) h = CAMERA_HEIGHT;
    *dest_w = w;
    *dest_h = h;
    *offset_x = (CAMERA_WIDTH - w) / 2u;
    *offset_y = (CAMERA_HEIGHT - h) / 2u;
    return 1;
}

static void clear_rgba(uint8_t *out)
{
    memset(out, 0, (size_t)CAMERA_RGBA_BYTES);
    for (uint64_t i = 0; i < (uint64_t)CAMERA_WIDTH * CAMERA_HEIGHT; i++) {
        out[i * 4u + 3u] = 255u;
    }
}

static int convert_yuyv_scaled(const uint8_t *yuyv, uint64_t yuyv_len, uint32_t width, uint32_t height, uint32_t stride, uint8_t *out, uint64_t out_len)
{
    if (!yuyv || !out || out_len != CAMERA_RGBA_BYTES) return 0;
    if (width == 0 || height == 0 || width > CAMERA_MAX_DIM || height > CAMERA_MAX_DIM) return 0;
    if (width & 1u) return 0;
    uint64_t minimum_stride = (uint64_t)width * 2u;
    if (stride < minimum_stride || stride > CAMERA_MAX_SOURCE_BYTES) return 0;
    if ((uint64_t)height > CAMERA_MAX_SOURCE_BYTES / stride) return 0;
    if (yuyv_len < (uint64_t)stride * height) return 0;
    uint32_t dest_w = 0;
    uint32_t dest_h = 0;
    uint32_t offset_x = 0;
    uint32_t offset_y = 0;
    if (!fit_extent(width, height, &dest_w, &dest_h, &offset_x, &offset_y)) return 0;
    clear_rgba(out);
    uint32_t *x_map = (uint32_t *)malloc((size_t)dest_w * sizeof(uint32_t));
    if (!x_map) return 0;
    for (uint32_t dx = 0; dx < dest_w; dx++) {
        uint64_t sx = (((uint64_t)2u * dx + 1u) * width) / ((uint64_t)2u * dest_w);
        if (sx >= width) sx = width - 1u;
        x_map[dx] = (uint32_t)sx;
    }
    for (uint32_t dy = 0; dy < dest_h; dy++) {
        uint64_t sy = (((uint64_t)2u * dy + 1u) * height) / ((uint64_t)2u * dest_h);
        if (sy >= height) sy = height - 1u;
        const uint8_t *row = yuyv + sy * stride;
        uint8_t *dest = out + ((uint64_t)(offset_y + dy) * CAMERA_WIDTH + offset_x) * 4u;
        for (uint32_t dx = 0; dx < dest_w; dx++) {
            uint32_t sx = x_map[dx];
            uint32_t pair = sx & ~1u;
            const uint8_t *pixel = row + (uint64_t)pair * 2u;
            int y = (int)(sx == pair ? pixel[0] : pixel[2]) - 16;
            int cb = (int)pixel[1] - 128;
            int cr = (int)pixel[3] - 128;
            uint8_t *dst = dest + (uint64_t)dx * 4u;
            dst[0] = clamp_component(298 * y + 409 * cr + 128);
            dst[1] = clamp_component(298 * y - 100 * cb - 208 * cr + 128);
            dst[2] = clamp_component(298 * y + 516 * cb + 128);
            dst[3] = 255u;
        }
    }
    free(x_map);
    return 1;
}

#ifdef _WIN32
static int convert_rgb32_scaled(const uint8_t *data, uint32_t width, uint32_t height, int32_t pitch, uint8_t *out, uint64_t out_len)
{
    if (!data || !out || out_len != CAMERA_RGBA_BYTES) return 0;
    if (width == 0 || height == 0 || width > CAMERA_MAX_DIM || height > CAMERA_MAX_DIM) return 0;
    uint64_t row_bytes = (uint64_t)width * 4u;
    int64_t signed_pitch = (int64_t)pitch;
    uint64_t abs_pitch = signed_pitch < 0 ? (uint64_t)(-signed_pitch) : (uint64_t)signed_pitch;
    if (abs_pitch < row_bytes || abs_pitch > CAMERA_MAX_SOURCE_BYTES) return 0;
    if ((uint64_t)height > CAMERA_MAX_SOURCE_BYTES / abs_pitch) return 0;
    uint32_t dest_w = 0;
    uint32_t dest_h = 0;
    uint32_t offset_x = 0;
    uint32_t offset_y = 0;
    if (!fit_extent(width, height, &dest_w, &dest_h, &offset_x, &offset_y)) return 0;
    clear_rgba(out);
    uint32_t *x_map = (uint32_t *)malloc((size_t)dest_w * sizeof(uint32_t));
    if (!x_map) return 0;
    for (uint32_t dx = 0; dx < dest_w; dx++) {
        uint64_t sx = (((uint64_t)2u * dx + 1u) * width) / ((uint64_t)2u * dest_w);
        if (sx >= width) sx = width - 1u;
        x_map[dx] = (uint32_t)sx;
    }
    for (uint32_t dy = 0; dy < dest_h; dy++) {
        uint64_t sy = (((uint64_t)2u * dy + 1u) * height) / ((uint64_t)2u * dest_h);
        if (sy >= height) sy = height - 1u;
        const uint8_t *row;
        if (signed_pitch >= 0) {
            row = data + (uint64_t)sy * abs_pitch;
        } else {
            row = data - (uint64_t)sy * abs_pitch;
        }
        uint8_t *dest = out + ((uint64_t)(offset_y + dy) * CAMERA_WIDTH + offset_x) * 4u;
        for (uint32_t dx = 0; dx < dest_w; dx++) {
            const uint8_t *pixel = row + (uint64_t)x_map[dx] * 4u;
            uint8_t *dst = dest + (uint64_t)dx * 4u;
            dst[0] = pixel[2];
            dst[1] = pixel[1];
            dst[2] = pixel[0];
            dst[3] = 255u;
        }
    }
    free(x_map);
    return 1;
}
#endif

static int test_test_mode(int32_t test_mode)
{
    if (test_mode > 0) return test_mode == 2 ? 2 : 1;
    if (test_mode != -1) return 0;
#ifdef _WIN32
    char value[16];
    DWORD length = GetEnvironmentVariableA("HEARTH_CAMERA_TEST", value, (DWORD)sizeof(value));
    if (length == 0 || length >= sizeof(value)) return 0;
    return strcmp(value, "2") == 0 ? 2 : 1;
#else
    const char *value = getenv("HEARTH_CAMERA_TEST");
    if (!value || value[0] == 0) return 0;
    return strcmp(value, "2") == 0 ? 2 : 1;
#endif
}

static void synthetic_fill(CameraCapture *capture, uint8_t *rgba, uint64_t rgba_len)
{
    if (rgba_len != CAMERA_RGBA_BYTES) return;
    uint64_t now = camera_now_ns();
    uint64_t elapsed = now > capture->test_start_ns ? now - capture->test_start_ns : 0u;
    uint64_t ms = elapsed / 1000000ull;
    uint8_t base_r = capture->test_palette == 2 ? 90u : 220u;
    uint8_t base_g = capture->test_palette == 2 ? 40u : 40u;
    uint8_t base_b = capture->test_palette == 2 ? 180u : 140u;
    uint32_t bar_x = (uint32_t)((ms / 18u) % CAMERA_WIDTH);
    uint32_t bar_y = (uint32_t)((ms / 27u) % CAMERA_HEIGHT);
    uint32_t pulse = (uint32_t)((ms / 40u) % 256u);
    uint8_t pulse_r = capture->test_palette == 2 ? (uint8_t)(120u + pulse / 4u) : (uint8_t)(240u);
    uint8_t pulse_g = capture->test_palette == 2 ? (uint8_t)(70u + pulse / 2u) : (uint8_t)(70u + pulse / 3u);
    uint8_t pulse_b = capture->test_palette == 2 ? (uint8_t)(210u) : (uint8_t)(165u);
    for (uint32_t y = 0; y < CAMERA_HEIGHT; y++) {
        uint8_t *row = rgba + (uint64_t)y * CAMERA_WIDTH * 4u;
        int in_bar_y = y >= bar_y && y < bar_y + 72u;
        for (uint32_t x = 0; x < CAMERA_WIDTH; x++) {
            uint8_t *pixel = row + (uint64_t)x * 4u;
            int in_bar_x = x >= bar_x && x < bar_x + 96u;
            int in_patch = x < 360u && y < 210u;
            if (in_bar_x || in_bar_y) {
                pixel[0] = 255u;
                pixel[1] = 255u;
                pixel[2] = 255u;
            } else if (in_patch) {
                pixel[0] = pulse_r;
                pixel[1] = pulse_g;
                pixel[2] = pulse_b;
            } else {
                pixel[0] = base_r;
                pixel[1] = base_g;
                pixel[2] = base_b;
            }
            pixel[3] = 255u;
        }
    }
}

uint64_t hearth_camera_list(uint8_t *out, uint64_t len, int32_t test_mode)
{
    if (!out || len < 12u) return 0u;
    if (len > CAMERA_LIST_BYTES) len = CAMERA_LIST_BYTES;
    uint64_t offset = 0;
    uint64_t count = 0;
    int mode = test_test_mode(test_mode);
    if (mode != 0) {
        append_source(out, len, &offset, &count, CAMERA_TEST_ID, "Test pattern", 12u);
    }
#ifndef _WIN32
    for (uint32_t index = 0; index < CAMERA_MAX_SOURCES; index++) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/video%u", index);
        int fd = open(path, O_RDWR | O_NONBLOCK);
        if (fd < 0) continue;
        struct v4l2_capability cap;
        memset(&cap, 0, sizeof(cap));
        if (ioctl(fd, VIDIOC_QUERYCAP, &cap) != 0) {
            close(fd);
            continue;
        }
        uint32_t caps = cap.capabilities;
        if ((caps & V4L2_CAP_DEVICE_CAPS) != 0) caps = cap.device_caps;
        if ((caps & V4L2_CAP_VIDEO_CAPTURE) == 0 || (caps & V4L2_CAP_STREAMING) == 0) {
            close(fd);
            continue;
        }
        char name[CAMERA_MAX_NAME + 1];
        size_t raw_len = 0;
        while (raw_len < sizeof(cap.card) && cap.card[raw_len] != 0) raw_len += 1;
        size_t name_len = clean_name(cap.card, raw_len, name, sizeof(name));
        if (name_len == 0) {
            snprintf(name, sizeof(name), "Camera %u", index + 1u);
            name_len = strlen(name);
        }
        append_source(out, len, &offset, &count, (uint64_t)index + 1u, name, name_len);
        close(fd);
    }
#else
    IMFAttributes *attributes = NULL;
    IMFActivate **activates = NULL;
    UINT32 activate_count = 0;
    if (camera_mf_ready()) {
        if (SUCCEEDED(MFCreateAttributes(&attributes, 1))) {
            if (SUCCEEDED(attributes->lpVtbl->SetGUID(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID))) {
                if (SUCCEEDED(MFEnumDeviceSources(attributes, &activates, &activate_count))) {
                    for (UINT32 i = 0; i < activate_count && count < CAMERA_MAX_SOURCES; i++) {
                        LPWSTR wide = NULL;
                        UINT32 wide_len = 0;
                        HRESULT hr = activates[i]->lpVtbl->GetAllocatedString(activates[i], &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &wide, &wide_len);
                        if (FAILED(hr)) {
                            hr = activates[i]->lpVtbl->GetAllocatedString(activates[i], &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &wide, &wide_len);
                        }
                        char name[CAMERA_MAX_NAME + 1];
                        size_t name_len = 0;
                        if (SUCCEEDED(hr) && wide && wide_len > 0) {
                            char utf8[CAMERA_MAX_NAME * 4 + 1];
                            int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, (int)wide_len, utf8, (int)sizeof(utf8), NULL, NULL);
                            if (bytes > 0) {
                                name_len = clean_name((const uint8_t *)utf8, (size_t)bytes, name, sizeof(name));
                            }
                            CoTaskMemFree(wide);
                        }
                        if (name_len == 0) {
                            snprintf(name, sizeof(name), "Camera %u", i + 1u);
                            name_len = strlen(name);
                        }
                        append_source(out, len, &offset, &count, (uint64_t)i + 1u, name, name_len);
                    }
                }
            }
            attributes->lpVtbl->Release(attributes);
        }
        if (activates) {
            for (UINT32 i = 0; i < activate_count; i++) activates[i]->lpVtbl->Release(activates[i]);
            CoTaskMemFree(activates);
        }
    }
#endif
    return offset;
}

static void camera_capture_free(CameraCapture *capture)
{
    if (!capture) return;
    if (capture->synthetic) {
#ifndef _WIN32
        if (capture->fd >= 0) close(capture->fd);
        capture->fd = -1;
#endif
        free(capture);
        return;
    }
#ifndef _WIN32
    uint32_t type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (capture->fd >= 0) {
        ioctl(capture->fd, VIDIOC_STREAMOFF, &type);
        for (uint32_t i = 0; i < capture->buffer_count && i < CAMERA_MAX_BUFFERS; i++) {
            if (capture->buffers[i] && capture->buffers[i] != MAP_FAILED) {
                munmap(capture->buffers[i], capture->buffer_lengths[i]);
            }
        }
        close(capture->fd);
    }
#else
    if (capture->reader) capture->reader->lpVtbl->Release(capture->reader);
    if (capture->source) capture->source->lpVtbl->Release(capture->source);
#endif
    free(capture);
}

static void camera_capture_close(CameraCapture *capture)
{
    if (!capture) return;
    camera_capture_free(capture);
    atomic_fetch_sub_explicit(&camera_open_handles, 1, memory_order_acq_rel);
}

static uint64_t camera_register(CameraCapture *capture)
{
    uint64_t handle = media_register(capture, CAPTURE);
    if (handle == 0u) {
        camera_capture_free(capture);
        return 0u;
    }
    atomic_fetch_add_explicit(&camera_open_handles, 1, memory_order_acq_rel);
    return handle;
}

#ifndef _WIN32
static uint64_t camera_open_linux(uint64_t id, int32_t test_mode)
{
    int mode = test_test_mode(test_mode);
    if (id == CAMERA_TEST_ID && mode != 0) {
        CameraCapture *capture = (CameraCapture *)calloc(1u, sizeof(*capture));
        if (!capture) return 0u;
        capture->synthetic = 1;
        capture->test_start_ns = camera_now_ns();
        capture->test_palette = mode;
        capture->fd = -1;
        int marker = (int)syscall(SYS_memfd_create, "hearth-camera-test", 1u);
        if (marker >= 0) capture->fd = marker;
        return camera_register(capture);
    }
    if (id == 0 || id > CAMERA_MAX_SOURCES) return 0u;
    char path[32];
    snprintf(path, sizeof(path), "/dev/video%llu", (unsigned long long)(id - 1u));
    int fd = open(path, O_RDWR | O_NONBLOCK);
    if (fd < 0) return 0u;
    struct v4l2_capability cap;
    memset(&cap, 0, sizeof(cap));
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap) != 0) {
        close(fd);
        return 0u;
    }
    uint32_t caps = cap.capabilities;
    if ((caps & V4L2_CAP_DEVICE_CAPS) != 0) caps = cap.device_caps;
    if ((caps & V4L2_CAP_VIDEO_CAPTURE) == 0 || (caps & V4L2_CAP_STREAMING) == 0) {
        close(fd);
        return 0u;
    }
    struct v4l2_format fmt;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    fmt.fmt.pix.width = CAMERA_WIDTH;
    fmt.fmt.pix.height = CAMERA_HEIGHT;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
    fmt.fmt.pix.field = V4L2_FIELD_ANY;
    int format_ok = ioctl(fd, VIDIOC_S_FMT, &fmt) == 0
        && fmt.fmt.pix.pixelformat == V4L2_PIX_FMT_YUYV
        && fmt.fmt.pix.width >= 2u && fmt.fmt.pix.height >= 1u;
    if (!format_ok) {
        memset(&fmt, 0, sizeof(fmt));
        fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        fmt.fmt.pix.width = 640u;
        fmt.fmt.pix.height = 480u;
        fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
        fmt.fmt.pix.field = V4L2_FIELD_ANY;
        format_ok = ioctl(fd, VIDIOC_S_FMT, &fmt) == 0 && fmt.fmt.pix.pixelformat == V4L2_PIX_FMT_YUYV;
    }
    if (!format_ok) {
        close(fd);
        return 0u;
    }
    uint32_t width = fmt.fmt.pix.width;
    uint32_t height = fmt.fmt.pix.height;
    uint32_t bytesperline = fmt.fmt.pix.bytesperline;
    uint32_t sizeimage = fmt.fmt.pix.sizeimage;
    if (width == 0 || height == 0 || width > CAMERA_MAX_DIM || height > CAMERA_MAX_DIM || (width & 1u) != 0) {
        close(fd);
        return 0u;
    }
    if (bytesperline == 0) bytesperline = width * 2u;
    if (sizeimage == 0) sizeimage = (uint32_t)((uint64_t)width * 2u * height);
    uint64_t min_stride = (uint64_t)width * 2u;
    if (bytesperline < min_stride || bytesperline > CAMERA_MAX_SOURCE_BYTES) {
        close(fd);
        return 0u;
    }
    if ((uint64_t)height > CAMERA_MAX_SOURCE_BYTES / bytesperline) {
        close(fd);
        return 0u;
    }
    if (sizeimage < (uint64_t)bytesperline * height || sizeimage > CAMERA_MAX_SOURCE_BYTES) {
        close(fd);
        return 0u;
    }
    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = CAMERA_MAX_BUFFERS;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &req) != 0 || req.count == 0 || req.count > CAMERA_MAX_BUFFERS) {
        close(fd);
        return 0u;
    }
    CameraCapture *capture = (CameraCapture *)calloc(1u, sizeof(*capture));
    if (!capture) {
        close(fd);
        return 0u;
    }
    capture->synthetic = 0;
    capture->fd = fd;
    capture->width = width;
    capture->height = height;
    capture->bytesperline = bytesperline;
    capture->sizeimage = sizeimage;
    capture->pixelformat = fmt.fmt.pix.pixelformat;
    capture->buffer_count = req.count;
    for (uint32_t i = 0; i < capture->buffer_count; i++) {
        struct v4l2_buffer buffer;
        memset(&buffer, 0, sizeof(buffer));
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = i;
        if (ioctl(fd, VIDIOC_QUERYBUF, &buffer) != 0 || buffer.length == 0 || buffer.length > CAMERA_MAX_SOURCE_BYTES) {
            camera_capture_free(capture);
            return 0u;
        }
        void *mapped = mmap(NULL, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)buffer.m.offset);
        if (mapped == MAP_FAILED) {
            camera_capture_free(capture);
            return 0u;
        }
        capture->buffers[i] = mapped;
        capture->buffer_lengths[i] = buffer.length;
    }
    for (uint32_t i = 0; i < capture->buffer_count; i++) {
        struct v4l2_buffer buffer;
        memset(&buffer, 0, sizeof(buffer));
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = i;
        if (ioctl(fd, VIDIOC_QBUF, &buffer) != 0) {
            camera_capture_free(capture);
            return 0u;
        }
    }
    uint32_t type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_STREAMON, &type) != 0) {
        camera_capture_free(capture);
        return 0u;
    }
    uint64_t handle = camera_register(capture);
    if (handle == 0u) return 0u;
    return handle;
}

static int32_t camera_grab_linux(CameraCapture *capture, uint8_t *rgba, uint64_t rgba_len)
{
    if (capture->synthetic) {
        if (!rgba || rgba_len != CAMERA_RGBA_BYTES) return 0;
        synthetic_fill(capture, rgba, rgba_len);
        return 1;
    }
    if (!rgba || rgba_len != CAMERA_RGBA_BYTES) return 0;
    struct pollfd descriptor;
    descriptor.fd = capture->fd;
    descriptor.events = POLLIN;
    descriptor.revents = 0;
    int ready = poll(&descriptor, 1, 0);
    if (ready == 0) return -1;
    if (ready < 0) return errno == EINTR ? -1 : 0;
    if ((descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) return 0;
    struct v4l2_buffer buffer;
    memset(&buffer, 0, sizeof(buffer));
    buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buffer.memory = V4L2_MEMORY_MMAP;
    if (ioctl(capture->fd, VIDIOC_DQBUF, &buffer) != 0) {
        if (errno == EAGAIN || errno == EINTR) return -1;
        return 0;
    }
    uint32_t index = buffer.index;
    if (index >= capture->buffer_count || !capture->buffers[index] || buffer.bytesused > capture->buffer_lengths[index]) {
        return 0;
    }
    int result = 0;
    if ((buffer.flags & V4L2_BUF_FLAG_ERROR) != 0) {
        result = -1;
    } else if (buffer.bytesused >= (uint64_t)capture->bytesperline * capture->height) {
        const uint8_t *source = (const uint8_t *)capture->buffers[index];
        if (convert_yuyv_scaled(source, buffer.bytesused, capture->width, capture->height, capture->bytesperline, rgba, rgba_len)) {
            result = 1;
        }
    }
    struct v4l2_buffer requeue;
    memset(&requeue, 0, sizeof(requeue));
    requeue.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    requeue.memory = V4L2_MEMORY_MMAP;
    requeue.index = index;
    if (ioctl(capture->fd, VIDIOC_QBUF, &requeue) != 0) return 0;
    return result;
}
#else
static int camera_mf_ready(void)
{
    static atomic_int state = 0;
    if (atomic_load_explicit(&state, memory_order_acquire) == 2) return 1;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    int expected = 0;
    if (atomic_compare_exchange_strong_explicit(&state, &expected, 1, memory_order_acq_rel, memory_order_acquire)) {
        if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL))) {
            atomic_store_explicit(&state, 0, memory_order_release);
            return 0;
        }
        atomic_store_explicit(&state, 2, memory_order_release);
        return 1;
    }
    while (atomic_load_explicit(&state, memory_order_acquire) == 1) Sleep(0);
    return atomic_load_explicit(&state, memory_order_acquire) == 2;
}

static int camera_mf_dimensions(CameraCapture *capture)
{
    IMFMediaType *type = NULL;
    if (!capture->reader) return 0;
    if (FAILED(capture->reader->lpVtbl->GetCurrentMediaType(capture->reader, MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type)) || !type) return 0;
    UINT64 frame_size = 0;
    HRESULT hr = type->lpVtbl->GetUINT64(type, &MF_MT_FRAME_SIZE, &frame_size);
    GUID subtype;
    HRESULT subtype_hr = type->lpVtbl->GetGUID(type, &MF_MT_SUBTYPE, &subtype);
    UINT32 stored_stride = 0;
    HRESULT stride_hr = type->lpVtbl->GetUINT32(type, &MF_MT_DEFAULT_STRIDE, &stored_stride);
    type->lpVtbl->Release(type);
    if (FAILED(hr) || FAILED(subtype_hr) || memcmp(&subtype, &MFVideoFormat_RGB32, sizeof(GUID)) != 0) return 0;
    uint32_t width = (uint32_t)(frame_size >> 32);
    uint32_t height = (uint32_t)(frame_size & 0xffffffffu);
    if (width == 0 || height == 0 || width > CAMERA_MAX_DIM || height > CAMERA_MAX_DIM) return 0;
    capture->width = width;
    capture->height = height;
    capture->default_stride = SUCCEEDED(stride_hr) ? (int32_t)stored_stride : (int32_t)(width * 4u);
    return 1;
}

static uint64_t camera_open_windows(uint64_t id, int32_t test_mode)
{
    int mode = test_test_mode(test_mode);
    if (id == CAMERA_TEST_ID && mode != 0) {
        CameraCapture *capture = (CameraCapture *)calloc(1u, sizeof(*capture));
        if (!capture) return 0u;
        capture->synthetic = 1;
        capture->test_start_ns = camera_now_ns();
        capture->test_palette = mode;
        return camera_register(capture);
    }
    if (id == 0 || id > CAMERA_MAX_SOURCES) return 0u;
    if (!camera_mf_ready()) return 0u;
    IMFAttributes *attributes = NULL;
    IMFActivate **activates = NULL;
    UINT32 activate_count = 0;
    if (FAILED(MFCreateAttributes(&attributes, 1)) || !attributes) return 0u;
    HRESULT hr = attributes->lpVtbl->SetGUID(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (SUCCEEDED(hr)) {
        hr = MFEnumDeviceSources(attributes, &activates, &activate_count);
    }
    attributes->lpVtbl->Release(attributes);
    if (FAILED(hr) || !activates || id > activate_count) {
        if (activates) {
            for (UINT32 i = 0; i < activate_count; i++) activates[i]->lpVtbl->Release(activates[i]);
            CoTaskMemFree(activates);
        }
        return 0u;
    }
    IMFActivate *chosen = activates[id - 1u];
    chosen->lpVtbl->AddRef(chosen);
    for (UINT32 i = 0; i < activate_count; i++) activates[i]->lpVtbl->Release(activates[i]);
    CoTaskMemFree(activates);
    IMFMediaSource *source = NULL;
    hr = chosen->lpVtbl->ActivateObject(chosen, &IID_IMFMediaSource, (void **)&source);
    chosen->lpVtbl->Release(chosen);
    if (FAILED(hr) || !source) return 0u;
    IMFAttributes *reader_attributes = NULL;
    if (FAILED(MFCreateAttributes(&reader_attributes, 1)) || !reader_attributes) {
        source->lpVtbl->Release(source);
        return 0u;
    }
    reader_attributes->lpVtbl->SetUINT32(reader_attributes, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    IMFSourceReader *reader = NULL;
    hr = MFCreateSourceReaderFromMediaSource(source, reader_attributes, &reader);
    reader_attributes->lpVtbl->Release(reader_attributes);
    if (FAILED(hr) || !reader) {
        source->lpVtbl->Release(source);
        return 0u;
    }
    IMFMediaType *media_type = NULL;
    hr = MFCreateMediaType(&media_type);
    if (SUCCEEDED(hr) && media_type) {
        media_type->lpVtbl->SetGUID(media_type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        media_type->lpVtbl->SetGUID(media_type, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
        UINT64 frame_size = ((UINT64)CAMERA_WIDTH << 32) | CAMERA_HEIGHT;
        media_type->lpVtbl->SetUINT64(media_type, &MF_MT_FRAME_SIZE, frame_size);
        hr = reader->lpVtbl->SetCurrentMediaType(reader, MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, media_type);
        if (FAILED(hr)) {
            media_type->lpVtbl->Release(media_type);
            media_type = NULL;
            if (SUCCEEDED(MFCreateMediaType(&media_type)) && media_type) {
                media_type->lpVtbl->SetGUID(media_type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
                media_type->lpVtbl->SetGUID(media_type, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
                hr = reader->lpVtbl->SetCurrentMediaType(reader, MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, media_type);
            }
        }
        if (media_type) media_type->lpVtbl->Release(media_type);
    }
    if (FAILED(hr)) {
        reader->lpVtbl->Release(reader);
        source->lpVtbl->Release(source);
        return 0u;
    }
    CameraCapture *capture = (CameraCapture *)calloc(1u, sizeof(*capture));
    if (!capture) {
        reader->lpVtbl->Release(reader);
        source->lpVtbl->Release(source);
        return 0u;
    }
    capture->synthetic = 0;
    capture->reader = reader;
    capture->source = source;
    if (!camera_mf_dimensions(capture)) {
        camera_capture_free(capture);
        return 0u;
    }
    return camera_register(capture);
}

static int32_t camera_grab_windows(CameraCapture *capture, uint8_t *rgba, uint64_t rgba_len)
{
    if (capture->synthetic) {
        if (!rgba || rgba_len != CAMERA_RGBA_BYTES) return 0;
        synthetic_fill(capture, rgba, rgba_len);
        return 1;
    }
    if (!rgba || rgba_len != CAMERA_RGBA_BYTES || !capture->reader) return 0;
    DWORD stream_index = 0;
    DWORD sample_flags = 0;
    LONGLONG timestamp = 0;
    IMFSample *sample = NULL;
    HRESULT hr = capture->reader->lpVtbl->ReadSample(capture->reader, MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &stream_index, &sample_flags, &timestamp, &sample);
    if (FAILED(hr)) {
        if (sample) sample->lpVtbl->Release(sample);
        return 0;
    }
    if ((sample_flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
        if (sample) sample->lpVtbl->Release(sample);
        return 0;
    }
    if ((sample_flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0) {
        if (!camera_mf_dimensions(capture)) {
            if (sample) sample->lpVtbl->Release(sample);
            return 0;
        }
    }
    if (!sample) return -1;
    IMFMediaBuffer *buffer = NULL;
    hr = sample->lpVtbl->GetBufferByIndex(sample, 0, &buffer);
    if (FAILED(hr) || !buffer) {
        sample->lpVtbl->Release(sample);
        return 0;
    }
    int32_t result = 0;
    IMF2DBuffer *buffer2d = NULL;
    if (SUCCEEDED(buffer->lpVtbl->QueryInterface(buffer, &IID_IMF2DBuffer, (void **)&buffer2d)) && buffer2d) {
        BYTE *scanline = NULL;
        LONG pitch = 0;
        if (SUCCEEDED(buffer2d->lpVtbl->Lock2D(buffer2d, &scanline, &pitch)) && scanline) {
            if (convert_rgb32_scaled(scanline, capture->width, capture->height, pitch, rgba, rgba_len)) result = 1;
            buffer2d->lpVtbl->Unlock2D(buffer2d);
        }
        buffer2d->lpVtbl->Release(buffer2d);
    } else {
        BYTE *data = NULL;
        DWORD max_length = 0;
        DWORD current_length = 0;
        if (SUCCEEDED(buffer->lpVtbl->Lock(buffer, &data, &max_length, &current_length)) && data) {
            int32_t pitch = capture->default_stride;
            uint64_t abs_pitch = pitch < 0 ? (uint64_t)(-(int64_t)pitch) : (uint64_t)pitch;
            uint64_t needed = abs_pitch * capture->height;
            if (current_length >= needed && max_length >= needed) {
                const uint8_t *scanline = data;
                if (pitch < 0) scanline = data + (uint64_t)(-(int64_t)pitch) * (capture->height - 1u);
                if (convert_rgb32_scaled(scanline, capture->width, capture->height, pitch, rgba, rgba_len)) result = 1;
            }
            buffer->lpVtbl->Unlock(buffer);
        }
    }
    buffer->lpVtbl->Release(buffer);
    sample->lpVtbl->Release(sample);
    return result;
}
#endif

uint64_t hearth_camera_open(uint64_t id, int32_t test_mode)
{
#ifdef _WIN32
    return camera_open_windows(id, test_mode);
#else
    return camera_open_linux(id, test_mode);
#endif
}

int32_t hearth_camera_grab(uint64_t handle, uint8_t *rgba, uint64_t rgba_len)
{
    MediaSlot *slot = media_acquire(handle, CAPTURE);
    if (!slot) return 0;
    CameraCapture *capture = (CameraCapture *)slot->ptr;
#ifdef _WIN32
    int32_t result = camera_grab_windows(capture, rgba, rgba_len);
#else
    int32_t result = camera_grab_linux(capture, rgba, rgba_len);
#endif
    media_release(slot);
    return result;
}

void hearth_camera_close(uint64_t handle)
{
    if (handle == 0u) return;
    CameraCapture *capture = (CameraCapture *)media_remove(handle, CAPTURE);
    if (!capture) return;
    camera_capture_close(capture);
}

uint32_t hearth_camera_active(void)
{
    int value = atomic_load_explicit(&camera_open_handles, memory_order_acquire);
    return value > 0 ? (uint32_t)value : 0u;
}

int32_t hearth_camera_convert_yuyv(const uint8_t *yuyv, uint64_t yuyv_len, uint32_t width, uint32_t height, uint32_t stride, uint8_t *rgba, uint64_t rgba_len)
{
    return convert_yuyv_scaled(yuyv, yuyv_len, width, height, stride, rgba, rgba_len);
}
