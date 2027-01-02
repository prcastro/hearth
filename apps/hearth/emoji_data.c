#include <stdint.h>

static const uint8_t hearth_emoji_pack[] = {
#embed "../../assets/emoji/twemoji.pack" suffix(,)
};

#define HEARTH_EMOJI_PACK_TOTAL ((uint64_t)sizeof(hearth_emoji_pack))

static uint16_t read_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_u32(const uint8_t *p) {
    return (uint32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24));
}

static int header_ok(uint32_t *count) {
    if (HEARTH_EMOJI_PACK_TOTAL < 20u) return 0;
    if (hearth_emoji_pack[0] != 'H' || hearth_emoji_pack[1] != 'E' ||
        hearth_emoji_pack[2] != 'J' || hearth_emoji_pack[3] != '1') return 0;
    uint32_t n = read_u32(hearth_emoji_pack + 4);
    uint32_t table = read_u32(hearth_emoji_pack + 8);
    uint32_t keys = read_u32(hearth_emoji_pack + 12);
    uint32_t data = read_u32(hearth_emoji_pack + 16);
    if (n == 0u || table != 20u) return 0;
    uint64_t table_end = (uint64_t)table + (uint64_t)n * 16u;
    if (table_end > HEARTH_EMOJI_PACK_TOTAL || keys < table_end || data < keys ||
        data > HEARTH_EMOJI_PACK_TOTAL) return 0;
    *count = n;
    return 1;
}

uint64_t hearth_emoji_pack_len(void) {
    return HEARTH_EMOJI_PACK_TOTAL;
}

uint64_t hearth_emoji_pack_count(void) {
    uint32_t count = 0u;
    if (!header_ok(&count)) return 0u;
    return (uint64_t)count;
}

uint64_t hearth_emoji_lookup(const uint8_t *key, uint64_t len) {
    uint32_t count = 0u;
    if (!key || len == 0u || len > 255u || !header_ok(&count)) return ~0ULL;
    uint32_t keys_offset = read_u32(hearth_emoji_pack + 12);
    uint32_t data_offset = read_u32(hearth_emoji_pack + 16);
    uint32_t lo = 0u;
    uint32_t hi = count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        const uint8_t *entry = hearth_emoji_pack + 20u + (uint64_t)mid * 16u;
        uint32_t key_off = read_u32(entry);
        uint16_t key_len = read_u16(entry + 4);
        uint32_t png_off = read_u32(entry + 8);
        uint32_t png_len = read_u32(entry + 12);
        if ((uint64_t)key_off + key_len > HEARTH_EMOJI_PACK_TOTAL || key_off < keys_offset ||
            (uint64_t)png_off + png_len > HEARTH_EMOJI_PACK_TOTAL || png_off < data_offset) return ~0ULL;
        const uint8_t *candidate = hearth_emoji_pack + key_off;
        uint64_t shared = len < (uint64_t)key_len ? len : (uint64_t)key_len;
        int cmp = 0;
        for (uint64_t i = 0u; i < shared; i++) {
            if (key[i] != candidate[i]) {
                cmp = key[i] < candidate[i] ? -1 : 1;
                break;
            }
        }
        if (cmp == 0) {
            if (len < (uint64_t)key_len) cmp = -1;
            else if (len > (uint64_t)key_len) cmp = 1;
        }
        if (cmp == 0) return ((uint64_t)png_off << 32) | (uint64_t)png_len;
        if (cmp < 0) hi = mid; else lo = mid + 1u;
    }
    return ~0ULL;
}

uint64_t hearth_emoji_pack_copy(uint64_t off, uint8_t *dst, uint64_t n) {
    if (!dst || off > HEARTH_EMOJI_PACK_TOTAL) return 0u;
    if (n > HEARTH_EMOJI_PACK_TOTAL - off) n = HEARTH_EMOJI_PACK_TOTAL - off;
    for (uint64_t i = 0u; i < n; i++) dst[i] = hearth_emoji_pack[off + i];
    return n;
}
