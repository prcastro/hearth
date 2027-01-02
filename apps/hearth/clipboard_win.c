#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "clipboard_bmp.h"

#define HEARTH_CLIPBOARD_MAX (64ull * 1024ull * 1024ull)
#define HEARTH_CLIPBOARD_TOO_LARGE 2
#define HEARTH_TOKEN_SLOTS 8u

typedef struct {
    uint64_t token;
    uint8_t *data;
    size_t len;
} TokenSlot;

static SRWLOCK token_lock = SRWLOCK_INIT;
static TokenSlot token_slots[HEARTH_TOKEN_SLOTS];
static uint64_t next_token = 1u;

static uint64_t token_store(uint8_t *data, size_t len) {
    AcquireSRWLockExclusive(&token_lock);
    unsigned int slot = HEARTH_TOKEN_SLOTS;
    for (unsigned int i = 0u; i < HEARTH_TOKEN_SLOTS; i++) {
        if (token_slots[i].token == 0u) {
            slot = i;
            break;
        }
    }
    uint64_t token = 0u;
    if (slot < HEARTH_TOKEN_SLOTS) {
        token = next_token++;
        if (token == 0u) token = next_token++;
        token_slots[slot].token = token;
        token_slots[slot].data = data;
        token_slots[slot].len = len;
    }
    ReleaseSRWLockExclusive(&token_lock);
    return token;
}

uint64_t hearth_clipboard_image_copy(uint64_t token, uint8_t *out, size_t out_cap) {
    if (token == 0u || !out || out_cap == 0u) return 0u;
    uint64_t copied = 0u;
    AcquireSRWLockShared(&token_lock);
    for (unsigned int i = 0u; i < HEARTH_TOKEN_SLOTS; i++) {
        if (token_slots[i].token == token) {
            if (out_cap >= token_slots[i].len) {
                memcpy(out, token_slots[i].data, token_slots[i].len);
                copied = (uint64_t)token_slots[i].len;
            }
            break;
        }
    }
    ReleaseSRWLockShared(&token_lock);
    return copied;
}

void hearth_clipboard_image_free(uint64_t token) {
    if (token == 0u) return;
    uint8_t *data = NULL;
    AcquireSRWLockExclusive(&token_lock);
    for (unsigned int i = 0u; i < HEARTH_TOKEN_SLOTS; i++) {
        if (token_slots[i].token == token) {
            data = token_slots[i].data;
            token_slots[i].token = 0u;
            token_slots[i].data = NULL;
            token_slots[i].len = 0u;
            break;
        }
    }
    ReleaseSRWLockExclusive(&token_lock);
    free(data);
}

static int32_t read_png(UINT format, uint8_t **out, size_t *out_len, bool *too_large, bool *fatal) {
    HANDLE handle = GetClipboardData(format);
    if (!handle) return 0;
    SIZE_T size = GlobalSize(handle);
    if (size == 0u) return 0;
    if (size > HEARTH_CLIPBOARD_MAX) {
        *too_large = true;
        return 0;
    }
    const uint8_t *locked = (const uint8_t *)GlobalLock(handle);
    if (!locked) return 0;
    size_t length = hearth_png_length(locked, (size_t)size);
    if (length > 0u) {
        uint8_t *copy = malloc(length);
        if (!copy) {
            *fatal = true;
            GlobalUnlock(handle);
            return 0;
        }
        memcpy(copy, locked, length);
        *out = copy;
        *out_len = length;
    }
    GlobalUnlock(handle);
    return length > 0u ? 1 : 0;
}

static int32_t read_dib(UINT format, uint8_t **out, size_t *out_len, bool *too_large, bool *fatal) {
    HANDLE handle = GetClipboardData(format);
    if (!handle) return 0;
    SIZE_T size = GlobalSize(handle);
    if (size == 0u) return 0;
    if (size > HEARTH_CLIPBOARD_MAX) {
        *too_large = true;
        return 0;
    }
    const uint8_t *locked = (const uint8_t *)GlobalLock(handle);
    if (!locked) return 0;
    int32_t converted = hearth_dib_to_bmp(locked, (size_t)size, (size_t)HEARTH_CLIPBOARD_MAX, out, out_len);
    GlobalUnlock(handle);
    if (converted == HEARTH_CLIPBOARD_DIB_TOO_LARGE) {
        *too_large = true;
        return 0;
    }
    if (converted == HEARTH_CLIPBOARD_DIB_OK) return 1;
    if (converted != HEARTH_CLIPBOARD_DIB_BAD) *fatal = true;
    return 0;
}

static int32_t read_clipboard_image(uint8_t **out, size_t *out_len) {
    *out = NULL;
    *out_len = 0u;
    bool opened = false;
    DWORD delay = 1u;
    for (int attempt = 0; attempt < 6; attempt++) {
        if (OpenClipboard(NULL)) {
            opened = true;
            break;
        }
        if (GetLastError() != ERROR_ACCESS_DENIED) break;
        Sleep(delay);
        delay *= 2u;
    }
    if (!opened) return -1;
    uint8_t *data = NULL;
    size_t len = 0u;
    bool too_large = false;
    bool fatal = false;
    bool any = false;
    int32_t status = 0;
    UINT png_format = RegisterClipboardFormatW(L"PNG");
    if (png_format != 0u && IsClipboardFormatAvailable(png_format)) {
        any = true;
        status = read_png(png_format, &data, &len, &too_large, &fatal);
    }
    if (status == 0 && !fatal && IsClipboardFormatAvailable(CF_DIBV5)) {
        any = true;
        status = read_dib(CF_DIBV5, &data, &len, &too_large, &fatal);
    }
    if (status == 0 && !fatal && IsClipboardFormatAvailable(CF_DIB)) {
        any = true;
        status = read_dib(CF_DIB, &data, &len, &too_large, &fatal);
    }
    CloseClipboard();
    if (status == 1 && data && len > 0u) {
        *out = data;
        *out_len = len;
        return 1;
    }
    free(data);
    if (too_large) return HEARTH_CLIPBOARD_TOO_LARGE;
    if (fatal || any) return -1;
    return 0;
}

int32_t hearth_clipboard_image_read(uint64_t *out_token, uint64_t *out_len) {
    if (out_token) *out_token = 0u;
    if (out_len) *out_len = 0u;
    if (!out_token || !out_len) return 1;
    uint8_t *data = NULL;
    size_t len = 0u;
    int32_t status = read_clipboard_image(&data, &len);
    if (status == HEARTH_CLIPBOARD_TOO_LARGE) {
        free(data);
        return HEARTH_CLIPBOARD_TOO_LARGE;
    }
    if (status < 0) {
        free(data);
        return 1;
    }
    if (!data || len == 0u) {
        free(data);
        return 0;
    }
    if (len > HEARTH_CLIPBOARD_MAX) {
        free(data);
        return HEARTH_CLIPBOARD_TOO_LARGE;
    }
    uint64_t token = token_store(data, len);
    if (token == 0u) {
        free(data);
        return 1;
    }
    *out_token = token;
    *out_len = (uint64_t)len;
    return 0;
}
