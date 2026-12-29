#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t size;
    const uint8_t *data;
    uint64_t len;
} HearthIconPng;

static const uint8_t hearth_icon_16[] = {
#embed "../../assets/icon/hicolor/16x16/apps/hearth.png" suffix(,)
};

static const uint8_t hearth_icon_24[] = {
#embed "../../assets/icon/hicolor/24x24/apps/hearth.png" suffix(,)
};

static const uint8_t hearth_icon_32[] = {
#embed "../../assets/icon/hicolor/32x32/apps/hearth.png" suffix(,)
};

static const uint8_t hearth_icon_48[] = {
#embed "../../assets/icon/hicolor/48x48/apps/hearth.png" suffix(,)
};

static const uint8_t hearth_icon_64[] = {
#embed "../../assets/icon/hicolor/64x64/apps/hearth.png" suffix(,)
};

static const uint8_t hearth_icon_128[] = {
#embed "../../assets/icon/hicolor/128x128/apps/hearth.png" suffix(,)
};

static const uint8_t hearth_icon_256[] = {
#embed "../../assets/icon/hicolor/256x256/apps/hearth.png" suffix(,)
};

static const HearthIconPng HEARTH_ICON_PNGS[] = {
    { 16, hearth_icon_16, sizeof(hearth_icon_16) },
    { 24, hearth_icon_24, sizeof(hearth_icon_24) },
    { 32, hearth_icon_32, sizeof(hearth_icon_32) },
    { 48, hearth_icon_48, sizeof(hearth_icon_48) },
    { 64, hearth_icon_64, sizeof(hearth_icon_64) },
    { 128, hearth_icon_128, sizeof(hearth_icon_128) },
    { 256, hearth_icon_256, sizeof(hearth_icon_256) },
};

static const HearthIconPng *hearth_icon_png(uint64_t size) {
    size_t count = sizeof(HEARTH_ICON_PNGS) / sizeof(HEARTH_ICON_PNGS[0]);
    for (size_t i = 0; i < count; i++) {
        if (HEARTH_ICON_PNGS[i].size == size) return &HEARTH_ICON_PNGS[i];
    }
    return NULL;
}

uint64_t hearth_icon_png_len(uint64_t size) {
    const HearthIconPng *png = hearth_icon_png(size);
    return png ? png->len : 0;
}

uint64_t hearth_icon_png_copy(uint64_t size, uint64_t at, uint8_t *dst, uint64_t n) {
    const HearthIconPng *png = hearth_icon_png(size);
    if (!png || !dst || at > png->len) return 0;
    if (n > png->len - at) n = png->len - at;
    for (uint64_t i = 0; i < n; i++) dst[i] = png->data[at + i];
    return n;
}
