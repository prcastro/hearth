#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define FRAME_BYTES (1280u * 720u * 4u)
#define FAKE_FD 1000

typedef struct {
    const char *card;
    uint32_t caps;
    uint32_t format;
    uint32_t max_width;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t buffers;
    uint32_t length;
    uint32_t used;
    uint32_t flags;
    uint32_t index_offset;
    unsigned long failing;
    int failure;
    int failing_map;
    short events;
} Device;

static Device device;
static int opened;
static int streaming;
static int mapped;
static int interrupted;
static uint32_t ready[64];
static uint32_t ready_count;
static uint32_t queued;
static uint8_t *memory[64];

static int fake_open(const char *path, int flags, ...)
{
    assert((flags & O_CLOEXEC) != 0 && (flags & O_NONBLOCK) != 0);
    if (!device.card || strcmp(path, "/dev/video2") != 0) {
        errno = ENOENT;
        return -1;
    }
    assert(opened == 0);
    opened = 1;
    return FAKE_FD;
}

static int fake_close(int fd)
{
    assert(fd == FAKE_FD && opened == 1);
    opened = 0;
    streaming = 0;
    return 0;
}

static int fake_ioctl(int fd, unsigned long request, void *argument)
{
    assert(fd == FAKE_FD && opened == 1);
    interrupted = !interrupted;
    if (interrupted) {
        errno = EINTR;
        return -1;
    }
    if (request == device.failing) {
        errno = device.failure;
        return -1;
    }
    if (request == VIDIOC_QUERYCAP) {
        struct v4l2_capability *cap = argument;
        strncpy((char *)cap->card, device.card, sizeof(cap->card));
        cap->capabilities = V4L2_CAP_DEVICE_CAPS | V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
        cap->device_caps = device.caps;
    } else if (request == VIDIOC_S_FMT) {
        struct v4l2_format *fmt = argument;
        if (fmt->fmt.pix.width > device.max_width) {
            errno = EINVAL;
            return -1;
        }
        fmt->fmt.pix.pixelformat = device.format;
        if (device.width) fmt->fmt.pix.width = device.width;
        if (device.height) fmt->fmt.pix.height = device.height;
        device.width = fmt->fmt.pix.width;
        device.height = fmt->fmt.pix.height;
        if (!device.stride) device.stride = device.width * 2u;
        fmt->fmt.pix.bytesperline = device.stride;
        if (!device.length) device.length = device.stride * device.height;
        if (!device.used) device.used = device.stride * device.height;
    } else if (request == VIDIOC_REQBUFS) {
        ((struct v4l2_requestbuffers *)argument)->count = device.buffers;
        queued = 0;
    } else if (request == VIDIOC_QUERYBUF) {
        ((struct v4l2_buffer *)argument)->length = device.length;
        ((struct v4l2_buffer *)argument)->m.offset = ((struct v4l2_buffer *)argument)->index * 4096u;
    } else if (request == VIDIOC_QBUF) {
        assert(((struct v4l2_buffer *)argument)->index < device.buffers);
        queued += 1;
    } else if (request == VIDIOC_DQBUF) {
        if (ready_count == 0) {
            errno = EAGAIN;
            return -1;
        }
        struct v4l2_buffer *buffer = argument;
        buffer->index = ready[0] + device.index_offset;
        buffer->bytesused = device.used;
        buffer->flags = device.flags;
        ready_count -= 1;
        memmove(ready, ready + 1, ready_count * sizeof(*ready));
        queued -= 1;
    } else if (request == VIDIOC_STREAMON) {
        streaming = 1;
    } else if (request == VIDIOC_STREAMOFF) {
        streaming = 0;
    }
    return 0;
}

static void *fake_mmap(void *address, size_t length, int protection, int flags, int fd, off_t offset)
{
    (void)address;
    (void)protection;
    (void)flags;
    assert(fd == FAKE_FD);
    if (mapped == device.failing_map) return MAP_FAILED;
    uint8_t *bytes = malloc(length);
    assert(bytes);
    memory[offset / 4096] = bytes;
    mapped += 1;
    return bytes;
}

static int fake_munmap(void *address, size_t length)
{
    assert(length == device.length && !streaming);
    free(address);
    mapped -= 1;
    return 0;
}

static int fake_poll(struct pollfd *descriptor, nfds_t count, int timeout)
{
    assert(count == 1 && timeout == 0);
    descriptor->revents = device.events ? device.events : (ready_count ? POLLIN : 0);
    return descriptor->revents != 0;
}

#define open fake_open
#define close fake_close
#define ioctl fake_ioctl
#define mmap fake_mmap
#define munmap fake_munmap
#define poll fake_poll
#include "../pkg/call/native_camera.c"

static uint8_t list[16384];
static uint8_t picture[FRAME_BYTES];

static void reset(void)
{
    assert(opened == 0 && mapped == 0 && hearth_camera_active() == 0);
    ready_count = 0;
    device = (Device){
        .card = "Desk camera",
        .caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING,
        .format = V4L2_PIX_FMT_YUYV,
        .max_width = 1280u,
        .buffers = 4u,
        .failing_map = -1,
    };
}

static uint64_t listed(void)
{
    if (hearth_camera_list(list, sizeof(list), 0) == 0) return 0;
    uint64_t id = 0;
    for (int i = 7; i >= 0; i--) id = id << 8 | list[i];
    assert(opened == 0);
    return id;
}

static void deliver(uint32_t index, uint8_t luma)
{
    for (uint32_t i = 0; i < device.length; i++) memory[index][i] = i % 2u ? 128u : luma;
    ready[ready_count++] = index;
}

static uint8_t middle(void)
{
    return picture[(360u * 1280u + 640u) * 4u];
}

static void refuses(void)
{
    assert(hearth_camera_open(listed(), 0) == 0);
    reset();
}

static void pictures(void)
{
    reset();
    uint64_t id = listed();
    assert((id & 0xffu) == 3u && memcmp(list + 12, "Desk camera", 11) == 0);
    uint64_t camera = hearth_camera_open(id, 0);
    assert(camera && streaming && hearth_camera_active() == 1 && queued == 4);
    assert(hearth_camera_grab(camera, picture, sizeof(picture)) == -1);
    deliver(0, 16);
    deliver(1, 235);
    assert(hearth_camera_grab(camera, picture, sizeof(picture)) == 1);
    assert(middle() == 255 && queued == 4);
    device.flags = V4L2_BUF_FLAG_ERROR;
    deliver(2, 16);
    assert(hearth_camera_grab(camera, picture, sizeof(picture)) == -1 && queued == 4);
    device.flags = 0;
    device.used = 100;
    deliver(3, 16);
    assert(hearth_camera_grab(camera, picture, sizeof(picture)) == -1 && queued == 4);
    assert(hearth_camera_grab(camera, picture, 64) == 0);
    hearth_camera_close(camera);
    hearth_camera_close(camera);
    assert(hearth_camera_grab(camera, picture, sizeof(picture)) == 0);

    reset();
    device.max_width = 640u;
    device.stride = 1408u;
    device.buffers = 6u;
    camera = hearth_camera_open(listed(), 0);
    assert(camera && queued == 6);
    deliver(5, 235);
    assert(hearth_camera_grab(camera, picture, sizeof(picture)) == 1 && middle() == 255 && picture[0] == 0);
    hearth_camera_close(camera);
    reset();
}

static void failures(void)
{
    static const unsigned long steps[] = {VIDIOC_S_FMT, VIDIOC_REQBUFS, VIDIOC_QUERYBUF, VIDIOC_QBUF, VIDIOC_STREAMON};
    for (size_t i = 0; i < sizeof(steps) / sizeof(*steps); i++) {
        device.failing = steps[i];
        device.failure = EBUSY;
        refuses();
    }
    device.failing_map = 2;
    refuses();
    device.format = V4L2_PIX_FMT_MJPEG;
    refuses();
    device.stride = 100;
    refuses();
    device.length = 64;
    refuses();
    device.width = 5000;
    refuses();
    device.buffers = 33;
    refuses();
    device.caps = V4L2_CAP_META_CAPTURE | V4L2_CAP_STREAMING;
    assert(listed() == 0);
    reset();
    uint64_t id = listed();
    device.card = "Another camera";
    assert(hearth_camera_open(id, 0) == 0);
    reset();
    assert(hearth_camera_open(CAMERA_TEST_ID, 0) == 0);
}

static void unplugged(void)
{
    for (int step = 0; step < 4; step++) {
        reset();
        uint64_t camera = hearth_camera_open(listed(), 0);
        assert(camera);
        deliver(0, 16);
        if (step == 0) device.events = POLLERR | POLLHUP;
        if (step == 1 || step == 2) {
            device.failing = step == 1 ? VIDIOC_DQBUF : VIDIOC_QBUF;
            device.failure = ENODEV;
        }
        if (step == 3) device.index_offset = 40;
        assert(hearth_camera_grab(camera, picture, sizeof(picture)) == 0);
        hearth_camera_close(camera);
    }
    reset();
}

static uint32_t pick(uint32_t limit)
{
    return (uint32_t)rand() % limit;
}

static void random_drivers(void)
{
    srand(50);
    for (int round = 0; round < 1500; round++) {
        reset();
        device.width = 1u + pick(1400u);
        device.height = 1u + pick(1000u);
        device.stride = pick(4) ? device.width * 2u + pick(64) : pick(5000);
        device.length = device.stride * device.height + pick(64);
        if (!pick(4)) device.length = 1u + pick(device.length + 1u);
        device.used = pick(4) ? device.length : pick(device.length + 100u);
        device.buffers = pick(40);
        uint64_t camera = hearth_camera_open(listed(), 0);
        if (!camera) continue;
        for (uint32_t i = 0; i < device.buffers; i++) deliver(i, (uint8_t)pick(256));
        int32_t result = hearth_camera_grab(camera, picture, sizeof(picture));
        assert(result >= -1 && result <= 1);
        hearth_camera_close(camera);
    }
    reset();
}

int main(void)
{
    pictures();
    failures();
    unplugged();
    random_drivers();
    puts("PASS: Linux camera capture against a fake driver");
}
