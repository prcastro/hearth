#include <stdint.h>

static int32_t fake_mode = -1;
static int32_t fake_bad_modes = 0;
static int32_t fake_open_calls = 0;
static int32_t fake_open_busy = 0;
static int32_t fake_write_calls = 0;
static int32_t fake_close_calls = 0;
static int32_t fake_eagain = 0;
static int32_t fake_fail_write = 0;
static uint64_t fake_max_write = 0;
static uint64_t fake_written = 0;

static int32_t fake_pcm_open(uint64_t *pcm, const char *name, int32_t stream, int32_t mode) {
    (void)name;
    (void)stream;
    fake_open_calls += 1;
    fake_mode = mode;
    if (mode != 1) fake_bad_modes += 1;
    if (fake_open_busy > 0) {
        fake_open_busy -= 1;
        return -16;
    }
    *pcm = 0x5A5A;
    return 0;
}

static int32_t fake_pcm_close(uint64_t pcm) {
    (void)pcm;
    fake_close_calls += 1;
    return 0;
}

static int32_t fake_pcm_set_params(
    uint64_t pcm,
    int32_t format,
    int32_t access,
    uint32_t channels,
    uint32_t rate,
    int32_t soft_resample,
    uint32_t latency_us
) {
    (void)pcm;
    (void)format;
    (void)access;
    (void)channels;
    (void)rate;
    (void)soft_resample;
    (void)latency_us;
    return 0;
}

static int64_t fake_pcm_readi(uint64_t pcm, uint8_t *buffer, uint64_t frames) {
    (void)pcm;
    (void)buffer;
    (void)frames;
    return 0;
}

static int64_t fake_pcm_writei(uint64_t pcm, uint8_t *buffer, uint64_t frames) {
    (void)pcm;
    (void)buffer;
    fake_write_calls += 1;
    if (fake_eagain > 0) {
        fake_eagain -= 1;
        return -11;
    }
    if (fake_fail_write != 0) return -5;
    uint64_t count = frames;
    if (fake_max_write > 0 && count > fake_max_write) count = fake_max_write;
    fake_written += count;
    return (int64_t)count;
}

static int32_t fake_pcm_recover(uint64_t pcm, int32_t err, int32_t silent) {
    (void)pcm;
    (void)err;
    (void)silent;
    return 0;
}

uint64_t hearth_alsa_fake_function(int32_t which) {
    switch (which) {
        case 0: return (uint64_t)(uintptr_t)&fake_pcm_open;
        case 1: return (uint64_t)(uintptr_t)&fake_pcm_close;
        case 2: return (uint64_t)(uintptr_t)&fake_pcm_set_params;
        case 3: return (uint64_t)(uintptr_t)&fake_pcm_readi;
        case 4: return (uint64_t)(uintptr_t)&fake_pcm_writei;
        default: return (uint64_t)(uintptr_t)&fake_pcm_recover;
    }
}

void hearth_alsa_fake_reset(void) {
    fake_mode = -1;
    fake_bad_modes = 0;
    fake_open_calls = 0;
    fake_open_busy = 0;
    fake_write_calls = 0;
    fake_close_calls = 0;
    fake_eagain = 0;
    fake_fail_write = 0;
    fake_max_write = 0;
    fake_written = 0;
}

void hearth_alsa_fake_set_open_busy(int32_t calls) {
    fake_open_busy = calls;
}

void hearth_alsa_fake_set_eagain(int32_t calls) {
    fake_eagain = calls;
}

void hearth_alsa_fake_set_fail_write(int32_t enabled) {
    fake_fail_write = enabled;
}

void hearth_alsa_fake_set_max_write(uint64_t frames) {
    fake_max_write = frames;
}

int32_t hearth_alsa_fake_last_mode(void) {
    return fake_mode;
}

int32_t hearth_alsa_fake_bad_modes(void) {
    return fake_bad_modes;
}

int32_t hearth_alsa_fake_open_calls(void) {
    return fake_open_calls;
}

int32_t hearth_alsa_fake_write_calls(void) {
    return fake_write_calls;
}

int32_t hearth_alsa_fake_close_calls(void) {
    return fake_close_calls;
}

uint64_t hearth_alsa_fake_written_frames(void) {
    return fake_written;
}
