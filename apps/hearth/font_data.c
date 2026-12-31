#define _GNU_SOURCE
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#ifdef __linux__
#include <unistd.h>
#include <sys/mman.h>
#endif

static const uint8_t hearth_font_emoji_data[] = {
#embed "../../assets/fonts/NotoEmoji.ttf" suffix(,)
};

static const uint8_t hearth_font_geist_regular_data[] = {
#embed "../../assets/fonts/GeistMono-Regular.ttf" suffix(,)
};

static const uint8_t hearth_font_geist_semibold_data[] = {
#embed "../../assets/fonts/GeistMono-SemiBold.ttf" suffix(,)
};

static const uint8_t hearth_font_doto_bold_data[] = {
#embed "../../assets/fonts/Doto-Bold.ttf" suffix(,)
};

static const uint8_t hearth_font_geist_italic_data[] = {
#embed "../../assets/fonts/GeistMono-Italic.ttf" suffix(,)
};

typedef struct {
    const uint8_t *data;
    uint64_t len;
    const char *memfd_name;
} HearthFont;

static const HearthFont hearth_fonts[] = {
    { hearth_font_emoji_data, sizeof(hearth_font_emoji_data), "hearth-emoji-font" },
    { hearth_font_geist_regular_data, sizeof(hearth_font_geist_regular_data), "hearth-geist-mono-regular" },
    { hearth_font_geist_semibold_data, sizeof(hearth_font_geist_semibold_data), "hearth-geist-mono-semibold" },
    { hearth_font_doto_bold_data, sizeof(hearth_font_doto_bold_data), "hearth-doto-bold" },
    { hearth_font_geist_italic_data, sizeof(hearth_font_geist_italic_data), "hearth-geist-mono-italic" },
};

static const HearthFont *hearth_font(uint64_t font) {
    if (font >= (uint64_t)(sizeof(hearth_fonts) / sizeof(hearth_fonts[0]))) return NULL;
    return &hearth_fonts[font];
}

uint64_t hearth_font_len(uint64_t font) {
    const HearthFont *entry = hearth_font(font);
    return entry ? entry->len : 0;
}

uint64_t hearth_font_copy(uint64_t font, uint64_t at, uint8_t *dst, uint64_t n) {
    const HearthFont *entry = hearth_font(font);
    if (!entry || !dst || at > entry->len) return 0;
    if (n > entry->len - at) n = entry->len - at;
    for (uint64_t i = 0; i < n; i++) dst[i] = entry->data[at + i];
    return n;
}

int64_t hearth_font_memfd(uint64_t font) {
#ifdef __linux__
    const HearthFont *entry = hearth_font(font);
    if (!entry) return -1;
    int fd = memfd_create(entry->memfd_name, MFD_CLOEXEC);
    if (fd < 0) return -1;
    uint64_t at = 0;
    while (at < entry->len) {
        ssize_t wrote = write(fd, entry->data + at, (size_t)(entry->len - at));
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
    (void)font;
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
