#ifndef MOONRTC_H
#define MOONRTC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct moonrtc_s moonrtc_t;

typedef enum {
    MOONRTC_CODEC_H264 = 0,
    MOONRTC_CODEC_H265 = 1
} moonrtc_video_codec_t;

typedef struct moonrtc_config_s {
    void *user_data;
    void (*on_connected)(void *user_data);
    void (*on_disconnected)(void *user_data);
    void (*on_request_keyframe)(void *user_data);
    void (*on_target_bitrate)(void *user_data, uint32_t bitrate_bps);
    void (*on_datachannel_open)(void *user_data, const char *label);
    void (*on_datachannel_message)(void *user_data, const uint8_t *data, size_t len);
    void (*on_ice_failed)(void *user_data, const char *reason);
    uint32_t max_bitrate_bps;
    uint32_t min_bitrate_bps;
    uint16_t mtu;
    int tailscale_only; /* 0 = allow any peer (direct/loopback), 1 = Tailscale CGNAT/ULA only */
} moonrtc_config_t;

typedef struct moonrtc_video_frame_s {
    moonrtc_video_codec_t codec;
    const uint8_t *data;
    size_t len;
    int is_avcc; /* 1 = 4-byte BE length-prefixed (AVCC/HVCC), 0 = Annex B */
    uint32_t rtp_timestamp_90khz;
    int is_keyframe;
    const uint8_t *vps;
    size_t vps_len;
    const uint8_t *sps;
    size_t sps_len;
    const uint8_t *pps;
    size_t pps_len;
} moonrtc_video_frame_t;

typedef struct moonrtc_stats_s {
    int connected;
    int ice_connected;
    int dtls_connected;
    uint64_t packets_sent;
    uint64_t bytes_sent;
    uint64_t frames_sent;
    uint64_t keyframes_sent;
    uint64_t pli_count;
    uint64_t fir_count;
    uint64_t nack_count;
    uint64_t retransmitted_packets_sent;
    uint64_t retransmitted_bytes_sent;
    uint64_t rtcp_sr_sent;
    uint64_t rtcp_rr_received;
    uint64_t slab_drops;
    uint64_t audio_packets_sent;
    uint64_t audio_bytes_sent;
    double rtt_ms;
    uint32_t available_outgoing_bitrate_bps;
    uint32_t target_bitrate_bps;
    moonrtc_video_codec_t negotiated_codec;
    uint8_t negotiated_h264_pt;
    uint8_t negotiated_video_pt;
    uint8_t negotiated_rtx_pt;
    uint8_t negotiated_twcc_ext_id;
    uint8_t negotiated_audio_pt;
    int audio_enabled;
    int audio_stereo;
    int sctp_connected;
    int datachannel_open;
    int ice_failed;
    char srflx_ip[64];
    uint16_t srflx_port;
    char remote_ip[64];
    uint16_t remote_port;
    char negotiated_profile_level_id[16];
    char negotiated_fmtp[128];
} moonrtc_stats_t;

/*
 * Creates a MoonRTC session: binds a non-blocking ephemeral UDP socket,
 * generates an ephemeral self-signed ECDSA P-256 DTLS certificate + SHA-256
 * fingerprint, and initializes pre-allocated 1500-byte packet slabs.
 */
moonrtc_t *moonrtc_create(const moonrtc_config_t *config);

/*
 * Stops the background I/O thread, closes the socket, and frees all resources.
 * Safe to call with NULL.
 */
void moonrtc_destroy(moonrtc_t *rtc);

/*
 * Sets the preferred video codec ("H265", "HEVC", "H264", or NULL for default H264)
 * before calling moonrtc_handle_offer().
 */
void moonrtc_set_preferred_codec(moonrtc_t *rtc, const char *codec);

/*
 * Enables (1) or disables (0) strict Tailscale-only ICE/UDP enforcement
 * (100.64.0.0/10 and fd7a:115c:a1e0::/48) before calling moonrtc_handle_offer().
 */
void moonrtc_set_tailscale_only(moonrtc_t *rtc, int enabled);

/*
 * Updates BWE bitrate bounds (thread-safe). Pass 0 for min_bps to keep default (300 kbps).
 */
void moonrtc_set_bitrate_limits(moonrtc_t *rtc, uint32_t min_bps, uint32_t max_bps);

/*
 * Parses an SDP Offer, starts the dedicated ICE/DTLS/SRTP/RTCP I/O thread,
 * and writes an RFC 4566/8843 SDP Answer into answer_buf.
 * Returns 0 on success, negative error code on failure.
 */
int moonrtc_handle_offer(moonrtc_t *rtc,
                         const char *offer_sdp,
                         const char *const *host_ips,
                         size_t host_ip_count,
                         char *answer_buf,
                         size_t answer_cap);

/*
 * Renegotiates an updated SDP Offer on an existing session (e.g., late audio enable)
 * without resetting ICE, DTLS, SRTP, SCTP, or video state.
 * Returns 0 on success, negative error code on failure.
 */
int moonrtc_renegotiate_offer(moonrtc_t *rtc,
                              const char *offer_sdp,
                              const char *const *host_ips,
                              size_t host_ip_count,
                              char *answer_buf,
                              size_t answer_cap);

/*
 * Enqueues a UTF-8 DataChannel message (up to 262,144 bytes) for reliable ordered
 * SCTP-over-DTLS delivery on the I/O thread. Thread-safe.
 * Returns 0 on success, negative on error or if DataChannel is not open.
 */
int moonrtc_send_datachannel(moonrtc_t *rtc, const char *utf8, size_t len);

/*
 * Enqueues an encoded Opus audio packet into the priority audio ring (zero malloc,
 * bypasses video pacer) for immediate SRTP transmission on the I/O thread. Thread-safe.
 * Returns 0 on success, negative on error.
 */
int moonrtc_send_audio_packet(moonrtc_t *rtc,
                              const uint8_t *opus_data,
                              size_t len,
                              uint32_t rtp_ts_48khz);

/*
 * Packetizes an H.264 or H.265 video frame directly into the pre-allocated
 * slab ring buffer with zero malloc on the hot path.
 * Returns number of RTP packets enqueued (>= 0), or negative on error.
 */
int moonrtc_send_video_frame_ex(moonrtc_t *rtc, const moonrtc_video_frame_t *frame);

/*
 * Legacy H.264 convenience wrapper around moonrtc_send_video_frame_ex.
 */
int moonrtc_send_video_frame(moonrtc_t *rtc,
                             const uint8_t *frame_data,
                             size_t len,
                             int is_avcc,
                             uint32_t rtp_timestamp_90khz,
                             int is_keyframe,
                             const uint8_t *sps,
                             size_t sps_len,
                             const uint8_t *pps,
                             size_t pps_len);

/*
 * Copies current transport statistics into *out. Thread-safe.
 */
void moonrtc_get_stats(moonrtc_t *rtc, moonrtc_stats_t *out);

/*
 * Returns the bound local UDP port (host byte order), or 0 if invalid.
 */
uint16_t moonrtc_local_port(const moonrtc_t *rtc);

/*
 * Performs a lightweight RFC 5389 STUN Binding Request on the session's bound
 * UDP socket to discover the server-reflexive (srflx) WAN IP:port mapping.
 * Call before moonrtc_handle_offer() so the SDP Answer includes a `typ srflx`
 * candidate for direct UDP hole punching.
 * Returns 0 on success, negative on timeout/error.
 */
int moonrtc_gather_srflx(moonrtc_t *rtc,
                         const char *stun_host,
                         uint16_t stun_port,
                         uint32_t timeout_ms,
                         char *out_ip,
                         size_t out_ip_cap,
                         uint16_t *out_port);

/*
 * Thread-safe Trickle ICE: adds a remote UDP candidate (host or srflx) to the
 * active session and wakes the I/O thread to immediately send outbound STUN
 * connectivity checks for NAT hole punching.
 * Returns 0 on success, negative on error or if rejected by tailscale_only.
 */
int moonrtc_add_remote_candidate(moonrtc_t *rtc, const char *ip, uint16_t port);

/*
 * Parses an SDP candidate attribute (e.g. "candidate:1 1 udp 1686052607 198.51.100.9 50000 typ srflx ...")
 * and registers its UDP endpoint via moonrtc_add_remote_candidate().
 * Returns 0 on success, negative if ignored (e.g. TCP/relay) or invalid.
 */
int moonrtc_add_remote_candidate_sdp(moonrtc_t *rtc, const char *candidate_line);

#ifdef __cplusplus
}
#endif

#endif /* MOONRTC_H */
