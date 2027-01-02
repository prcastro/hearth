#define DR_MP3_NO_STDIO
#include "dr_mp3.h"
#include <stddef.h>
#include <stdint.h>

uint64_t hearth_audio_mp3_decode(const uint8_t *file, uint64_t file_len, int16_t *out, uint64_t out_len, uint32_t *format, uint64_t format_len)
{
    if (!file || file_len == 0u || file_len > INT32_MAX || !out || !format || format_len != 2u) return 0;
    drmp3 decoder;
    if (!drmp3_init_memory(&decoder, file, (size_t)file_len, NULL)) return 0;
    uint64_t frames = 0;
    if (decoder.channels == 1u || decoder.channels == 2u) {
        format[0] = decoder.sampleRate;
        format[1] = decoder.channels;
        frames = drmp3_read_pcm_frames_s16(&decoder, out_len / decoder.channels, out);
    }
    drmp3_uninit(&decoder);
    return frames;
}
