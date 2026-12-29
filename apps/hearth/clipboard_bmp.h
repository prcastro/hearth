#pragma once

#include <stddef.h>
#include <stdint.h>

#define HEARTH_CLIPBOARD_DIB_OK 0
#define HEARTH_CLIPBOARD_DIB_BAD 1
#define HEARTH_CLIPBOARD_DIB_TOO_LARGE 2

int32_t hearth_dib_to_bmp(const uint8_t *dib, size_t len, size_t max_out, uint8_t **out, size_t *out_len);
size_t hearth_png_length(const uint8_t *png, size_t len);
