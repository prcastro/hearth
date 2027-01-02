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
#define CAMERA_BUFFERS 4u
#define CAMERA_MAX_BUFFERS 32u
#define CAMERA_TEST_ID 0x5445535400000001ull
#define CAMERA_LIST_BYTES 16384u

static atomic_int camera_open_handles = 0;

#ifdef _WIN32
typedef struct CameraReader CameraReader;

typedef struct {
    int com;
    int started;
} CameraSession;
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
    uint32_t buffer_count;
    void *buffers[CAMERA_MAX_BUFFERS];
    size_t buffer_lengths[CAMERA_MAX_BUFFERS];
#else
    CameraSession session;
    IMFSourceReader *reader;
    IMFMediaSource *source;
    CameraReader *callback;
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

static uint64_t camera_hash(uint64_t hash, const void *data, size_t length)
{
    const uint8_t *bytes = (const uint8_t *)data;
    for (size_t i = 0; i < length; i++) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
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

#ifndef _WIN32
static int camera_ioctl(int fd, unsigned long request, void *argument)
{
    int result;
    do {
        result = ioctl(fd, request, argument);
    } while (result != 0 && errno == EINTR);
    return result;
}

static int camera_open_node(uint32_t index, struct v4l2_capability *cap)
{
    char path[32];
    snprintf(path, sizeof(path), "/dev/video%u", index);
    int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    memset(cap, 0, sizeof(*cap));
    if (camera_ioctl(fd, VIDIOC_QUERYCAP, cap) == 0) {
        uint32_t caps = (cap->capabilities & V4L2_CAP_DEVICE_CAPS) != 0 ? cap->device_caps : cap->capabilities;
        if ((caps & V4L2_CAP_VIDEO_CAPTURE) != 0 && (caps & V4L2_CAP_STREAMING) != 0) return fd;
    }
    close(fd);
    return -1;
}

static uint64_t camera_node_id(uint32_t index, const struct v4l2_capability *cap)
{
    uint64_t hash = 14695981039346656037ull;
    hash = camera_hash(hash, cap->driver, strnlen((const char *)cap->driver, sizeof(cap->driver)));
    hash = camera_hash(hash, cap->card, strnlen((const char *)cap->card, sizeof(cap->card)));
    hash = camera_hash(hash, cap->bus_info, strnlen((const char *)cap->bus_info, sizeof(cap->bus_info)));
    return ((hash & 0xffffffffull) << 8) | (index + 1u);
}
#else
static struct {
    HRESULT(WINAPI *startup)(ULONG, DWORD);
    HRESULT(WINAPI *shutdown)(void);
    HRESULT(WINAPI *attributes)(IMFAttributes **, UINT32);
    HRESULT(WINAPI *media_type)(IMFMediaType **);
    HRESULT(WINAPI *stride)(DWORD, DWORD, LONG *);
    HRESULT(WINAPI *devices)(IMFAttributes *, IMFActivate ***, UINT32 *);
    HRESULT(WINAPI *reader)(IMFMediaSource *, IMFAttributes *, IMFSourceReader **);
    int ready;
} camera_mf;

static INIT_ONCE camera_mf_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK camera_mf_load(PINIT_ONCE once, PVOID parameter, PVOID *context)
{
    (void)once;
    (void)parameter;
    (void)context;
    HMODULE platform = LoadLibraryExW(L"mfplat.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE capture = LoadLibraryExW(L"mf.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE reading = LoadLibraryExW(L"mfreadwrite.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!platform || !capture || !reading) return TRUE;
    camera_mf.startup = (HRESULT(WINAPI *)(ULONG, DWORD))(void *)GetProcAddress(platform, "MFStartup");
    camera_mf.shutdown = (HRESULT(WINAPI *)(void))(void *)GetProcAddress(platform, "MFShutdown");
    camera_mf.attributes = (HRESULT(WINAPI *)(IMFAttributes **, UINT32))(void *)GetProcAddress(platform, "MFCreateAttributes");
    camera_mf.media_type = (HRESULT(WINAPI *)(IMFMediaType **))(void *)GetProcAddress(platform, "MFCreateMediaType");
    camera_mf.stride = (HRESULT(WINAPI *)(DWORD, DWORD, LONG *))(void *)GetProcAddress(platform, "MFGetStrideForBitmapInfoHeader");
    camera_mf.devices = (HRESULT(WINAPI *)(IMFAttributes *, IMFActivate ***, UINT32 *))(void *)GetProcAddress(capture, "MFEnumDeviceSources");
    camera_mf.reader = (HRESULT(WINAPI *)(IMFMediaSource *, IMFAttributes *, IMFSourceReader **))(void *)GetProcAddress(reading, "MFCreateSourceReaderFromMediaSource");
    camera_mf.ready = camera_mf.startup && camera_mf.shutdown && camera_mf.attributes && camera_mf.media_type && camera_mf.devices && camera_mf.reader;
    return TRUE;
}

static void camera_session_end(CameraSession *session)
{
    if (session->started) camera_mf.shutdown();
    if (session->com) CoUninitialize();
    session->started = 0;
    session->com = 0;
}

static int camera_session_begin(CameraSession *session)
{
    session->com = 0;
    session->started = 0;
    if (!InitOnceExecuteOnce(&camera_mf_once, camera_mf_load, NULL, NULL) || !camera_mf.ready) return 0;
    session->com = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
    session->started = SUCCEEDED(camera_mf.startup(MF_VERSION, MFSTARTUP_FULL));
    if (session->started) return 1;
    camera_session_end(session);
    return 0;
}

static void camera_devices_free(IMFActivate **devices, UINT32 count)
{
    if (!devices) return;
    for (UINT32 i = 0; i < count; i++) devices[i]->lpVtbl->Release(devices[i]);
    CoTaskMemFree(devices);
}

static IMFActivate **camera_devices(UINT32 *count)
{
    IMFAttributes *attributes = NULL;
    IMFActivate **devices = NULL;
    *count = 0;
    if (FAILED(camera_mf.attributes(&attributes, 1)) || !attributes) return NULL;
    HRESULT hr = attributes->lpVtbl->SetGUID(attributes, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (SUCCEEDED(hr)) hr = camera_mf.devices(attributes, &devices, count);
    attributes->lpVtbl->Release(attributes);
    if (SUCCEEDED(hr)) return devices;
    *count = 0;
    return NULL;
}

static uint64_t camera_device_id(IMFActivate *device)
{
    LPWSTR link = NULL;
    UINT32 length = 0;
    if (FAILED(device->lpVtbl->GetAllocatedString(device, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &link, &length)) || !link) return 0u;
    uint64_t id = length == 0 ? 0u : camera_hash(14695981039346656037ull, link, (size_t)length * sizeof(WCHAR));
    CoTaskMemFree(link);
    return id == CAMERA_TEST_ID ? 0u : id;
}

static size_t camera_device_name(IMFActivate *device, char *name, size_t capacity)
{
    LPWSTR wide = NULL;
    UINT32 length = 0;
    size_t written = 0;
    if (FAILED(device->lpVtbl->GetAllocatedString(device, &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &wide, &length)) || !wide) return 0;
    if (length > CAMERA_MAX_NAME) length = CAMERA_MAX_NAME;
    char utf8[CAMERA_MAX_NAME * 4 + 1];
    int bytes = length == 0 ? 0 : WideCharToMultiByte(CP_UTF8, 0, wide, (int)length, utf8, (int)sizeof(utf8), NULL, NULL);
    if (bytes > 0) written = clean_name((const uint8_t *)utf8, (size_t)bytes, name, capacity);
    CoTaskMemFree(wide);
    return written;
}
#endif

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
        struct v4l2_capability cap;
        int fd = camera_open_node(index, &cap);
        if (fd < 0) continue;
        close(fd);
        char name[CAMERA_MAX_NAME + 1];
        size_t name_len = clean_name(cap.card, strnlen((const char *)cap.card, sizeof(cap.card)), name, sizeof(name));
        if (name_len == 0) name_len = (size_t)snprintf(name, sizeof(name), "Camera %u", index + 1u);
        append_source(out, len, &offset, &count, camera_node_id(index, &cap), name, name_len);
    }
#else
    CameraSession session;
    if (camera_session_begin(&session)) {
        UINT32 device_count = 0;
        IMFActivate **devices = camera_devices(&device_count);
        for (UINT32 i = 0; devices && i < device_count; i++) {
            char name[CAMERA_MAX_NAME + 1];
            size_t name_len = camera_device_name(devices[i], name, sizeof(name));
            if (name_len == 0) name_len = (size_t)snprintf(name, sizeof(name), "Camera %u", i + 1u);
            append_source(out, len, &offset, &count, camera_device_id(devices[i]), name, name_len);
        }
        camera_devices_free(devices, device_count);
        camera_session_end(&session);
    }
#endif
    return offset;
}

#ifdef _WIN32
struct CameraReader {
    IMFSourceReaderCallback callback;
    atomic_long references;
    SRWLOCK lock;
    IMFSample *sample;
    int waiting;
    int failed;
    int closed;
    int type_changed;
};

static HRESULT STDMETHODCALLTYPE camera_reader_query(IMFSourceReaderCallback *self, REFIID id, void **object)
{
    if (!object) return E_POINTER;
    *object = NULL;
    if (!IsEqualIID(id, &IID_IUnknown) && !IsEqualIID(id, &IID_IMFSourceReaderCallback)) return E_NOINTERFACE;
    self->lpVtbl->AddRef(self);
    *object = self;
    return S_OK;
}

static ULONG STDMETHODCALLTYPE camera_reader_retain(IMFSourceReaderCallback *self)
{
    CameraReader *reader = (CameraReader *)self;
    return (ULONG)(atomic_fetch_add_explicit(&reader->references, 1, memory_order_relaxed) + 1);
}

static ULONG STDMETHODCALLTYPE camera_reader_release(IMFSourceReaderCallback *self)
{
    CameraReader *reader = (CameraReader *)self;
    long left = atomic_fetch_sub_explicit(&reader->references, 1, memory_order_acq_rel) - 1;
    if (left == 0) {
        if (reader->sample) reader->sample->lpVtbl->Release(reader->sample);
        free(reader);
    }
    return (ULONG)left;
}

static HRESULT STDMETHODCALLTYPE camera_reader_sample(IMFSourceReaderCallback *self, HRESULT status, DWORD stream, DWORD flags, LONGLONG timestamp, IMFSample *sample)
{
    (void)stream;
    (void)timestamp;
    CameraReader *reader = (CameraReader *)self;
    IMFSample *previous = NULL;
    AcquireSRWLockExclusive(&reader->lock);
    reader->waiting = 0;
    if (FAILED(status) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) != 0) reader->failed = 1;
    if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0) reader->type_changed = 1;
    if (sample && !reader->closed && !reader->failed) {
        previous = reader->sample;
        reader->sample = sample;
        sample->lpVtbl->AddRef(sample);
    }
    ReleaseSRWLockExclusive(&reader->lock);
    if (previous) previous->lpVtbl->Release(previous);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE camera_reader_flush(IMFSourceReaderCallback *self, DWORD stream)
{
    (void)self;
    (void)stream;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE camera_reader_event(IMFSourceReaderCallback *self, DWORD stream, IMFMediaEvent *event)
{
    (void)self;
    (void)stream;
    (void)event;
    return S_OK;
}

static IMFSourceReaderCallbackVtbl camera_reader_methods = {
    .QueryInterface = camera_reader_query,
    .AddRef = camera_reader_retain,
    .Release = camera_reader_release,
    .OnReadSample = camera_reader_sample,
    .OnFlush = camera_reader_flush,
    .OnEvent = camera_reader_event,
};

static CameraReader *camera_reader_new(void)
{
    CameraReader *reader = (CameraReader *)calloc(1u, sizeof(*reader));
    if (!reader) return NULL;
    reader->callback.lpVtbl = &camera_reader_methods;
    atomic_init(&reader->references, 1);
    InitializeSRWLock(&reader->lock);
    return reader;
}

static void camera_reader_close(CameraReader *reader)
{
    AcquireSRWLockExclusive(&reader->lock);
    IMFSample *sample = reader->sample;
    reader->sample = NULL;
    reader->closed = 1;
    ReleaseSRWLockExclusive(&reader->lock);
    if (sample) sample->lpVtbl->Release(sample);
}
#endif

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
        camera_ioctl(capture->fd, VIDIOC_STREAMOFF, &type);
        for (uint32_t i = 0; i < capture->buffer_count && i < CAMERA_MAX_BUFFERS; i++) {
            if (capture->buffers[i]) munmap(capture->buffers[i], capture->buffer_lengths[i]);
        }
        close(capture->fd);
    }
#else
    if (capture->callback) camera_reader_close(capture->callback);
    if (capture->source) capture->source->lpVtbl->Shutdown(capture->source);
    if (capture->reader) capture->reader->lpVtbl->Release(capture->reader);
    if (capture->source) capture->source->lpVtbl->Release(capture->source);
    if (capture->callback) capture->callback->callback.lpVtbl->Release(&capture->callback->callback);
    camera_session_end(&capture->session);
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
static int camera_format(CameraCapture *capture)
{
    static const uint32_t sizes[2][2] = {{CAMERA_WIDTH, CAMERA_HEIGHT}, {640u, 480u}};
    struct v4l2_format fmt;
    int found = 0;
    for (size_t i = 0; i < 2 && !found; i++) {
        memset(&fmt, 0, sizeof(fmt));
        fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        fmt.fmt.pix.width = sizes[i][0];
        fmt.fmt.pix.height = sizes[i][1];
        fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
        fmt.fmt.pix.field = V4L2_FIELD_ANY;
        found = camera_ioctl(capture->fd, VIDIOC_S_FMT, &fmt) == 0 && fmt.fmt.pix.pixelformat == V4L2_PIX_FMT_YUYV;
    }
    if (!found) return 0;
    uint32_t width = fmt.fmt.pix.width;
    uint32_t height = fmt.fmt.pix.height;
    if (width == 0 || height == 0 || width > CAMERA_MAX_DIM || height > CAMERA_MAX_DIM || (width & 1u) != 0) return 0;
    uint32_t stride = fmt.fmt.pix.bytesperline == 0 ? width * 2u : fmt.fmt.pix.bytesperline;
    if (stride < width * 2u || stride > CAMERA_MAX_SOURCE_BYTES / height) return 0;
    capture->width = width;
    capture->height = height;
    capture->bytesperline = stride;
    return 1;
}

static int camera_queue(int fd, uint32_t index)
{
    struct v4l2_buffer buffer;
    memset(&buffer, 0, sizeof(buffer));
    buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buffer.memory = V4L2_MEMORY_MMAP;
    buffer.index = index;
    return camera_ioctl(fd, VIDIOC_QBUF, &buffer) == 0;
}

static int camera_stream(CameraCapture *capture)
{
    struct v4l2_requestbuffers req;
    memset(&req, 0, sizeof(req));
    req.count = CAMERA_BUFFERS;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (camera_ioctl(capture->fd, VIDIOC_REQBUFS, &req) != 0 || req.count == 0 || req.count > CAMERA_MAX_BUFFERS) return 0;
    capture->buffer_count = req.count;
    for (uint32_t i = 0; i < capture->buffer_count; i++) {
        struct v4l2_buffer buffer;
        memset(&buffer, 0, sizeof(buffer));
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = i;
        if (camera_ioctl(capture->fd, VIDIOC_QUERYBUF, &buffer) != 0) return 0;
        if (buffer.length < (uint64_t)capture->bytesperline * capture->height || buffer.length > CAMERA_MAX_SOURCE_BYTES) return 0;
        void *mapped = mmap(NULL, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, capture->fd, (off_t)buffer.m.offset);
        if (mapped == MAP_FAILED) return 0;
        capture->buffers[i] = mapped;
        capture->buffer_lengths[i] = buffer.length;
        if (!camera_queue(capture->fd, i)) return 0;
    }
    uint32_t type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    return camera_ioctl(capture->fd, VIDIOC_STREAMON, &type) == 0;
}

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
    uint32_t number = (uint32_t)(id & 0xffu);
    if (number == 0 || number > CAMERA_MAX_SOURCES) return 0u;
    struct v4l2_capability cap;
    int fd = camera_open_node(number - 1u, &cap);
    if (fd < 0) return 0u;
    CameraCapture *capture = (CameraCapture *)calloc(1u, sizeof(*capture));
    if (!capture) {
        close(fd);
        return 0u;
    }
    capture->fd = fd;
    if (camera_node_id(number - 1u, &cap) != id || !camera_format(capture) || !camera_stream(capture)) {
        camera_capture_free(capture);
        return 0u;
    }
    return camera_register(capture);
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
    uint64_t frame_bytes = (uint64_t)capture->bytesperline * capture->height;
    int newest = -1;
    uint32_t newest_bytes = 0;
    for (uint32_t i = 0; i < capture->buffer_count; i++) {
        struct v4l2_buffer buffer;
        memset(&buffer, 0, sizeof(buffer));
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        if (camera_ioctl(capture->fd, VIDIOC_DQBUF, &buffer) != 0) {
            if (errno == EAGAIN) break;
            return 0;
        }
        if (buffer.index >= capture->buffer_count || buffer.bytesused > capture->buffer_lengths[buffer.index]) return 0;
        int usable = (buffer.flags & V4L2_BUF_FLAG_ERROR) == 0 && buffer.bytesused >= frame_bytes;
        uint32_t spare = buffer.index;
        if (usable) {
            uint32_t previous = (uint32_t)newest;
            int had_previous = newest >= 0;
            newest = (int)buffer.index;
            newest_bytes = buffer.bytesused;
            if (!had_previous) continue;
            spare = previous;
        }
        if (!camera_queue(capture->fd, spare)) return 0;
    }
    if (newest < 0) return -1;
    int converted = convert_yuyv_scaled((const uint8_t *)capture->buffers[newest], newest_bytes, capture->width, capture->height, capture->bytesperline, rgba, rgba_len);
    if (!camera_queue(capture->fd, (uint32_t)newest)) return 0;
    return converted;
}
#else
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
    LONG stride = (LONG)(width * 4u);
    if (SUCCEEDED(stride_hr)) {
        stride = (LONG)stored_stride;
    } else if (camera_mf.stride) {
        camera_mf.stride(MFVideoFormat_RGB32.Data1, width, &stride);
    }
    capture->default_stride = (int32_t)stride;
    return 1;
}

static int camera_reader_type(IMFSourceReader *reader, int sized)
{
    IMFMediaType *type = NULL;
    if (FAILED(camera_mf.media_type(&type)) || !type) return 0;
    HRESULT hr = type->lpVtbl->SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = type->lpVtbl->SetGUID(type, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
    if (SUCCEEDED(hr) && sized) hr = type->lpVtbl->SetUINT64(type, &MF_MT_FRAME_SIZE, ((UINT64)CAMERA_WIDTH << 32) | CAMERA_HEIGHT);
    if (SUCCEEDED(hr)) hr = reader->lpVtbl->SetCurrentMediaType(reader, MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, type);
    type->lpVtbl->Release(type);
    return SUCCEEDED(hr);
}

static int camera_activate(CameraCapture *capture, uint64_t id)
{
    UINT32 count = 0;
    IMFActivate **devices = camera_devices(&count);
    for (UINT32 i = 0; devices && i < count; i++) {
        if (camera_device_id(devices[i]) != id) continue;
        if (FAILED(devices[i]->lpVtbl->ActivateObject(devices[i], &IID_IMFMediaSource, (void **)&capture->source))) capture->source = NULL;
        break;
    }
    camera_devices_free(devices, count);
    return capture->source != NULL;
}

static int camera_start_reader(CameraCapture *capture)
{
    capture->callback = camera_reader_new();
    IMFAttributes *attributes = NULL;
    if (!capture->callback || FAILED(camera_mf.attributes(&attributes, 2)) || !attributes) return 0;
    HRESULT hr = attributes->lpVtbl->SetUINT32(attributes, &MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (SUCCEEDED(hr)) hr = attributes->lpVtbl->SetUnknown(attributes, &MF_SOURCE_READER_ASYNC_CALLBACK, (IUnknown *)&capture->callback->callback);
    if (SUCCEEDED(hr)) hr = camera_mf.reader(capture->source, attributes, &capture->reader);
    attributes->lpVtbl->Release(attributes);
    if (FAILED(hr) || !capture->reader) return 0;
    if (!camera_reader_type(capture->reader, 1) && !camera_reader_type(capture->reader, 0)) return 0;
    return camera_mf_dimensions(capture);
}

static uint64_t camera_open_windows(uint64_t id, int32_t test_mode)
{
    int mode = test_test_mode(test_mode);
    CameraCapture *capture = (CameraCapture *)calloc(1u, sizeof(*capture));
    if (!capture) return 0u;
    if (id == CAMERA_TEST_ID && mode != 0) {
        capture->synthetic = 1;
        capture->test_start_ns = camera_now_ns();
        capture->test_palette = mode;
        return camera_register(capture);
    }
    if (id == 0 || !camera_session_begin(&capture->session) || !camera_activate(capture, id) || !camera_start_reader(capture)) {
        camera_capture_free(capture);
        return 0u;
    }
    return camera_register(capture);
}

static int32_t camera_convert_sample(CameraCapture *capture, IMFSample *sample, uint8_t *rgba, uint64_t rgba_len)
{
    IMFMediaBuffer *buffer = NULL;
    if (FAILED(sample->lpVtbl->GetBufferByIndex(sample, 0, &buffer)) || !buffer) return 0;
    int32_t result = 0;
    IMF2DBuffer *planar = NULL;
    BYTE *data = NULL;
    if (SUCCEEDED(buffer->lpVtbl->QueryInterface(buffer, &IID_IMF2DBuffer, (void **)&planar)) && planar) {
        LONG pitch = 0;
        DWORD picture = 0;
        if (SUCCEEDED(planar->lpVtbl->GetContiguousLength(planar, &picture)) && picture >= (uint64_t)capture->width * capture->height * 4u
            && SUCCEEDED(planar->lpVtbl->Lock2D(planar, &data, &pitch))) {
            result = convert_rgb32_scaled(data, capture->width, capture->height, pitch, rgba, rgba_len);
            planar->lpVtbl->Unlock2D(planar);
        }
        planar->lpVtbl->Release(planar);
    } else {
        DWORD length = 0;
        if (SUCCEEDED(buffer->lpVtbl->Lock(buffer, &data, NULL, &length))) {
            int32_t pitch = capture->default_stride;
            uint64_t row = pitch < 0 ? (uint64_t)(-(int64_t)pitch) : (uint64_t)pitch;
            if (data && length >= row * capture->height) {
                const uint8_t *first = pitch < 0 ? data + row * (capture->height - 1u) : data;
                result = convert_rgb32_scaled(first, capture->width, capture->height, pitch, rgba, rgba_len);
            }
            buffer->lpVtbl->Unlock(buffer);
        }
    }
    buffer->lpVtbl->Release(buffer);
    return result;
}

static int32_t camera_grab_windows(CameraCapture *capture, uint8_t *rgba, uint64_t rgba_len)
{
    if (!rgba || rgba_len != CAMERA_RGBA_BYTES) return 0;
    if (capture->synthetic) {
        synthetic_fill(capture, rgba, rgba_len);
        return 1;
    }
    CameraReader *reader = capture->callback;
    AcquireSRWLockExclusive(&reader->lock);
    IMFSample *sample = reader->sample;
    reader->sample = NULL;
    int failed = reader->failed;
    int changed = reader->type_changed;
    int request = !failed && !reader->waiting;
    reader->type_changed = 0;
    if (request) reader->waiting = 1;
    ReleaseSRWLockExclusive(&reader->lock);
    int32_t result = failed || (changed && !camera_mf_dimensions(capture)) ? 0 : -1;
    if (result != 0 && request && FAILED(capture->reader->lpVtbl->ReadSample(capture->reader, MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, NULL, NULL, NULL, NULL))) result = 0;
    if (result != 0 && sample) result = camera_convert_sample(capture, sample, rgba, rgba_len);
    if (sample) sample->lpVtbl->Release(sample);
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
