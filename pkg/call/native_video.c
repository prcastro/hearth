#include "media_handles.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <vpx/vp8cx.h>
#include <vpx/vp8dx.h>
#include <vpx/vpx_decoder.h>
#include <vpx/vpx_encoder.h>

#define HEARTH_VIDEO_WIDTH 1280u
#define HEARTH_VIDEO_HEIGHT 720u
#define HEARTH_VIDEO_RGBA ((uint64_t)HEARTH_VIDEO_WIDTH * HEARTH_VIDEO_HEIGHT * 4u)
#define HEARTH_VIDEO_MAX_FRAME 110784u

typedef struct {
    vpx_codec_ctx_t codec;
    vpx_image_t image;
    uint64_t frame;
    int force_keyframe;
} HearthVideoEncoder;

typedef struct {
    vpx_codec_ctx_t codec;
    int need_keyframe;
} HearthVideoDecoder;

static uint8_t hearth_video_clamp(int value)
{
    if (value < 0) return 0u;
    if (value > 255) return 255u;
    return (uint8_t)value;
}

static uint8_t hearth_video_luma(int r, int g, int b)
{
    return hearth_video_clamp((66 * r + 129 * g + 25 * b + 128) >> 8);
}

static void hearth_video_rgba_to_i420(const uint8_t *rgba, HearthVideoEncoder *encoder)
{
    uint8_t *y_plane = encoder->image.planes[VPX_PLANE_Y];
    uint8_t *u_plane = encoder->image.planes[VPX_PLANE_U];
    uint8_t *v_plane = encoder->image.planes[VPX_PLANE_V];
    int y_stride = encoder->image.stride[VPX_PLANE_Y];
    int uv_stride = encoder->image.stride[VPX_PLANE_U];
    for (uint32_t y = 0; y < HEARTH_VIDEO_HEIGHT; y += 2u) {
        const uint8_t *row0 = rgba + (uint64_t)y * HEARTH_VIDEO_WIDTH * 4u;
        const uint8_t *row1 = row0 + HEARTH_VIDEO_WIDTH * 4u;
        uint8_t *out0 = y_plane + (uint64_t)y * (uint64_t)y_stride;
        uint8_t *out1 = out0 + (uint64_t)y_stride;
        uint8_t *u_row = u_plane + (uint64_t)(y / 2u) * (uint64_t)uv_stride;
        uint8_t *v_row = v_plane + (uint64_t)(y / 2u) * (uint64_t)uv_stride;
        for (uint32_t x = 0; x < HEARTH_VIDEO_WIDTH; x += 2u) {
            const uint8_t *p0 = row0 + (uint64_t)x * 4u;
            const uint8_t *p1 = row1 + (uint64_t)x * 4u;
            int r00 = p0[0];
            int g00 = p0[1];
            int b00 = p0[2];
            int r01 = p0[4];
            int g01 = p0[5];
            int b01 = p0[6];
            int r10 = p1[0];
            int g10 = p1[1];
            int b10 = p1[2];
            int r11 = p1[4];
            int g11 = p1[5];
            int b11 = p1[6];
            out0[x] = (uint8_t)(hearth_video_luma(r00, g00, b00) + 16);
            out0[x + 1u] = (uint8_t)(hearth_video_luma(r01, g01, b01) + 16);
            out1[x] = (uint8_t)(hearth_video_luma(r10, g10, b10) + 16);
            out1[x + 1u] = (uint8_t)(hearth_video_luma(r11, g11, b11) + 16);
            int r = (r00 + r01 + r10 + r11 + 2) >> 2;
            int g = (g00 + g01 + g10 + g11 + 2) >> 2;
            int b = (b00 + b01 + b10 + b11 + 2) >> 2;
            u_row[x / 2u] = hearth_video_clamp((-38 * r - 74 * g + 112 * b + 32896) >> 8);
            v_row[x / 2u] = hearth_video_clamp((112 * r - 94 * g - 18 * b + 32896) >> 8);
        }
    }
}

static uint8_t hearth_video_clamp_component(int value)
{
    if (value <= 0) return 0u;
    if (value >= 255 * 256) return 255u;
    return (uint8_t)(value >> 8);
}

static int hearth_video_image_valid(const vpx_image_t *image)
{
    if (image == NULL) return 0;
    if (image->fmt != VPX_IMG_FMT_I420) return 0;
    if (image->d_w != HEARTH_VIDEO_WIDTH || image->d_h != HEARTH_VIDEO_HEIGHT) return 0;
    if (image->planes[VPX_PLANE_Y] == NULL || image->planes[VPX_PLANE_U] == NULL ||
        image->planes[VPX_PLANE_V] == NULL) return 0;
    if (image->stride[VPX_PLANE_Y] < (int)HEARTH_VIDEO_WIDTH) return 0;
    if (image->stride[VPX_PLANE_U] < (int)(HEARTH_VIDEO_WIDTH / 2u)) return 0;
    if (image->stride[VPX_PLANE_V] < (int)(HEARTH_VIDEO_WIDTH / 2u)) return 0;
    return 1;
}

static void hearth_video_i420_to_rgba(const vpx_image_t *image, uint8_t *rgba)
{
    const uint8_t *y_plane = image->planes[VPX_PLANE_Y];
    const uint8_t *u_plane = image->planes[VPX_PLANE_U];
    const uint8_t *v_plane = image->planes[VPX_PLANE_V];
    int y_stride = image->stride[VPX_PLANE_Y];
    int uv_stride = image->stride[VPX_PLANE_U];
    for (uint32_t y = 0; y < HEARTH_VIDEO_HEIGHT; y += 2u) {
        const uint8_t *y_row0 = y_plane + (uint64_t)y * (uint64_t)y_stride;
        const uint8_t *y_row1 = y_row0 + (uint64_t)y_stride;
        const uint8_t *u_row = u_plane + (uint64_t)(y / 2u) * (uint64_t)uv_stride;
        const uint8_t *v_row = v_plane + (uint64_t)(y / 2u) * (uint64_t)uv_stride;
        uint8_t *out0 = rgba + (uint64_t)y * HEARTH_VIDEO_WIDTH * 4u;
        uint8_t *out1 = out0 + HEARTH_VIDEO_WIDTH * 4u;
        for (uint32_t x = 0; x < HEARTH_VIDEO_WIDTH; x += 2u) {
            int u = (int)u_row[x / 2u] - 128;
            int v = (int)v_row[x / 2u] - 128;
            for (uint32_t dy = 0; dy < 2u; dy++) {
                const uint8_t *y_row = dy == 0u ? y_row0 : y_row1;
                uint8_t *out = dy == 0u ? out0 : out1;
                for (uint32_t dx = 0; dx < 2u; dx++) {
                    int c = (int)y_row[x + dx] - 16;
                    uint8_t *pixel = out + (uint64_t)(x + dx) * 4u;
                    pixel[0] = hearth_video_clamp_component(298 * c + 409 * v + 128);
                    pixel[1] = hearth_video_clamp_component(298 * c - 100 * u - 208 * v + 128);
                    pixel[2] = hearth_video_clamp_component(298 * c + 516 * u + 128);
                    pixel[3] = 255u;
                }
            }
        }
    }
}

static int hearth_video_packet_valid(const uint8_t *packet, uint64_t length, int *is_keyframe)
{
    if (packet == NULL || length < 3u || length > HEARTH_VIDEO_MAX_FRAME) return 0;
    int keyframe = (packet[0] & 1u) == 0u;
    uint64_t header = keyframe ? 10u : 3u;
    if (length < header) return 0;
    uint32_t tag = (uint32_t)packet[0] | ((uint32_t)packet[1] << 8) | ((uint32_t)packet[2] << 16);
    uint32_t first_part = tag >> 5;
    if (first_part == 0u || (uint64_t)first_part > length - header) return 0;
    if (keyframe) {
        if (packet[3] != 0x9du || packet[4] != 0x01u || packet[5] != 0x2au) return 0;
        uint32_t width = (uint32_t)packet[6] | ((uint32_t)packet[7] << 8);
        uint32_t height = (uint32_t)packet[8] | ((uint32_t)packet[9] << 8);
        if (width != HEARTH_VIDEO_WIDTH || height != HEARTH_VIDEO_HEIGHT) return 0;
    }
    *is_keyframe = keyframe;
    return 1;
}

static uint64_t hearth_video_encoder_for(int camera)
{
    HearthVideoEncoder *encoder = (HearthVideoEncoder *)calloc(1u, sizeof(*encoder));
    if (encoder == NULL) return 0u;
    vpx_codec_iface_t *iface = vpx_codec_vp8_cx();
    vpx_codec_enc_cfg_t cfg;
    if (vpx_codec_enc_config_default(iface, &cfg, 0u) != VPX_CODEC_OK) {
        free(encoder);
        return 0u;
    }
    cfg.g_w = HEARTH_VIDEO_WIDTH;
    cfg.g_h = HEARTH_VIDEO_HEIGHT;
    cfg.g_timebase.num = 1;
    cfg.g_timebase.den = 15;
    cfg.g_pass = VPX_RC_ONE_PASS;
    cfg.g_lag_in_frames = 0;
    cfg.g_threads = 1;
    cfg.rc_end_usage = VPX_CBR;
    cfg.rc_target_bitrate = 1200;
    cfg.rc_min_quantizer = 4;
    cfg.rc_max_quantizer = 56;
    cfg.rc_buf_sz = 1000;
    cfg.rc_buf_initial_sz = 1000;
    cfg.rc_buf_optimal_sz = 1000;
    cfg.rc_dropframe_thresh = 0;
    cfg.rc_resize_allowed = 0;
    cfg.kf_mode = VPX_KF_AUTO;
    cfg.kf_min_dist = 15;
    cfg.kf_max_dist = 15;
    cfg.g_error_resilient = 0;
    if (vpx_codec_enc_init(&encoder->codec, iface, &cfg, 0u) != VPX_CODEC_OK) {
        free(encoder);
        return 0u;
    }
    if (vpx_codec_control(&encoder->codec, VP8E_SET_CPUUSED, 8) != VPX_CODEC_OK ||
        vpx_codec_control(&encoder->codec, VP8E_SET_SCREEN_CONTENT_MODE, camera ? 0u : 1u) != VPX_CODEC_OK ||
        vpx_codec_control(&encoder->codec, VP8E_SET_SHARPNESS, camera ? 3u : 5u) != VPX_CODEC_OK ||
        vpx_codec_control(&encoder->codec, VP8E_SET_STATIC_THRESHOLD, 0u) != VPX_CODEC_OK ||
        vpx_codec_control(&encoder->codec, VP8E_SET_NOISE_SENSITIVITY, 0u) != VPX_CODEC_OK ||
        vpx_codec_control(&encoder->codec, VP8E_SET_ENABLEAUTOALTREF, 0u) != VPX_CODEC_OK ||
        vpx_codec_control(&encoder->codec, VP8E_SET_TOKEN_PARTITIONS, VP8_ONE_TOKENPARTITION) != VPX_CODEC_OK ||
        vpx_codec_control(&encoder->codec, VP8E_SET_MAX_INTRA_BITRATE_PCT, 800u) != VPX_CODEC_OK ||
        !vpx_img_alloc(&encoder->image, VPX_IMG_FMT_I420, HEARTH_VIDEO_WIDTH, HEARTH_VIDEO_HEIGHT, 16)) {
        vpx_codec_destroy(&encoder->codec);
        free(encoder);
        return 0u;
    }
    uint64_t handle = media_register(encoder, ENCODER);
    if (handle == 0u) {
        vpx_codec_destroy(&encoder->codec);
        vpx_img_free(&encoder->image);
        free(encoder);
    }
    return handle;
}

uint64_t hearth_video_encoder(void)
{
    return hearth_video_encoder_for(0);
}

uint64_t hearth_video_encoder_camera(void)
{
    return hearth_video_encoder_for(1);
}

uint64_t hearth_video_encode(uint64_t handle, const uint8_t *rgba, uint64_t rgba_len, int32_t force_keyframe, uint8_t *out, uint64_t out_len)
{
    MediaSlot *slot = media_acquire(handle, ENCODER);
    if (!slot) return 0;
    HearthVideoEncoder *encoder = slot->ptr;
    if (!rgba || rgba_len != HEARTH_VIDEO_RGBA || !out || !out_len) goto fail;
    uint64_t limit = out_len < HEARTH_VIDEO_MAX_FRAME ? out_len : HEARTH_VIDEO_MAX_FRAME;
    hearth_video_rgba_to_i420(rgba, encoder);
    vpx_enc_frame_flags_t flags = (force_keyframe != 0 || encoder->force_keyframe != 0) ? VPX_EFLAG_FORCE_KF : 0u;
    vpx_codec_pts_t pts = (vpx_codec_pts_t)(encoder->frame & 0x7fffffffffffffffULL);
    if (vpx_codec_encode(&encoder->codec, &encoder->image, pts, 1u, flags, VPX_DL_REALTIME) != VPX_CODEC_OK) goto fail;
    encoder->frame++;
    vpx_codec_iter_t iter = NULL;
    const vpx_codec_cx_pkt_t *packet = NULL;
    uint64_t written = 0u;
    while ((packet = vpx_codec_get_cx_data(&encoder->codec, &iter)) != NULL) {
        if (packet->kind != VPX_CODEC_CX_FRAME_PKT) continue;
        uint64_t size = (uint64_t)packet->data.frame.sz;
        if (size == 0u || size > limit || written != 0u) goto fail;
        memcpy(out, packet->data.frame.buf, (size_t)size);
        written = size;
    }
    encoder->force_keyframe = written == 0;
    media_release(slot);
    return written;
fail:
    encoder->force_keyframe = 1;
    media_release(slot);
    return 0;
}

void hearth_video_free_encoder(uint64_t handle)
{
    HearthVideoEncoder *encoder = media_remove(handle, ENCODER);
    if (!encoder) return;
    vpx_codec_destroy(&encoder->codec);
    vpx_img_free(&encoder->image);
    free(encoder);
}

uint64_t hearth_video_decoder(void)
{
    HearthVideoDecoder *decoder = (HearthVideoDecoder *)calloc(1u, sizeof(*decoder));
    if (decoder == NULL) return 0u;
    vpx_codec_dec_cfg_t cfg;
    cfg.threads = 1;
    cfg.w = HEARTH_VIDEO_WIDTH;
    cfg.h = HEARTH_VIDEO_HEIGHT;
    if (vpx_codec_dec_init(&decoder->codec, vpx_codec_vp8_dx(), &cfg, 0u) != VPX_CODEC_OK) {
        free(decoder);
        return 0u;
    }
    decoder->need_keyframe = 1;
    uint64_t handle = media_register(decoder, DECODER);
    if (handle == 0u) {
        vpx_codec_destroy(&decoder->codec);
        free(decoder);
    }
    return handle;
}

int32_t hearth_video_decode(uint64_t handle, const uint8_t *packet, uint64_t packet_len, uint8_t *rgba, uint64_t rgba_len)
{
    MediaSlot *slot = media_acquire(handle, DECODER);
    if (!slot) return 0;
    HearthVideoDecoder *decoder = slot->ptr;
    int is_keyframe = 0;
    if (!rgba || rgba_len != HEARTH_VIDEO_RGBA ||
        !hearth_video_packet_valid(packet, packet_len, &is_keyframe) ||
        (decoder->need_keyframe && !is_keyframe) ||
        vpx_codec_decode(&decoder->codec, packet, (unsigned int)packet_len, NULL, 0u) != VPX_CODEC_OK) goto fail;
    vpx_codec_iter_t iter = NULL;
    vpx_image_t *image = vpx_codec_get_frame(&decoder->codec, &iter);
    if (!hearth_video_image_valid(image)) goto fail;
    hearth_video_i420_to_rgba(image, rgba);
    decoder->need_keyframe = 0;
    media_release(slot);
    return 1;
fail:
    decoder->need_keyframe = 1;
    media_release(slot);
    return 0;
}

void hearth_video_free_decoder(uint64_t handle)
{
    HearthVideoDecoder *decoder = media_remove(handle, DECODER);
    if (!decoder) return;
    vpx_codec_destroy(&decoder->codec);
    free(decoder);
}
