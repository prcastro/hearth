#define _GNU_SOURCE
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __linux__
#include <unistd.h>
#include <sys/mman.h>
#endif

static const uint8_t hearth_emoji_font_data[] = {
#embed "../../assets/fonts/NotoEmoji.ttf" suffix(,)
};

uint64_t hearth_emoji_font_len(void) {
    return (uint64_t)sizeof(hearth_emoji_font_data);
}

uint64_t hearth_emoji_font_copy(uint64_t at, uint8_t *dst, uint64_t n) {
    uint64_t total = (uint64_t)sizeof(hearth_emoji_font_data);
    if (!dst || at > total) return 0;
    if (n > total - at) n = total - at;
    for (uint64_t i = 0; i < n; i++) dst[i] = hearth_emoji_font_data[at + i];
    return n;
}

int64_t hearth_emoji_font_memfd(void) {
#ifdef __linux__
    int fd = memfd_create("hearth-emoji-font", MFD_CLOEXEC);
    if (fd < 0) return -1;
    uint64_t total = (uint64_t)sizeof(hearth_emoji_font_data);
    uint64_t at = 0;
    while (at < total) {
        ssize_t wrote = write(fd, hearth_emoji_font_data + at, (size_t)(total - at));
        if (wrote < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (wrote == 0) {
            close(fd);
            return -1;
        }
        at += (uint64_t)wrote;
    }
    if (lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        return -1;
    }
    return (int64_t)fd;
#else
    return -1;
#endif
}

int32_t hearth_emoji_font_close(int64_t fd) {
    if (fd < 0) return 0;
#ifdef __linux__
    return close((int)fd) == 0 ? 0 : 1;
#else
    return 1;
#endif
}
