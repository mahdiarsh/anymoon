#ifndef MOONRTC_INTERNAL_H
#define MOONRTC_INTERNAL_H

#include "moonrtc.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "moonrtc_platform.h"

/* ---- Slab ring buffer (zero malloc on hot RTP send path) ---- */
#define MOONRTC_SLAB_SLOTS 1024u
#define MOONRTC_SLAB_MASK  (MOONRTC_SLAB_SLOTS - 1u)
#define MOONRTC_SLAB_SLOT_SIZE 1500u

typedef struct moonrtc_slab_slot_s {
    _Alignas(4) uint8_t data[MOONRTC_SLAB_SLOT_SIZE];
    uint16_t len;
    uint8_t hdr_len;
    uint8_t twcc_offset; /* 0 if no TWCC ext, else byte offset of 2-byte BE twcc_seq */
    uint64_t enqueue_ms;
} moonrtc_slab_slot_t;

_Static_assert(_Alignof(moonrtc_slab_slot_t) >= 4 &&
               (sizeof(moonrtc_slab_slot_t) % 4) == 0 &&
               (offsetof(moonrtc_slab_slot_t, data) % 4) == 0,
               "moonrtc_slab_slot_t must be 4-byte aligned for SRTP");

typedef struct moonrtc_slab_s {
    moonrtc_slab_slot_t slots[MOONRTC_SLAB_SLOTS];
    _Atomic uint32_t head; /* producer write index */
    _Atomic uint32_t tail; /* consumer read index */
    _Atomic uint64_t drops;
} moonrtc_slab_t;

void moonrtc_slab_init(moonrtc_slab_t *slab);
uint8_t *moonrtc_slab_acquire_write(moonrtc_slab_t *slab, uint32_t *out_idx);
void moonrtc_slab_commit_write(moonrtc_slab_t *slab, uint32_t idx, uint16_t len, uint64_t enqueue_ms);
void moonrtc_slab_commit_write_ex(moonrtc_slab_t *slab,
                                  uint32_t idx,
                                  uint16_t len,
                                  uint8_t hdr_len,
                                  uint8_t twcc_offset,
                                  uint64_t enqueue_ms);
const uint8_t *moonrtc_slab_peek_read(moonrtc_slab_t *slab, uint32_t *out_idx, uint16_t *out_len, uint64_t *out_enqueue_ms);
moonrtc_slab_slot_t *moonrtc_slab_peek_slot(moonrtc_slab_t *slab, uint32_t *out_idx);
void moonrtc_slab_release_read(moonrtc_slab_t *slab, uint32_t idx);

/* ---- SDP Parser & Answer Generator ---- */
#define MOONRTC_MAX_CANDIDATES 16
#define MOONRTC_MAX_MSECTIONS 8

typedef enum {
    MOONRTC_SETUP_ACTPASS = 0,
    MOONRTC_SETUP_ACTIVE,
    MOONRTC_SETUP_PASSIVE
} moonrtc_setup_t;

typedef struct moonrtc_sdp_candidate_s {
    char ip[64];
    uint16_t port;
} moonrtc_sdp_candidate_t;

typedef enum {
    MOONRTC_DIR_SENDRECV = 0,
    MOONRTC_DIR_RECVONLY,
    MOONRTC_DIR_SENDONLY,
    MOONRTC_DIR_INACTIVE
} moonrtc_sdp_dir_t;

typedef struct moonrtc_sdp_msection_s {
    char kind[16];      /* "video", "audio", "application" */
    char proto[32];     /* "UDP/TLS/RTP/SAVPF", "UDP/DTLS/SCTP", etc. */
    char first_fmt[32]; /* first payload token for rejected m-lines */
    char mid[32];
    uint16_t port;      /* offered port (0 if rejected or bundle-only) */
    int bundle_only;    /* 1 if a=bundle-only present */
    moonrtc_sdp_dir_t direction;
} moonrtc_sdp_msection_t;

typedef struct moonrtc_sdp_offer_s {
    char remote_ufrag[257];
    char remote_pwd[257];
    char remote_fingerprint[128]; /* "AA:BB:..." uppercase hex */
    moonrtc_setup_t remote_setup;

    int has_video;
    char video_mid[32];
    moonrtc_video_codec_t video_codec;
    uint8_t video_pt;
    uint8_t h264_pt; /* mirrors video_pt when codec == H264 */
    uint8_t rtx_pt;  /* 0 if RTX not offered for selected video_pt */
    char h264_profile_level_id[16];
    int h264_packetization_mode;
    char video_fmtp[128]; /* raw fmtp for H.265 (or H.264) */

    int rtcp_mux;
    int fb_nack;
    int fb_nack_pli;
    int fb_ccm_fir;
    int fb_transport_cc;
    uint8_t playout_delay_ext_id; /* 1..14 if negotiated, 0 if absent */
    uint8_t twcc_ext_id;          /* 1..14 if negotiated, 0 if absent */

    int has_audio;
    char audio_mid[32];
    uint8_t audio_pt; /* Opus payload type (opus/48000/2) */
    int audio_stereo; /* 1 if stereo=1 / sprop-stereo=1 offered */
    char audio_fmtp[128];

    int has_application;
    char app_mid[32];
    uint16_t sctp_port;
    uint32_t max_message_size;

    int video_mline_idx;
    int audio_mline_idx;
    int app_mline_idx;

    moonrtc_sdp_msection_t msections[MOONRTC_MAX_MSECTIONS];
    size_t msection_count;

    char bundle_mids[MOONRTC_MAX_MSECTIONS][32];
    size_t bundle_mid_count;

    moonrtc_sdp_candidate_t candidates[MOONRTC_MAX_CANDIDATES];
    size_t candidate_count;
} moonrtc_sdp_offer_t;

typedef struct moonrtc_sdp_answer_params_s {
    const moonrtc_sdp_offer_t *offer;
    const char *local_ufrag;
    const char *local_pwd;
    const char *local_fingerprint;
    int local_is_dtls_server;
    uint32_t video_ssrc;
    uint32_t rtx_ssrc;
    uint32_t audio_ssrc;
    int accept_audio;
    int accept_application;
    uint32_t sdp_version;
    uint16_t local_port;
    const char *const *host_ips;
    size_t host_ip_count;
    const char *srflx_ip;
    uint16_t srflx_port;
} moonrtc_sdp_answer_params_t;

int moonrtc_sdp_parse_offer(const char *sdp, moonrtc_sdp_offer_t *out);
int moonrtc_sdp_parse_offer_ex(const char *sdp, const char *preferred_codec, moonrtc_sdp_offer_t *out);
int moonrtc_sdp_generate_answer(const moonrtc_sdp_answer_params_t *params,
                                char *out_buf,
                                size_t out_cap);

/* ---- ICE / STUN ---- */
typedef enum {
    MOONRTC_PKT_UNKNOWN = 0,
    MOONRTC_PKT_STUN,
    MOONRTC_PKT_DTLS,
    MOONRTC_PKT_RTP,
    MOONRTC_PKT_RTCP
} moonrtc_pkt_kind_t;

moonrtc_pkt_kind_t moonrtc_demux_packet(const uint8_t *buf, size_t len);
uint32_t moonrtc_crc32(const uint8_t *data, size_t len);

typedef struct moonrtc_stun_tx_s {
    uint8_t id[12];
    struct sockaddr_storage dest;
    uint64_t sent_us;
} moonrtc_stun_tx_t;

int moonrtc_sockaddr_eq(const struct sockaddr *a, const struct sockaddr *b);

int moonrtc_stun_build_binding_response(const uint8_t tx_id[12],
                                        const struct sockaddr *mapped_addr,
                                        const char *local_pwd,
                                        int use_sha256,
                                        uint8_t *out_buf,
                                        size_t out_cap);

int moonrtc_stun_handle_packet(const uint8_t *pkt,
                               size_t pkt_len,
                               const struct sockaddr *from,
                               const char *local_ufrag,
                               const char *local_pwd,
                               const char *remote_ufrag,
                               const char *remote_pwd,
                               const moonrtc_stun_tx_t *expected_txs,
                               size_t expected_tx_count,
                               uint8_t *resp_buf,
                               size_t resp_cap,
                               int *out_is_binding_request,
                               int *out_use_candidate,
                               int *out_is_binding_response,
                               int *out_matched_tx_idx,
                               int *out_error_code);

int moonrtc_stun_build_binding_request(const char *remote_ufrag,
                                       const char *local_ufrag,
                                       const char *remote_pwd,
                                       uint64_t tie_breaker,
                                       const uint8_t tx_id[12],
                                       uint8_t *out_buf,
                                       size_t out_cap);

int moonrtc_stun_build_simple_binding_request(const uint8_t tx_id[12],
                                              uint8_t *out_buf,
                                              size_t out_cap);

int moonrtc_stun_parse_xor_mapped_address(const uint8_t *pkt,
                                          size_t pkt_len,
                                          const uint8_t expected_tx_id[12],
                                          char *out_ip,
                                          size_t out_ip_cap,
                                          uint16_t *out_port);

/* ---- DTLS ---- */
#define MOONRTC_SRTP_AES128_CM_HMAC_SHA1_80 0x0001u

typedef struct moonrtc_dtls_s moonrtc_dtls_t;

typedef int (*moonrtc_dtls_send_cb_t)(void *ctx, const uint8_t *buf, size_t len);

typedef struct moonrtc_srtp_keys_s {
    uint16_t profile; /* MOONRTC_SRTP_AES128_CM_HMAC_SHA1_80 */
    uint8_t local_key[32];
    size_t local_key_len; /* key + salt */
    uint8_t remote_key[32];
    size_t remote_key_len; /* key + salt */
} moonrtc_srtp_keys_t;

moonrtc_dtls_t *moonrtc_dtls_create(void);
void moonrtc_dtls_destroy(moonrtc_dtls_t *dtls);
const char *moonrtc_dtls_fingerprint(const moonrtc_dtls_t *dtls);

int moonrtc_dtls_start(moonrtc_dtls_t *dtls,
                       int is_server,
                       const char *expected_remote_fp,
                       moonrtc_dtls_send_cb_t send_cb,
                       void *send_ctx);

int moonrtc_dtls_feed_packet(moonrtc_dtls_t *dtls,
                             const uint8_t *buf,
                             size_t len,
                             moonrtc_srtp_keys_t *out_keys);

int moonrtc_dtls_tick(moonrtc_dtls_t *dtls, moonrtc_srtp_keys_t *out_keys);

int moonrtc_dtls_is_connected(const moonrtc_dtls_t *dtls);
int moonrtc_dtls_send_close_notify(moonrtc_dtls_t *dtls);
int moonrtc_dtls_read_app_data(moonrtc_dtls_t *dtls, uint8_t *out_buf, size_t out_cap);
int moonrtc_dtls_write_app_data(moonrtc_dtls_t *dtls, const uint8_t *buf, size_t len);
int moonrtc_dtls_flush_tx(moonrtc_dtls_t *dtls);
int moonrtc_dtls_has_pending_rx(const moonrtc_dtls_t *dtls);

/* ---- Pure C11 RFC 3711 SRTP / SRTCP (Mbed TLS AES-128-CTR + HMAC-SHA1-80) ---- */
typedef struct moonrtc_srtp_s moonrtc_srtp_t;

int moonrtc_srtp_global_init(void);
moonrtc_srtp_t *moonrtc_srtp_create(const moonrtc_srtp_keys_t *keys);
void moonrtc_srtp_destroy(moonrtc_srtp_t *srtp);

int moonrtc_srtp_protect_rtp(moonrtc_srtp_t *srtp, uint8_t *buf, int *len_io, int max_cap);
int moonrtc_srtp_unprotect_rtp(moonrtc_srtp_t *srtp, uint8_t *buf, int *len_io);
int moonrtc_srtp_protect_rtcp(moonrtc_srtp_t *srtp, uint8_t *buf, int *len_io, int max_cap);
int moonrtc_srtp_unprotect_rtcp(moonrtc_srtp_t *srtp, uint8_t *buf, int *len_io);

/* ---- RTP / RTCP (RFC 6184 H.264, RFC 7798 H.265, RFC 4585 NACK, RFC 4588 RTX) ---- */
typedef struct moonrtc_rtp_sender_s {
    uint32_t ssrc;
    uint16_t seq;
    uint8_t pt;
    uint8_t playout_delay_ext_id; /* 1..14 to emit RFC 8285 playout-delay ext, 0 = disabled */
    uint8_t twcc_ext_id;          /* 1..14 to emit RFC 8285 transport-wide-cc ext, 0 = disabled */
    uint16_t max_payload;         /* e.g. 1180 */
    atomic_uint playout_delay_packed; /* (min_10ms << 12) | max_10ms */
    uint32_t packets_sent;
    uint32_t octets_sent;
    uint32_t last_rtp_ts;
    uint64_t last_rtp_mono_ms;
} moonrtc_rtp_sender_t;

void moonrtc_rtp_sender_init(moonrtc_rtp_sender_t *sender,
                             uint32_t ssrc,
                             uint8_t pt,
                             uint16_t max_payload);

void moonrtc_rtp_sender_set_playout_delay(moonrtc_rtp_sender_t *sender,
                                          uint8_t ext_id);

void moonrtc_rtp_sender_update_playout_delay(moonrtc_rtp_sender_t *sender,
                                             double rtt_ms);

void moonrtc_rtp_sender_set_twcc(moonrtc_rtp_sender_t *sender,
                                 uint8_t ext_id);

size_t moonrtc_rtp_sender_header_len(const moonrtc_rtp_sender_t *sender);
uint8_t moonrtc_rtp_sender_twcc_offset(const moonrtc_rtp_sender_t *sender);

typedef uint8_t *(*moonrtc_rtp_acquire_buf_t)(void *ctx, size_t *out_cap);
typedef int (*moonrtc_rtp_commit_buf_t)(void *ctx, size_t pkt_len);

int moonrtc_h264_packetize_frame(moonrtc_rtp_sender_t *sender,
                                 const uint8_t *frame,
                                 size_t frame_len,
                                 int is_avcc,
                                 uint32_t rtp_ts,
                                 int is_keyframe,
                                 const uint8_t *sps,
                                 size_t sps_len,
                                 const uint8_t *pps,
                                 size_t pps_len,
                                 moonrtc_rtp_acquire_buf_t acquire_buf,
                                 moonrtc_rtp_commit_buf_t commit_buf,
                                 void *ctx);

int moonrtc_h265_packetize_frame(moonrtc_rtp_sender_t *sender,
                                 const uint8_t *frame,
                                 size_t frame_len,
                                 int is_avcc,
                                 uint32_t rtp_ts,
                                 int is_keyframe,
                                 const uint8_t *vps,
                                 size_t vps_len,
                                 const uint8_t *sps,
                                 size_t sps_len,
                                 const uint8_t *pps,
                                 size_t pps_len,
                                 moonrtc_rtp_acquire_buf_t acquire_buf,
                                 moonrtc_rtp_commit_buf_t commit_buf,
                                 void *ctx);

/* Builds an RFC 4588 RTX packet from an unencrypted original RTP packet.
 * Returns total unencrypted RTX packet length, or <0 on error. */
int moonrtc_rtp_build_rtx_packet(const uint8_t *orig_pkt,
                                 size_t orig_hdr_len,
                                 size_t orig_payload_len,
                                 uint8_t rtx_pt,
                                 uint32_t rtx_ssrc,
                                 uint16_t rtx_seq,
                                 uint8_t twcc_offset,
                                 uint16_t twcc_seq,
                                 uint8_t *out_buf,
                                 size_t out_cap);

int moonrtc_rtcp_build_sr(const moonrtc_rtp_sender_t *sender,
                          uint64_t now_us_unix,
                          uint64_t now_ms_mono,
                          uint8_t *out_buf,
                          size_t out_cap);

int moonrtc_rtcp_build_sr_clock(const moonrtc_rtp_sender_t *sender,
                                uint32_t clock_rate_hz,
                                uint64_t now_us_unix,
                                uint64_t now_ms_mono,
                                uint8_t *out_buf,
                                size_t out_cap);

typedef struct moonrtc_rtcp_fir_state_s {
    int has_seq;
    uint8_t last_seq;
} moonrtc_rtcp_fir_state_t;

#define MOONRTC_MAX_NACK_SEQS 256u

typedef struct moonrtc_rtcp_events_s {
    int got_rr;
    int got_pli;
    int got_fir;
    int got_nack;
    int got_twcc;
    double rtt_ms; /* > 0 if computed from LSR/DLSR */
    uint16_t nack_seqs[MOONRTC_MAX_NACK_SEQS];
    size_t nack_seq_count;
    const uint8_t *twcc_pkt;
    size_t twcc_len;
} moonrtc_rtcp_events_t;

void moonrtc_rtcp_parse_compound(const uint8_t *pkt,
                                 size_t len,
                                 uint32_t local_ssrc,
                                 uint64_t now_us_unix,
                                 moonrtc_rtcp_fir_state_t *fir_state,
                                 moonrtc_rtcp_events_t *out_events);

#include "moonrtc_bwe.h"

/* ---- Pure C11 SCTP-over-DTLS (RFC 4960/8261) + DCEP (RFC 8832) ---- */
#define MOONRTC_SCTP_MAX_MSG_SIZE 262144u

typedef struct moonrtc_sctp_s moonrtc_sctp_t;

typedef int (*moonrtc_sctp_send_cb_t)(void *ctx, const uint8_t *buf, size_t len);
typedef void (*moonrtc_sctp_dc_open_cb_t)(void *ctx, uint16_t stream_id, const char *label);
typedef void (*moonrtc_sctp_dc_msg_cb_t)(void *ctx, uint16_t stream_id, uint32_t ppid,
                                         const uint8_t *data, size_t len);

typedef struct moonrtc_sctp_config_s {
    uint16_t local_port;
    uint16_t remote_port;
    int is_client; /* 1 = active initiator (DTLS client), 0 = passive (DTLS server) */
    void *cb_ctx;
    moonrtc_sctp_send_cb_t send_cb;
    moonrtc_sctp_dc_open_cb_t on_dc_open;
    moonrtc_sctp_dc_msg_cb_t on_dc_message;
} moonrtc_sctp_config_t;

uint32_t moonrtc_crc32c(const uint8_t *data, size_t len);

moonrtc_sctp_t *moonrtc_sctp_create(const moonrtc_sctp_config_t *cfg);
void moonrtc_sctp_destroy(moonrtc_sctp_t *sctp);
void moonrtc_sctp_start(moonrtc_sctp_t *sctp, uint64_t now_ms);
int moonrtc_sctp_feed_packet(moonrtc_sctp_t *sctp, const uint8_t *pkt, size_t len, uint64_t now_ms);
void moonrtc_sctp_tick(moonrtc_sctp_t *sctp, uint64_t now_ms);

/* Thread-safe enqueue for user UTF-8 string messages (drains on I/O thread). */
int moonrtc_sctp_enqueue_text(moonrtc_sctp_t *sctp, const char *utf8, size_t len);

/* Direct I/O-thread send of a message on a specific stream/PPID (used for DCEP & tests). */
int moonrtc_sctp_send_message(moonrtc_sctp_t *sctp,
                              uint16_t stream_id,
                              uint32_t ppid,
                              const uint8_t *data,
                              size_t len,
                              uint64_t now_ms);

int moonrtc_sctp_is_established(const moonrtc_sctp_t *sctp);
int moonrtc_sctp_is_dc_open(const moonrtc_sctp_t *sctp);

/* ---- Session internal state & cross-module declarations ---- */
#define MOONRTC_STUN_TX_RING 32u
#define MOONRTC_HISTORY_SLOTS 2048u
#define MOONRTC_HISTORY_MASK  (MOONRTC_HISTORY_SLOTS - 1u)
#define MOONRTC_AUDIO_RING_SLOTS 64u
#define MOONRTC_AUDIO_RING_MASK  (MOONRTC_AUDIO_RING_SLOTS - 1u)
#define MOONRTC_AUDIO_SLOT_MAX   512u

typedef struct moonrtc_audio_slot_s {
    _Alignas(4) uint8_t data[MOONRTC_AUDIO_SLOT_MAX];
    uint16_t len;
    uint32_t rtp_ts;
} moonrtc_audio_slot_t;

typedef struct moonrtc_rtp_hist_entry_s {
    uint16_t seq;
    uint16_t hdr_len;
    uint16_t payload_len;
    uint8_t valid;
    uint8_t twcc_offset;
    uint64_t send_ms;
    uint64_t last_rtx_ms;
    uint8_t data[MOONRTC_SLAB_SLOT_SIZE];
} moonrtc_rtp_hist_entry_t;

struct moonrtc_s {
    moonrtc_config_t config;

    moonrtc_sock_t sock;
    int is_dual_stack;
    uint16_t local_port;
#if defined(_WIN32)
    moonrtc_sock_t wake_sock;
#else
    int wake_pipe[2];
#endif
    _Atomic int tailscale_only;

    char local_ufrag[16];
    char local_pwd[32];
    char preferred_codec[16];
    uint64_t ice_tie_breaker;
    uint32_t video_ssrc;
    uint32_t rtx_ssrc;
    uint32_t audio_ssrc;
    uint32_t sdp_version;

    moonrtc_stun_tx_t stun_txs[MOONRTC_STUN_TX_RING];
    size_t stun_tx_count;
    size_t stun_tx_next;

    moonrtc_sdp_offer_t offer;
    int has_offer;
    int local_is_dtls_server;

    struct sockaddr_storage remote_candidates[MOONRTC_MAX_CANDIDATES];
    socklen_t remote_candidate_lens[MOONRTC_MAX_CANDIDATES];
    size_t remote_candidate_count;
    moonrtc_mutex_t cand_lock;
    char srflx_ip[64];
    uint16_t srflx_port;
    int has_srflx;
    struct sockaddr_storage remote_addr;
    socklen_t remote_addr_len;
    int has_remote_addr;
    int remote_nominated;
    struct sockaddr_storage pending_remote_addr;
    socklen_t pending_remote_addr_len;
    int has_pending_remote_addr;
    uint64_t last_consent_ms;
    uint64_t ice_start_ms;

    moonrtc_dtls_t *dtls;
    moonrtc_sctp_t *sctp;
    _Atomic uint32_t peer_max_dc_msg_size;
    _Atomic(moonrtc_srtp_t *) srtp;

    moonrtc_rtp_sender_t rtp_sender;
    moonrtc_rtp_sender_t audio_rtp_sender;
    moonrtc_rtcp_fir_state_t fir_state;
    moonrtc_mutex_t send_lock;
    moonrtc_slab_t tx_slab;

    /* Priority audio ring (zero malloc, bypasses video pacer) */
    moonrtc_mutex_t audio_lock;
    moonrtc_audio_slot_t audio_ring[MOONRTC_AUDIO_RING_SLOTS];
    _Atomic uint32_t audio_head;
    _Atomic uint32_t audio_tail;
    _Atomic int video_enabled;
    _Atomic int audio_enabled;
    _Atomic uint8_t audio_pt;
    _Atomic int audio_stereo;

    /* I/O-thread-only TX/RTX/BWE/Pacer state (zero lock contention on hot path) */
    uint16_t rtx_seq;
    uint16_t twcc_seq;
    int has_protected_slot;
    uint32_t protected_slot_idx;
    uint16_t protected_slot_twcc_seq;
    int protected_slot_has_twcc;
    double pacer_tokens_bytes;
    uint64_t pacer_last_us;
    uint64_t pacer_next_wait_us;
    double io_rtt_ms;
    int tx_mid_frame;
    uint32_t tx_mid_frame_ts;
    uint64_t socket_stall_since_ms;
    moonrtc_bwe_t bwe;
    moonrtc_rtp_hist_entry_t rtp_history[MOONRTC_HISTORY_SLOTS];

    /* Atomic bitrate limit updates from API thread -> I/O thread */
    _Atomic uint32_t desired_min_bps;
    _Atomic uint32_t desired_max_bps;
    _Atomic int limits_dirty;

#if defined(_WIN32)
    HANDLE io_thread;
    DWORD io_thread_id;
#else
    pthread_t io_thread;
#endif
    int io_thread_started;
    _Atomic int stop_flag;
    _Atomic int destroy_deferred;

    _Atomic int connected;
    _Atomic int ice_connected;
    _Atomic int ice_failed;
    _Atomic int dtls_connected;
    _Atomic int dtls_failed;
    _Atomic int disconnected_notified;
    _Atomic uint64_t last_kf_req_ms;

    moonrtc_mutex_t stats_lock;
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
    char negotiated_profile_level_id[16];
    char negotiated_fmtp[128];
    char remote_ip[64];
    uint16_t remote_port;
};

/* Crypto helpers (moonrtc_crypto.c) */
int moonrtc_random_bytes(uint8_t *out, size_t len);
void moonrtc_zeroize(void *buf, size_t len);
int moonrtc_hmac_sha1(const uint8_t *key, size_t key_len,
                      const uint8_t *data, size_t data_len,
                      uint8_t out[20]);
int moonrtc_hmac_sha256(const uint8_t *key, size_t key_len,
                        const uint8_t *data, size_t data_len,
                        uint8_t out[32]);
/* Core session resources (moonrtc.c) */
void moonrtc_free_resources(moonrtc_t *rtc);

/* Transport & I/O loop (moonrtc_transport.c) */
int moonrtc_is_tailscale_sockaddr(const struct sockaddr_storage *ss);
int moonrtc_normalize_peer_addr(const moonrtc_t *rtc,
                                const struct sockaddr_storage *in,
                                struct sockaddr_storage *out,
                                socklen_t *out_len);
void moonrtc_wake_io_thread(moonrtc_t *rtc);
int moonrtc_dtls_udp_send_cb(void *ctx, const uint8_t *buf, size_t len);
int moonrtc_sctp_dtls_send_cb(void *ctx, const uint8_t *buf, size_t len);
void moonrtc_sctp_dc_open_cb(void *ctx, uint16_t stream_id, const char *label);
void moonrtc_sctp_dc_msg_cb(void *ctx, uint16_t stream_id, uint32_t ppid,
                            const uint8_t *data, size_t len);
void moonrtc_fire_target_bitrate(moonrtc_t *rtc, uint32_t bitrate_bps);
void moonrtc_fire_request_keyframe(moonrtc_t *rtc);
int moonrtc_transport_start_io(moonrtc_t *rtc);

/* Media TX/RX, pacer, NACK/RTX, RTCP (moonrtc_media.c) */
int moonrtc_maybe_send_rtcp_sr(moonrtc_t *rtc);
void moonrtc_handle_rtcp_packet(moonrtc_t *rtc, uint8_t *rx_buf, size_t len);
void moonrtc_drain_audio_ring(moonrtc_t *rtc);
int moonrtc_drain_tx_slab(moonrtc_t *rtc);

/* ---- Utility ---- */
uint64_t moonrtc_now_ms(void);
uint64_t moonrtc_now_us(void);
uint64_t moonrtc_now_unix_us(void);

#endif /* MOONRTC_INTERNAL_H */
