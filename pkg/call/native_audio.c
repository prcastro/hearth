#include "opus.h"
#include "rnnoise.h"
#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define HEARTH_RATE 48000
#define HEARTH_CHANNELS 1
#define HEARTH_FRAME_SAMPLES 960
#define HEARTH_MAX_PACKET 256
#define HEARTH_RNNOISE_BLOCK 480

static int state_fits(const uint64_t *state, uint64_t state_len, int size)
{
    return state && size > 0 && state_len >= ((uint64_t)size + 7u) / 8u;
}

static int configure_encoder(OpusEncoder *encoder)
{
    if (opus_encoder_ctl(encoder, OPUS_SET_BITRATE(32000)) != OPUS_OK) return -1;
    if (opus_encoder_ctl(encoder, OPUS_SET_VBR(1)) != OPUS_OK) return -1;
    if (opus_encoder_ctl(encoder, OPUS_SET_VBR_CONSTRAINT(1)) != OPUS_OK) return -1;
    if (opus_encoder_ctl(encoder, OPUS_SET_INBAND_FEC(0)) != OPUS_OK) return -1;
    if (opus_encoder_ctl(encoder, OPUS_SET_DTX(0)) != OPUS_OK) return -1;
    if (opus_encoder_ctl(encoder, OPUS_SET_PACKET_LOSS_PERC(0)) != OPUS_OK) return -1;
    if (opus_encoder_ctl(encoder, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE)) != OPUS_OK) return -1;
    return 0;
}

uint64_t hearth_audio_opus_encoder_size(void)
{
    int size = opus_encoder_get_size(HEARTH_CHANNELS);
    return size > 0 ? (uint64_t)size : 0u;
}

int32_t hearth_audio_opus_encoder_init(uint64_t *state, uint64_t state_len)
{
    if (!state_fits(state, state_len, opus_encoder_get_size(HEARTH_CHANNELS))) return -1;
    OpusEncoder *encoder = (OpusEncoder *)(void *)state;
    if (opus_encoder_init(encoder, HEARTH_RATE, HEARTH_CHANNELS, OPUS_APPLICATION_VOIP) != OPUS_OK) return -1;
    return configure_encoder(encoder);
}

uint64_t hearth_audio_opus_encode(uint64_t *state, uint64_t state_len, const int16_t *input, uint64_t input_len, uint8_t *out, uint64_t out_len)
{
    if (!state_fits(state, state_len, opus_encoder_get_size(HEARTH_CHANNELS)) || !input || !out) return 0;
    if (input_len != HEARTH_FRAME_SAMPLES || out_len == 0u) return 0u;
    uint64_t limit = out_len < HEARTH_MAX_PACKET ? out_len : HEARTH_MAX_PACKET;
    opus_int32 written = opus_encode((OpusEncoder *)state, input, HEARTH_FRAME_SAMPLES, out, (opus_int32)limit);
    return written > 0 ? (uint64_t)written : 0;
}

uint64_t hearth_audio_opus_decoder_size(void)
{
    int size = opus_decoder_get_size(HEARTH_CHANNELS);
    return size > 0 ? (uint64_t)size : 0u;
}

int32_t hearth_audio_opus_decoder_init(uint64_t *state, uint64_t state_len)
{
    if (!state_fits(state, state_len, opus_decoder_get_size(HEARTH_CHANNELS))) return -1;
    return opus_decoder_init((OpusDecoder *)state, HEARTH_RATE, HEARTH_CHANNELS);
}

int32_t hearth_audio_valid_opus_packet(const uint8_t *packet, uint64_t len)
{
    if (packet == NULL || len == 0u || len > HEARTH_MAX_PACKET) return 0;
    opus_int16 sizes[48];
    if (opus_packet_get_nb_channels(packet) != HEARTH_CHANNELS) return 0;
    int count = opus_packet_parse(packet, (opus_int32)len, NULL, NULL, sizes, NULL);
    return count > 0 && count * opus_packet_get_samples_per_frame(packet, HEARTH_RATE) == HEARTH_FRAME_SAMPLES;
}

int32_t hearth_audio_opus_decode(uint64_t *state, uint64_t state_len, const uint8_t *packet, uint64_t packet_len, int16_t *out, uint64_t out_len)
{
    if (!state_fits(state, state_len, opus_decoder_get_size(HEARTH_CHANNELS)) || !out || out_len != HEARTH_FRAME_SAMPLES) return 0;
    if (!hearth_audio_valid_opus_packet(packet, packet_len)) return 0;
    return opus_decode((OpusDecoder *)state, packet, (opus_int32)packet_len, out, HEARTH_FRAME_SAMPLES, 0) == HEARTH_FRAME_SAMPLES;
}

int32_t hearth_audio_opus_conceal(uint64_t *state, uint64_t state_len, int16_t *out, uint64_t out_len)
{
    if (!state_fits(state, state_len, opus_decoder_get_size(HEARTH_CHANNELS)) || !out || out_len != HEARTH_FRAME_SAMPLES) return 0;
    return opus_decode((OpusDecoder *)state, NULL, 0, out, HEARTH_FRAME_SAMPLES, 0) == HEARTH_FRAME_SAMPLES;
}

uint64_t hearth_audio_denoiser_size(void)
{
    int size = rnnoise_get_size();
    return size > 0 ? (uint64_t)size : 0u;
}

int32_t hearth_audio_denoiser_init(uint64_t *state, uint64_t state_len)
{
    if (!state_fits(state, state_len, rnnoise_get_size()) || rnnoise_get_frame_size() != HEARTH_RNNOISE_BLOCK) return -1;
    return rnnoise_init((DenoiseState *)state, NULL);
}

static int16_t pcm_from_float(float value)
{
    float rounded = roundf(value);
    if (rounded >= 32767.0f) return 32767;
    if (rounded <= -32768.0f) return -32768;
    return (int16_t)rounded;
}

int32_t hearth_audio_denoiser_process(uint64_t *state, uint64_t state_len, const int16_t *input, uint64_t input_len, int16_t *out, uint64_t out_len)
{
    if (!state_fits(state, state_len, rnnoise_get_size()) || !input || !out) return 0;
    if (input_len != HEARTH_FRAME_SAMPLES || out_len != HEARTH_FRAME_SAMPLES) return 0;
    float cleaned[HEARTH_FRAME_SAMPLES];
    float block[HEARTH_RNNOISE_BLOCK];
    DenoiseState *denoiser = (DenoiseState *)(void *)state;
    for (uint64_t offset = 0; offset < HEARTH_FRAME_SAMPLES; offset += HEARTH_RNNOISE_BLOCK) {
        for (uint64_t i = 0; i < HEARTH_RNNOISE_BLOCK; i++) {
            block[i] = (float)input[offset + i];
        }
        (void)rnnoise_process_frame(denoiser, cleaned + offset, block);
    }
    for (uint64_t i = 0; i < HEARTH_FRAME_SAMPLES; i++) {
        if (!isfinite(cleaned[i])) return 0;
    }
    for (uint64_t i = 0; i < HEARTH_FRAME_SAMPLES; i++) {
        out[i] = pcm_from_float(cleaned[i]);
    }
    return 1;
}
