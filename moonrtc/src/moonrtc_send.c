#include "moonrtc_internal.h"

#include <string.h>

int moonrtc_send_audio_packet(moonrtc_t *rtc,
                              const uint8_t *opus_data,
                              size_t len,
                              uint32_t rtp_ts_48khz)
{
    if (!rtc || !opus_data || len == 0 || len > MOONRTC_AUDIO_SLOT_MAX - 32u) {
        return -1;
    }
    if (!atomic_load_explicit(&rtc->connected, memory_order_acquire) ||
        !atomic_load_explicit(&rtc->audio_enabled, memory_order_acquire)) {
        return 0;
    }

    moonrtc_mutex_lock(&rtc->audio_lock);
    uint32_t head = atomic_load_explicit(&rtc->audio_head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&rtc->audio_tail, memory_order_acquire);
    if ((head - tail) >= MOONRTC_AUDIO_RING_SLOTS) {
        moonrtc_mutex_unlock(&rtc->audio_lock);
        return -2;
    }
    moonrtc_audio_slot_t *slot = &rtc->audio_ring[head & MOONRTC_AUDIO_RING_MASK];
    memcpy(slot->data, opus_data, len);
    slot->len = (uint16_t)len;
    slot->rtp_ts = rtp_ts_48khz;
    atomic_store_explicit(&rtc->audio_head, head + 1u, memory_order_release);
    moonrtc_mutex_unlock(&rtc->audio_lock);

    moonrtc_wake_io_thread(rtc);
    return 0;
}

typedef struct slab_emit_ctx_s {
    moonrtc_t *rtc;
    uint32_t cur_idx;
    uint8_t hdr_len;
    uint8_t twcc_offset;
    uint64_t enqueue_ms;
    uint64_t pkts_added;
    int emit_failed;
} slab_emit_ctx_t;

static uint8_t *slab_acquire_cb(void *vctx, size_t *out_cap)
{
    slab_emit_ctx_t *ctx = (slab_emit_ctx_t *)vctx;
    uint8_t *buf = moonrtc_slab_acquire_write(&ctx->rtc->tx_slab, &ctx->cur_idx);
    if (!buf) {
        ctx->emit_failed = 1;
        *out_cap = 0;
        return NULL;
    }
    *out_cap = MOONRTC_SLAB_SLOT_SIZE - 32u; /* leave headroom for SRTP auth tag */
    return buf;
}

static int slab_commit_cb(void *vctx, size_t pkt_len)
{
    slab_emit_ctx_t *ctx = (slab_emit_ctx_t *)vctx;
    if (pkt_len == 0 || pkt_len > MOONRTC_SLAB_SLOT_SIZE - 32u) {
        ctx->emit_failed = 1;
        return -1;
    }

    moonrtc_slab_commit_write_ex(
        &ctx->rtc->tx_slab,
        ctx->cur_idx,
        (uint16_t)pkt_len,
        ctx->hdr_len,
        ctx->twcc_offset,
        ctx->enqueue_ms);
    ctx->pkts_added++;
    if (ctx->pkts_added == 1u || (ctx->pkts_added & 31u) == 0u) {
        moonrtc_wake_io_thread(ctx->rtc);
    }
    return 0;
}

int moonrtc_send_video_frame_ex(moonrtc_t *rtc, const moonrtc_video_frame_t *frame)
{
    if (!rtc || !frame || !frame->data || frame->len == 0) {
        return -1;
    }
    if (!atomic_load_explicit(&rtc->connected, memory_order_acquire) ||
        !atomic_load_explicit(&rtc->video_enabled, memory_order_acquire)) {
        return 0;
    }
    if (!atomic_load_explicit(&rtc->srtp, memory_order_acquire)) {
        return 0;
    }

    slab_emit_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.rtc = rtc;
    ctx.enqueue_ms = moonrtc_now_ms();

    moonrtc_mutex_lock(&rtc->send_lock);
    ctx.hdr_len = (uint8_t)moonrtc_rtp_sender_header_len(&rtc->rtp_sender);
    ctx.twcc_offset = moonrtc_rtp_sender_twcc_offset(&rtc->rtp_sender);

    int pkts;
    if (frame->codec == MOONRTC_CODEC_H265) {
        pkts = moonrtc_h265_packetize_frame(
            &rtc->rtp_sender,
            frame->data, frame->len,
            frame->is_avcc,
            frame->rtp_timestamp_90khz,
            frame->is_keyframe,
            frame->vps, frame->vps_len,
            frame->sps, frame->sps_len,
            frame->pps, frame->pps_len,
            slab_acquire_cb,
            slab_commit_cb,
            &ctx);
    } else {
        pkts = moonrtc_h264_packetize_frame(
            &rtc->rtp_sender,
            frame->data, frame->len,
            frame->is_avcc,
            frame->rtp_timestamp_90khz,
            frame->is_keyframe,
            frame->sps, frame->sps_len,
            frame->pps, frame->pps_len,
            slab_acquire_cb,
            slab_commit_cb,
            &ctx);
    }
    if (pkts > 0) {
        rtc->rtp_sender.last_rtp_mono_ms = ctx.enqueue_ms;
    }
    moonrtc_mutex_unlock(&rtc->send_lock);

    if (ctx.pkts_added > 0) {
        if (pkts > 0) {
            moonrtc_mutex_lock(&rtc->stats_lock);
            rtc->frames_sent++;
            if (frame->is_keyframe) {
                rtc->keyframes_sent++;
            }
            moonrtc_mutex_unlock(&rtc->stats_lock);
        }
        moonrtc_wake_io_thread(rtc);
    }

    if (pkts < 0 && ctx.emit_failed) {
        moonrtc_fire_request_keyframe(rtc);
    }

    return pkts;
}

int moonrtc_send_video_frame(moonrtc_t *rtc,
                             const uint8_t *frame_data,
                             size_t len,
                             int is_avcc,
                             uint32_t rtp_timestamp_90khz,
                             int is_keyframe,
                             const uint8_t *sps,
                             size_t sps_len,
                             const uint8_t *pps,
                             size_t pps_len)
{
    moonrtc_video_frame_t f;
    memset(&f, 0, sizeof(f));
    f.codec = MOONRTC_CODEC_H264;
    f.data = frame_data;
    f.len = len;
    f.is_avcc = is_avcc;
    f.rtp_timestamp_90khz = rtp_timestamp_90khz;
    f.is_keyframe = is_keyframe;
    f.sps = sps;
    f.sps_len = sps_len;
    f.pps = pps;
    f.pps_len = pps_len;
    return moonrtc_send_video_frame_ex(rtc, &f);
}
