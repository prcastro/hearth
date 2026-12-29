#include "clipboard_bmp.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static uint16_t rd16le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t rd32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void wr16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

int32_t hearth_dib_to_bmp(const uint8_t *dib, size_t len, size_t max_out, uint8_t **out, size_t *out_len) {
    if (out) *out = NULL;
    if (out_len) *out_len = 0u;
    if (!dib || !out || !out_len || len < 4u) return HEARTH_CLIPBOARD_DIB_BAD;
    uint32_t header = rd32le(dib);
    if (header != 12u && header != 40u && header != 52u && header != 56u && header != 108u && header != 124u) {
        return HEARTH_CLIPBOARD_DIB_BAD;
    }
    if ((size_t)header > len) return HEARTH_CLIPBOARD_DIB_BAD;
    uint32_t width = 0u;
    uint32_t rows = 0u;
    uint16_t planes = 0u;
    uint32_t bits = 0u;
    uint32_t compression = 0u;
    uint32_t used = 0u;
    if (header == 12u) {
        width = rd16le(dib + 4);
        uint16_t core_height = rd16le(dib + 6);
        planes = rd16le(dib + 8);
        bits = rd16le(dib + 10);
        if (width == 0u || core_height == 0u || planes != 1u) return HEARTH_CLIPBOARD_DIB_BAD;
        if (bits != 1u && bits != 4u && bits != 8u && bits != 24u) return HEARTH_CLIPBOARD_DIB_BAD;
    } else {
        width = rd32le(dib + 4);
        int32_t raw_height = (int32_t)rd32le(dib + 8);
        planes = rd16le(dib + 12);
        bits = rd16le(dib + 14);
        compression = rd32le(dib + 16);
        used = rd32le(dib + 32);
        if (width == 0u || width > 0x7fffffffu) return HEARTH_CLIPBOARD_DIB_BAD;
        if (raw_height == 0 || raw_height == INT32_MIN) return HEARTH_CLIPBOARD_DIB_BAD;
        rows = (uint32_t)(raw_height < 0 ? -raw_height : raw_height);
        if (planes != 1u) return HEARTH_CLIPBOARD_DIB_BAD;
        if (bits != 1u && bits != 2u && bits != 4u && bits != 8u && bits != 16u && bits != 24u && bits != 32u) {
            return HEARTH_CLIPBOARD_DIB_BAD;
        }
        if (compression > 3u) return HEARTH_CLIPBOARD_DIB_BAD;
        if ((compression == 1u && bits != 8u) || (compression == 2u && bits != 4u)) return HEARTH_CLIPBOARD_DIB_BAD;
        if (compression == 3u && bits != 16u && bits != 32u) return HEARTH_CLIPBOARD_DIB_BAD;
        if (raw_height < 0 && compression != 0u && compression != 3u) return HEARTH_CLIPBOARD_DIB_BAD;
    }
    size_t extra = (header == 40u && compression == 3u) ? 12u : 0u;
    if ((size_t)header > len - extra) return HEARTH_CLIPBOARD_DIB_BAD;
    size_t header_bytes = (size_t)header + extra;
    size_t entry_size = header == 12u ? 3u : 4u;
    size_t entries = 0u;
    if (bits <= 8u) {
        size_t maximum = (size_t)1u << bits;
        entries = used == 0u ? maximum : (size_t)used;
        if (entries > maximum) return HEARTH_CLIPBOARD_DIB_BAD;
    } else {
        entries = (size_t)used;
    }
    if (entries > (len - header_bytes) / entry_size) return HEARTH_CLIPBOARD_DIB_BAD;
    size_t palette_bytes = entries * entry_size;
    size_t offset = header_bytes + palette_bytes;
    if (offset > len) return HEARTH_CLIPBOARD_DIB_BAD;
    if (offset > UINT32_MAX - 14u) return HEARTH_CLIPBOARD_DIB_BAD;
    if (max_out < 14u || len > max_out - 14u) return HEARTH_CLIPBOARD_DIB_TOO_LARGE;
    size_t total = 14u + len;
    if (total > UINT32_MAX) return HEARTH_CLIPBOARD_DIB_TOO_LARGE;
    uint8_t *buffer = malloc(total);
    if (!buffer) return HEARTH_CLIPBOARD_DIB_BAD;
    buffer[0] = 'B';
    buffer[1] = 'M';
    wr32le(buffer + 2, (uint32_t)total);
    wr16le(buffer + 6, 0u);
    wr16le(buffer + 8, 0u);
    wr32le(buffer + 10, (uint32_t)(14u + offset));
    memcpy(buffer + 14, dib, len);
    if (header >= 56u && compression == 3u && bits == 32u) {
        uint32_t alpha_mask = rd32le(dib + 52);
        size_t available = (len - offset) / 4u;
        uint64_t pixels = (uint64_t)width * rows;
        if (pixels > available) pixels = available;
        bool transparent = true;
        for (size_t i = 0u; i < pixels && transparent; i++) {
            transparent = (rd32le(dib + offset + i * 4u) & alpha_mask) == 0u;
        }
        if (transparent) wr32le(buffer + 14 + 52, 0u);
    }
    *out = buffer;
    *out_len = total;
    return HEARTH_CLIPBOARD_DIB_OK;
}

size_t hearth_png_length(const uint8_t *png, size_t len) {
    static const uint8_t signature[8] = { 0x89u, 'P', 'N', 'G', 0x0du, 0x0au, 0x1au, 0x0au };
    if (!png || len < 33u || memcmp(png, signature, sizeof(signature)) != 0) return 0;
    size_t at = 8u;
    int first = 1;
    while (len - at >= 12u) {
        uint32_t chunk = rd32be(png + at);
        if (chunk > len - at - 12u) return 0;
        const uint8_t *type = png + at + 4u;
        if (first) {
            if (chunk != 13u || memcmp(type, "IHDR", 4u) != 0) return 0;
            first = 0;
        }
        if (memcmp(type, "IEND", 4u) == 0) return chunk == 0u ? at + 12u : 0u;
        at += 12u + (size_t)chunk;
    }
    return 0;
}
