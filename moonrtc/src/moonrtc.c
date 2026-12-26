#include "moonrtc_internal.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <mswsock.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/time.h>
#if !defined(__APPLE__)
#include <sys/random.h>
#endif
#endif

#if defined(_WIN32)
static moonrtc_once_t g_wsa_once = MOONRTC_ONCE_INIT;
static int g_wsa_status = -1;
static void wsa_init_once(void)
{
    WSADATA wsa;
    g_wsa_status = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) ? 0 : -1;
}
static int ensure_wsa_init(void)
{
    moonrtc_once(&g_wsa_once, wsa_init_once);
    return g_wsa_status;
}

static uint64_t qpc_freq_hz(void)
{
    static _Atomic uint64_t freq = 0;
    uint64_t f = atomic_load_explicit(&freq, memory_order_relaxed);
    if (f == 0) {
        LARGE_INTEGER li;
        QueryPerformanceFrequency(&li);
        f = (li.QuadPart > 0) ? (uint64_t)li.QuadPart : 10000000ULL;
        atomic_store_explicit(&freq, f, memory_order_relaxed);
    }
    return f;
}

uint64_t moonrtc_now_ms(void)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    uint64_t f = qpc_freq_hz();
    uint64_t c = (uint64_t)now.QuadPart;
    return (c / f) * 1000ULL + ((c % f) * 1000ULL) / f;
}

uint64_t moonrtc_now_us(void)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    uint64_t f = qpc_freq_hz();
    uint64_t c = (uint64_t)now.QuadPart;
    return (c / f) * 1000000ULL + ((c % f) * 1000000ULL) / f;
}

uint64_t moonrtc_now_unix_us(void)
{
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER uli;
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    uint64_t us1601 = uli.QuadPart / 10ULL;
    const uint64_t k_epoch_diff_us = 11644473600000000ULL;
    return (us1601 > k_epoch_diff_us) ? (us1601 - k_epoch_diff_us) : 0ULL;
}
#else
uint64_t moonrtc_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

uint64_t moonrtc_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000L);
}

uint64_t moonrtc_now_unix_us(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000000ULL + (uint64_t)tv.tv_usec;
}
#endif

static int random_alnum(char *out, size_t count)
{
    static const char k_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    uint8_t raw[64];
    size_t n = count < sizeof(raw) ? count : sizeof(raw);
    if (moonrtc_random_bytes(raw, n) != 0) {
        out[0] = '\0';
        return -1;
    }
    for (size_t i = 0; i < n; i++) {
        out[i] = k_chars[raw[i] % (sizeof(k_chars) - 1u)];
    }
    out[n] = '\0';
    return 0;
}

static void set_nonblocking(moonrtc_sock_t fd)
{
#if defined(_WIN32)
    u_long one = 1;
    (void)ioctlsocket(fd, FIONBIO, &one);
#else
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
#endif
}

static void disable_udp_connreset(moonrtc_sock_t fd)
{
#if defined(_WIN32)
    BOOL new_behavior = FALSE;
    DWORD bytes = 0;
    (void)WSAIoctl(fd, SIO_UDP_CONNRESET, &new_behavior, sizeof(new_behavior),
                   NULL, 0, &bytes, NULL, NULL);
#else
    (void)fd;
#endif
}

static int offer_video_send_enabled(const moonrtc_sdp_offer_t *offer)
{
    if (!offer || !offer->has_video ||
        offer->video_mline_idx < 0 ||
        (size_t)offer->video_mline_idx >= offer->msection_count) {
        return 0;
    }
    moonrtc_sdp_dir_t vdir = offer->msections[offer->video_mline_idx].direction;
    return (vdir == MOONRTC_DIR_RECVONLY || vdir == MOONRTC_DIR_SENDRECV) ? 1 : 0;
}

void moonrtc_free_resources(moonrtc_t *rtc)
{
    moonrtc_srtp_t *srtp = atomic_exchange_explicit(&rtc->srtp, NULL, memory_order_acq_rel);
    if (srtp) {
        moonrtc_srtp_destroy(srtp);
    }
    if (rtc->sctp) {
        moonrtc_sctp_destroy(rtc->sctp);
        rtc->sctp = NULL;
    }
    if (rtc->dtls) {
        moonrtc_dtls_destroy(rtc->dtls);
        rtc->dtls = NULL;
    }
    if (moonrtc_sock_is_valid(rtc->sock)) {
        moonrtc_sock_close(rtc->sock);
        rtc->sock = MOONRTC_INVALID_SOCK;
    }
#if defined(_WIN32)
    if (moonrtc_sock_is_valid(rtc->wake_sock)) {
        moonrtc_sock_close(rtc->wake_sock);
        rtc->wake_sock = MOONRTC_INVALID_SOCK;
    }
#else
    if (rtc->wake_pipe[0] >= 0) {
        close(rtc->wake_pipe[0]);
        rtc->wake_pipe[0] = -1;
    }
    if (rtc->wake_pipe[1] >= 0) {
        close(rtc->wake_pipe[1]);
        rtc->wake_pipe[1] = -1;
    }
#endif

    moonrtc_mutex_destroy(&rtc->send_lock);
    moonrtc_mutex_destroy(&rtc->audio_lock);
    moonrtc_mutex_destroy(&rtc->stats_lock);
    moonrtc_mutex_destroy(&rtc->cand_lock);
    free(rtc);
}

moonrtc_t *moonrtc_create(const moonrtc_config_t *config)
{
#if defined(_WIN32)
    if (ensure_wsa_init() != 0) {
        return NULL;
    }
#endif
    if (moonrtc_srtp_global_init() != 0) {
        return NULL;
    }

    moonrtc_t *rtc = (moonrtc_t *)calloc(1, sizeof(*rtc));
    if (!rtc) {
        return NULL;
    }
    rtc->sock = MOONRTC_INVALID_SOCK;
#if defined(_WIN32)
    rtc->wake_sock = MOONRTC_INVALID_SOCK;
#else
    rtc->wake_pipe[0] = -1;
    rtc->wake_pipe[1] = -1;
#endif
    rtc->rtx_seq = 1u;
    rtc->twcc_seq = 1u;

    if (config) {
        rtc->config = *config;
    }
    if (rtc->config.mtu == 0) {
        rtc->config.mtu = 1200u;
    }
    if (rtc->config.max_bitrate_bps == 0) {
        rtc->config.max_bitrate_bps = 25000000u;
    }
    if (rtc->config.min_bitrate_bps == 0) {
        rtc->config.min_bitrate_bps = 300000u;
    }

    moonrtc_mutex_init(&rtc->send_lock);
    moonrtc_mutex_init(&rtc->audio_lock);
    moonrtc_mutex_init(&rtc->stats_lock);
    moonrtc_mutex_init(&rtc->cand_lock);
    moonrtc_slab_init(&rtc->tx_slab);

    atomic_init(&rtc->tailscale_only, rtc->config.tailscale_only ? 1 : 0);
    atomic_init(&rtc->srtp, NULL);
    atomic_init(&rtc->peer_max_dc_msg_size, 65536u);
    atomic_init(&rtc->audio_head, 0);
    atomic_init(&rtc->audio_tail, 0);
    atomic_init(&rtc->video_enabled, 0);
    atomic_init(&rtc->audio_enabled, 0);
    atomic_init(&rtc->audio_pt, 0);
    atomic_init(&rtc->audio_stereo, 0);
    rtc->sdp_version = 2u;
    atomic_init(&rtc->stop_flag, 0);
    atomic_init(&rtc->destroy_deferred, 0);
    atomic_init(&rtc->connected, 0);
    atomic_init(&rtc->ice_connected, 0);
    atomic_init(&rtc->ice_failed, 0);
    atomic_init(&rtc->dtls_connected, 0);
    atomic_init(&rtc->dtls_failed, 0);
    atomic_init(&rtc->disconnected_notified, 0);
    atomic_init(&rtc->desired_min_bps, rtc->config.min_bitrate_bps);
    atomic_init(&rtc->desired_max_bps, rtc->config.max_bitrate_bps);
    atomic_init(&rtc->limits_dirty, 0);

    moonrtc_bwe_init(&rtc->bwe, rtc->config.min_bitrate_bps, rtc->config.max_bitrate_bps);

    rtc->dtls = moonrtc_dtls_create();
    if (!rtc->dtls) {
        moonrtc_destroy(rtc);
        return NULL;
    }

    int dual_stack = 0;
    rtc->sock = socket(AF_INET6, SOCK_DGRAM, 0);
    if (moonrtc_sock_is_valid(rtc->sock)) {
        int v6only = 0;
        if (moonrtc_setsockopt(rtc->sock, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only)) == 0) {
            struct sockaddr_in6 bind6;
            memset(&bind6, 0, sizeof(bind6));
            bind6.sin6_family = AF_INET6;
            bind6.sin6_addr = in6addr_any;
            bind6.sin6_port = 0;
            if (bind(rtc->sock, (struct sockaddr *)&bind6, sizeof(bind6)) == 0) {
                socklen_t alen6 = sizeof(bind6);
                if (getsockname(rtc->sock, (struct sockaddr *)&bind6, &alen6) == 0) {
                    rtc->local_port = ntohs(bind6.sin6_port);
                    dual_stack = 1;
                }
            }
        }
        if (!dual_stack) {
            moonrtc_sock_close(rtc->sock);
            rtc->sock = MOONRTC_INVALID_SOCK;
        }
    }
    if (!dual_stack) {
        rtc->sock = socket(AF_INET, SOCK_DGRAM, 0);
        if (!moonrtc_sock_is_valid(rtc->sock)) {
            moonrtc_destroy(rtc);
            return NULL;
        }
        struct sockaddr_in bind4;
        memset(&bind4, 0, sizeof(bind4));
        bind4.sin_family = AF_INET;
        bind4.sin_addr.s_addr = htonl(INADDR_ANY);
        bind4.sin_port = 0;
        if (bind(rtc->sock, (struct sockaddr *)&bind4, sizeof(bind4)) != 0) {
            moonrtc_destroy(rtc);
            return NULL;
        }
        socklen_t alen4 = sizeof(bind4);
        if (getsockname(rtc->sock, (struct sockaddr *)&bind4, &alen4) != 0) {
            moonrtc_destroy(rtc);
            return NULL;
        }
        rtc->local_port = ntohs(bind4.sin_port);
    }
    rtc->is_dual_stack = dual_stack;
    set_nonblocking(rtc->sock);
    disable_udp_connreset(rtc->sock);
    int buf_sz = 1024 * 1024;
    (void)moonrtc_setsockopt(rtc->sock, SOL_SOCKET, SO_SNDBUF, &buf_sz, sizeof(buf_sz));
    (void)moonrtc_setsockopt(rtc->sock, SOL_SOCKET, SO_RCVBUF, &buf_sz, sizeof(buf_sz));

#if defined(_WIN32)
    rtc->wake_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (!moonrtc_sock_is_valid(rtc->wake_sock)) {
        moonrtc_destroy(rtc);
        return NULL;
    }
    struct sockaddr_in wake_addr;
    memset(&wake_addr, 0, sizeof(wake_addr));
    wake_addr.sin_family = AF_INET;
    wake_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    wake_addr.sin_port = 0;
    socklen_t wake_len = sizeof(wake_addr);
    if (bind(rtc->wake_sock, (struct sockaddr *)&wake_addr, sizeof(wake_addr)) != 0 ||
        getsockname(rtc->wake_sock, (struct sockaddr *)&wake_addr, &wake_len) != 0 ||
        connect(rtc->wake_sock, (struct sockaddr *)&wake_addr, wake_len) != 0) {
        moonrtc_destroy(rtc);
        return NULL;
    }
    set_nonblocking(rtc->wake_sock);
    disable_udp_connreset(rtc->wake_sock);
#else
    if (pipe(rtc->wake_pipe) != 0) {
        moonrtc_destroy(rtc);
        return NULL;
    }
    set_nonblocking(rtc->wake_pipe[0]);
    set_nonblocking(rtc->wake_pipe[1]);
#endif

    if (random_alnum(rtc->local_ufrag, 8) != 0 ||
        random_alnum(rtc->local_pwd, 24) != 0 ||
        moonrtc_random_bytes((uint8_t *)&rtc->ice_tie_breaker, sizeof(rtc->ice_tie_breaker)) != 0 ||
        moonrtc_random_bytes((uint8_t *)&rtc->video_ssrc, sizeof(rtc->video_ssrc)) != 0 ||
        moonrtc_random_bytes((uint8_t *)&rtc->rtx_ssrc, sizeof(rtc->rtx_ssrc)) != 0 ||
        moonrtc_random_bytes((uint8_t *)&rtc->audio_ssrc, sizeof(rtc->audio_ssrc)) != 0) {
        moonrtc_destroy(rtc);
        return NULL;
    }
    if (rtc->video_ssrc == 0) {
        rtc->video_ssrc = 0x5441494Cu;
    }
    if (rtc->rtx_ssrc == 0 || rtc->rtx_ssrc == rtc->video_ssrc) {
        rtc->rtx_ssrc = rtc->video_ssrc ^ 0xA5A55A5Au;
        if (rtc->rtx_ssrc == 0) {
            rtc->rtx_ssrc = 0x52545801u;
        }
    }
    if (rtc->audio_ssrc == 0 || rtc->audio_ssrc == rtc->video_ssrc || rtc->audio_ssrc == rtc->rtx_ssrc) {
        rtc->audio_ssrc = rtc->video_ssrc ^ 0x41554449u;
        if (rtc->audio_ssrc == 0 || rtc->audio_ssrc == rtc->video_ssrc || rtc->audio_ssrc == rtc->rtx_ssrc) {
            rtc->audio_ssrc = 0x41554401u;
        }
    }

    return rtc;
}

void moonrtc_destroy(moonrtc_t *rtc)
{
    if (!rtc) {
        return;
    }

    atomic_store_explicit(&rtc->stop_flag, 1, memory_order_release);
    moonrtc_wake_io_thread(rtc);

    if (rtc->io_thread_started) {
#if defined(_WIN32)
        if (GetCurrentThreadId() == rtc->io_thread_id) {
            atomic_store_explicit(&rtc->destroy_deferred, 1, memory_order_release);
            rtc->io_thread_started = 0;
            CloseHandle(rtc->io_thread);
            rtc->io_thread = NULL;
            return;
        }
        WaitForSingleObject(rtc->io_thread, INFINITE);
        CloseHandle(rtc->io_thread);
        rtc->io_thread = NULL;
        rtc->io_thread_started = 0;
#else
        if (pthread_equal(pthread_self(), rtc->io_thread)) {
            atomic_store_explicit(&rtc->destroy_deferred, 1, memory_order_release);
            rtc->io_thread_started = 0;
            (void)pthread_detach(rtc->io_thread);
            return;
        }
        pthread_join(rtc->io_thread, NULL);
        rtc->io_thread_started = 0;
#endif
    }

    moonrtc_free_resources(rtc);
}

void moonrtc_set_preferred_codec(moonrtc_t *rtc, const char *codec)
{
    if (!rtc) {
        return;
    }
    if (!codec || codec[0] == '\0') {
        rtc->preferred_codec[0] = '\0';
        return;
    }
    size_t n = strlen(codec);
    if (n >= sizeof(rtc->preferred_codec)) {
        n = sizeof(rtc->preferred_codec) - 1u;
    }
    memcpy(rtc->preferred_codec, codec, n);
    rtc->preferred_codec[n] = '\0';
}

void moonrtc_set_tailscale_only(moonrtc_t *rtc, int enabled)
{
    if (!rtc) {
        return;
    }
    int v = enabled ? 1 : 0;
    rtc->config.tailscale_only = v;
    atomic_store_explicit(&rtc->tailscale_only, v, memory_order_release);
}

void moonrtc_set_bitrate_limits(moonrtc_t *rtc, uint32_t min_bps, uint32_t max_bps)
{
    if (!rtc) {
        return;
    }
    if (min_bps > 0) {
        atomic_store_explicit(&rtc->desired_min_bps, min_bps, memory_order_release);
    }
    if (max_bps > 0) {
        atomic_store_explicit(&rtc->desired_max_bps, max_bps, memory_order_release);
    }
    atomic_store_explicit(&rtc->limits_dirty, 1, memory_order_release);
    moonrtc_wake_io_thread(rtc);
}

int moonrtc_handle_offer(moonrtc_t *rtc,
                         const char *offer_sdp,
                         const char *const *host_ips,
                         size_t host_ip_count,
                         char *answer_buf,
                         size_t answer_cap)
{
    if (!rtc || !offer_sdp || !host_ips || host_ip_count == 0 || !answer_buf || answer_cap < 256) {
        return -1;
    }
    if (rtc->has_offer) {
        return -2;
    }

    const char *pref = rtc->preferred_codec[0] ? rtc->preferred_codec : NULL;
    if (moonrtc_sdp_parse_offer_ex(offer_sdp, pref, &rtc->offer) != 0) {
        return -3;
    }

#if defined(MOONRTC_DTLS_SERVER_ONLY)
    if (rtc->offer.remote_setup == MOONRTC_SETUP_PASSIVE) {
        return -3;
    }
    rtc->local_is_dtls_server = 1;
#else
    rtc->local_is_dtls_server = (rtc->offer.remote_setup == MOONRTC_SETUP_PASSIVE) ? 0 : 1;
#endif

    int tailscale_only = atomic_load_explicit(&rtc->tailscale_only, memory_order_acquire);
    rtc->remote_candidate_count = 0;
    for (size_t i = 0; i < rtc->offer.candidate_count && rtc->remote_candidate_count < MOONRTC_MAX_CANDIDATES; i++) {
        struct sockaddr_storage raw;
        memset(&raw, 0, sizeof(raw));
        struct in_addr a4;
        struct in6_addr a6;
        if (inet_pton(AF_INET, rtc->offer.candidates[i].ip, &a4) == 1) {
            struct sockaddr_in *sa4 = (struct sockaddr_in *)&raw;
            sa4->sin_family = AF_INET;
            sa4->sin_port = htons(rtc->offer.candidates[i].port);
            sa4->sin_addr = a4;
        } else if (inet_pton(AF_INET6, rtc->offer.candidates[i].ip, &a6) == 1) {
            struct sockaddr_in6 *sa6 = (struct sockaddr_in6 *)&raw;
            sa6->sin6_family = AF_INET6;
            sa6->sin6_port = htons(rtc->offer.candidates[i].port);
            sa6->sin6_addr = a6;
        } else {
            continue;
        }
        if (tailscale_only && !moonrtc_is_tailscale_sockaddr(&raw)) {
            continue;
        }
        struct sockaddr_storage norm;
        socklen_t norm_len = 0;
        if (moonrtc_normalize_peer_addr(rtc, &raw, &norm, &norm_len) == 0) {
            rtc->remote_candidates[rtc->remote_candidate_count] = norm;
            rtc->remote_candidate_lens[rtc->remote_candidate_count] = norm_len;
            rtc->remote_candidate_count++;
        }
    }

    uint16_t max_payload = rtc->config.mtu > 40 ? (uint16_t)(rtc->config.mtu - 20u) : 1180u;
    if (max_payload > 1180u) {
        max_payload = 1180u;
    }
    moonrtc_rtp_sender_init(&rtc->rtp_sender, rtc->video_ssrc, rtc->offer.video_pt, max_payload);
    moonrtc_rtp_sender_set_playout_delay(&rtc->rtp_sender, rtc->offer.playout_delay_ext_id);
    moonrtc_rtp_sender_set_twcc(&rtc->rtp_sender, rtc->offer.twcc_ext_id);
    moonrtc_rtp_sender_init(&rtc->audio_rtp_sender, rtc->audio_ssrc, rtc->offer.audio_pt, 1200u);

    atomic_store_explicit(&rtc->video_enabled, offer_video_send_enabled(&rtc->offer), memory_order_release);

    if (rtc->offer.has_audio && rtc->offer.audio_pt > 0) {
        atomic_store_explicit(&rtc->audio_pt, rtc->offer.audio_pt, memory_order_release);
        atomic_store_explicit(&rtc->audio_stereo, rtc->offer.audio_stereo, memory_order_release);
        atomic_store_explicit(&rtc->audio_enabled, 1, memory_order_release);
    }

    if (rtc->offer.has_application) {
        uint32_t max_dc = rtc->offer.max_message_size ? rtc->offer.max_message_size : 65536u;
        if (max_dc > MOONRTC_SCTP_MAX_MSG_SIZE) {
            max_dc = MOONRTC_SCTP_MAX_MSG_SIZE;
        }
        atomic_store_explicit(&rtc->peer_max_dc_msg_size, max_dc, memory_order_release);

        moonrtc_sctp_config_t scfg;
        memset(&scfg, 0, sizeof(scfg));
        scfg.local_port = rtc->offer.sctp_port ? rtc->offer.sctp_port : 5000u;
        scfg.remote_port = rtc->offer.sctp_port ? rtc->offer.sctp_port : 5000u;
        scfg.is_client = rtc->local_is_dtls_server ? 0 : 1;
        scfg.cb_ctx = rtc;
        scfg.send_cb = moonrtc_sctp_dtls_send_cb;
        scfg.on_dc_open = moonrtc_sctp_dc_open_cb;
        scfg.on_dc_message = moonrtc_sctp_dc_msg_cb;
        rtc->sctp = moonrtc_sctp_create(&scfg);
        if (!rtc->sctp) {
            return -4;
        }
    }

    /* Apply any pre-negotiation bitrate limits before I/O thread starts */
    uint32_t init_min = atomic_load_explicit(&rtc->desired_min_bps, memory_order_acquire);
    uint32_t init_max = atomic_load_explicit(&rtc->desired_max_bps, memory_order_acquire);
    moonrtc_bwe_init(&rtc->bwe, init_min, init_max);
    atomic_store_explicit(&rtc->limits_dirty, 0, memory_order_release);

    if (moonrtc_dtls_start(rtc->dtls,
                           rtc->local_is_dtls_server,
                           rtc->offer.remote_fingerprint,
                           moonrtc_dtls_udp_send_cb,
                           rtc) != 0) {
        return -4;
    }

    moonrtc_sdp_answer_params_t ap;
    memset(&ap, 0, sizeof(ap));
    ap.offer = &rtc->offer;
    ap.local_ufrag = rtc->local_ufrag;
    ap.local_pwd = rtc->local_pwd;
    ap.local_fingerprint = moonrtc_dtls_fingerprint(rtc->dtls);
    ap.local_is_dtls_server = rtc->local_is_dtls_server;
    ap.video_ssrc = rtc->video_ssrc;
    ap.rtx_ssrc = rtc->rtx_ssrc;
    ap.audio_ssrc = rtc->audio_ssrc;
    ap.accept_audio = rtc->offer.has_audio ? 1 : 0;
    ap.accept_application = rtc->offer.has_application ? 1 : 0;
    ap.sdp_version = rtc->sdp_version;
    ap.local_port = rtc->local_port;
    ap.host_ips = host_ips;
    ap.host_ip_count = host_ip_count;
    if (rtc->has_srflx) {
        ap.srflx_ip = rtc->srflx_ip;
        ap.srflx_port = rtc->srflx_port;
    }

    if (moonrtc_sdp_generate_answer(&ap, answer_buf, answer_cap) != 0) {
        return -5;
    }

    moonrtc_mutex_lock(&rtc->stats_lock);
    rtc->negotiated_codec = rtc->offer.video_codec;
    rtc->negotiated_video_pt = rtc->offer.video_pt;
    rtc->negotiated_h264_pt = rtc->offer.h264_pt;
    rtc->negotiated_rtx_pt = rtc->offer.rtx_pt;
    rtc->negotiated_twcc_ext_id = rtc->offer.twcc_ext_id;
    rtc->available_outgoing_bitrate_bps = rtc->bwe.target_bps;
    rtc->target_bitrate_bps = rtc->bwe.target_bps;
    memcpy(rtc->negotiated_profile_level_id,
           rtc->offer.h264_profile_level_id,
           sizeof(rtc->negotiated_profile_level_id));
    memcpy(rtc->negotiated_fmtp,
           rtc->offer.video_fmtp,
           sizeof(rtc->negotiated_fmtp));
    moonrtc_mutex_unlock(&rtc->stats_lock);

    rtc->has_offer = 1;

    return moonrtc_transport_start_io(rtc);
}

int moonrtc_renegotiate_offer(moonrtc_t *rtc,
                              const char *offer_sdp,
                              const char *const *host_ips,
                              size_t host_ip_count,
                              char *answer_buf,
                              size_t answer_cap)
{
    if (!rtc || !offer_sdp || !host_ips || host_ip_count == 0 || !answer_buf || answer_cap < 256) {
        return -1;
    }
    if (!rtc->has_offer || atomic_load_explicit(&rtc->stop_flag, memory_order_acquire)) {
        return -2;
    }

    const char *pref = rtc->offer.has_video
        ? (rtc->offer.video_codec == MOONRTC_CODEC_H265 ? "H265" : "H264")
        : (rtc->preferred_codec[0] ? rtc->preferred_codec : NULL);
    moonrtc_sdp_offer_t new_offer;
    if (moonrtc_sdp_parse_offer_ex(offer_sdp, pref, &new_offer) != 0) {
        return -3;
    }

    if (new_offer.has_video && rtc->offer.has_video) {
        if (strcmp(new_offer.video_mid, rtc->offer.video_mid) != 0 ||
            new_offer.video_codec != rtc->offer.video_codec ||
            new_offer.video_pt != rtc->offer.video_pt ||
            (rtc->offer.rtx_pt != 0 && new_offer.rtx_pt != rtc->offer.rtx_pt)) {
            return -4;
        }
    }

    /* Keep existing video RTP header extensions/feedback consistent with the live sender */
    new_offer.h264_pt = rtc->offer.h264_pt;
    memcpy(new_offer.h264_profile_level_id, rtc->offer.h264_profile_level_id,
           sizeof(new_offer.h264_profile_level_id));
    memcpy(new_offer.video_fmtp, rtc->offer.video_fmtp, sizeof(new_offer.video_fmtp));
    new_offer.playout_delay_ext_id = rtc->offer.playout_delay_ext_id;
    new_offer.twcc_ext_id = rtc->offer.twcc_ext_id;
    new_offer.fb_nack = rtc->offer.fb_nack;
    new_offer.fb_nack_pli = rtc->offer.fb_nack_pli;
    new_offer.fb_ccm_fir = rtc->offer.fb_ccm_fir;
    new_offer.fb_transport_cc = rtc->offer.fb_transport_cc;

    rtc->sdp_version++;

    moonrtc_sdp_answer_params_t ap;
    memset(&ap, 0, sizeof(ap));
    ap.offer = &new_offer;
    ap.local_ufrag = rtc->local_ufrag;
    ap.local_pwd = rtc->local_pwd;
    ap.local_fingerprint = moonrtc_dtls_fingerprint(rtc->dtls);
    ap.local_is_dtls_server = rtc->local_is_dtls_server;
    ap.video_ssrc = rtc->video_ssrc;
    ap.rtx_ssrc = rtc->rtx_ssrc;
    ap.audio_ssrc = rtc->audio_ssrc;
    ap.accept_audio = new_offer.has_audio ? 1 : 0;
    ap.accept_application = (new_offer.has_application && rtc->sctp != NULL) ? 1 : 0;
    ap.sdp_version = rtc->sdp_version;
    ap.local_port = rtc->local_port;
    ap.host_ips = host_ips;
    ap.host_ip_count = host_ip_count;
    if (rtc->has_srflx) {
        ap.srflx_ip = rtc->srflx_ip;
        ap.srflx_port = rtc->srflx_port;
    }

    if (moonrtc_sdp_generate_answer(&ap, answer_buf, answer_cap) != 0) {
        return -5;
    }

    if (new_offer.has_application) {
        uint32_t max_dc = new_offer.max_message_size ? new_offer.max_message_size : 65536u;
        if (max_dc > MOONRTC_SCTP_MAX_MSG_SIZE) {
            max_dc = MOONRTC_SCTP_MAX_MSG_SIZE;
        }
        atomic_store_explicit(&rtc->peer_max_dc_msg_size, max_dc, memory_order_release);
    }

    atomic_store_explicit(&rtc->video_enabled, offer_video_send_enabled(&new_offer), memory_order_release);

    if (new_offer.has_audio && new_offer.audio_pt > 0) {
        atomic_store_explicit(&rtc->audio_pt, new_offer.audio_pt, memory_order_release);
        atomic_store_explicit(&rtc->audio_stereo, new_offer.audio_stereo, memory_order_release);
        atomic_store_explicit(&rtc->audio_enabled, 1, memory_order_release);
    } else {
        atomic_store_explicit(&rtc->audio_enabled, 0, memory_order_release);
        atomic_store_explicit(&rtc->audio_pt, 0u, memory_order_release);
        atomic_store_explicit(&rtc->audio_stereo, 0, memory_order_release);
    }

    return 0;
}

void moonrtc_get_stats(moonrtc_t *rtc, moonrtc_stats_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (!rtc) {
        return;
    }

    out->connected = atomic_load_explicit(&rtc->connected, memory_order_acquire);
    out->ice_connected = atomic_load_explicit(&rtc->ice_connected, memory_order_acquire);
    out->ice_failed = atomic_load_explicit(&rtc->ice_failed, memory_order_acquire);
    out->dtls_connected = atomic_load_explicit(&rtc->dtls_connected, memory_order_acquire);
    out->slab_drops = atomic_load_explicit(&rtc->tx_slab.drops, memory_order_relaxed);
    out->negotiated_audio_pt = atomic_load_explicit(&rtc->audio_pt, memory_order_acquire);
    out->audio_enabled = atomic_load_explicit(&rtc->audio_enabled, memory_order_acquire);
    out->audio_stereo = atomic_load_explicit(&rtc->audio_stereo, memory_order_acquire);
    out->sctp_connected = rtc->sctp ? moonrtc_sctp_is_established(rtc->sctp) : 0;
    out->datachannel_open = rtc->sctp ? moonrtc_sctp_is_dc_open(rtc->sctp) : 0;

    moonrtc_mutex_lock(&rtc->stats_lock);
    out->packets_sent = rtc->packets_sent;
    out->bytes_sent = rtc->bytes_sent;
    out->frames_sent = rtc->frames_sent;
    out->keyframes_sent = rtc->keyframes_sent;
    out->pli_count = rtc->pli_count;
    out->fir_count = rtc->fir_count;
    out->nack_count = rtc->nack_count;
    out->retransmitted_packets_sent = rtc->retransmitted_packets_sent;
    out->retransmitted_bytes_sent = rtc->retransmitted_bytes_sent;
    out->rtcp_sr_sent = rtc->rtcp_sr_sent;
    out->rtcp_rr_received = rtc->rtcp_rr_received;
    out->audio_packets_sent = rtc->audio_packets_sent;
    out->audio_bytes_sent = rtc->audio_bytes_sent;
    out->rtt_ms = rtc->rtt_ms;
    out->available_outgoing_bitrate_bps = rtc->available_outgoing_bitrate_bps;
    out->target_bitrate_bps = rtc->target_bitrate_bps;
    out->negotiated_codec = rtc->negotiated_codec;
    out->negotiated_h264_pt = rtc->negotiated_h264_pt;
    out->negotiated_video_pt = rtc->negotiated_video_pt;
    out->negotiated_rtx_pt = rtc->negotiated_rtx_pt;
    out->negotiated_twcc_ext_id = rtc->negotiated_twcc_ext_id;
    memcpy(out->negotiated_profile_level_id, rtc->negotiated_profile_level_id,
           sizeof(out->negotiated_profile_level_id));
    memcpy(out->negotiated_fmtp, rtc->negotiated_fmtp,
           sizeof(out->negotiated_fmtp));
    memcpy(out->srflx_ip, rtc->srflx_ip, sizeof(out->srflx_ip));
    out->srflx_port = rtc->srflx_port;
    memcpy(out->remote_ip, rtc->remote_ip, sizeof(out->remote_ip));
    out->remote_port = rtc->remote_port;
    moonrtc_mutex_unlock(&rtc->stats_lock);
}

uint16_t moonrtc_local_port(const moonrtc_t *rtc)
{
    return rtc ? rtc->local_port : 0;
}

int moonrtc_gather_srflx(moonrtc_t *rtc,
                         const char *stun_host,
                         uint16_t stun_port,
                         uint32_t timeout_ms,
                         char *out_ip,
                         size_t out_ip_cap,
                         uint16_t *out_port)
{
    if (!rtc || !stun_host || stun_host[0] == '\0' || stun_port == 0 ||
        !moonrtc_sock_is_valid(rtc->sock) || rtc->io_thread_started) {
        return -1;
    }

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)stun_port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_family = rtc->is_dual_stack ? AF_UNSPEC : AF_INET;

    struct addrinfo *res = NULL;
    if (getaddrinfo(stun_host, port_str, &hints, &res) != 0 || !res) {
        return -2;
    }

    struct sockaddr_storage stun_dest;
    socklen_t stun_dest_len = 0;
    int resolved = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        if (ai->ai_family == AF_INET || (rtc->is_dual_stack && ai->ai_family == AF_INET6)) {
            struct sockaddr_storage raw;
            memset(&raw, 0, sizeof(raw));
            memcpy(&raw, ai->ai_addr, (size_t)ai->ai_addrlen);
            if (moonrtc_normalize_peer_addr(rtc, &raw, &stun_dest, &stun_dest_len) == 0) {
                resolved = 1;
                if (ai->ai_family == AF_INET) break;
            }
        }
    }
    freeaddrinfo(res);
    if (!resolved) {
        return -2;
    }

    uint8_t tx_id[12];
    if (moonrtc_random_bytes(tx_id, sizeof(tx_id)) != 0) {
        return -3;
    }
    uint8_t req[20];
    int req_len = moonrtc_stun_build_simple_binding_request(tx_id, req, sizeof(req));
    if (req_len <= 0) {
        return -3;
    }

    uint64_t deadline = moonrtc_now_ms() + (timeout_ms ? (uint64_t)timeout_ms : 2000ULL);
    uint64_t last_send = 0;
    uint8_t rx[512];

    while (moonrtc_now_ms() < deadline) {
        uint64_t now = moonrtc_now_ms();
        if (last_send == 0 || (now - last_send) >= 350ULL) {
            (void)moonrtc_sendto(rtc->sock, req, (size_t)req_len, 0,
                                 (const struct sockaddr *)&stun_dest, stun_dest_len);
            last_send = now;
        }
        uint64_t rem = (deadline > now) ? (deadline - now) : 1ULL;
        int wait_ms = (rem > 100ULL) ? 100 : (int)rem;
#if defined(_WIN32)
        WSAPOLLFD pfd;
        pfd.fd = rtc->sock;
        pfd.events = POLLRDNORM;
        pfd.revents = 0;
        if (WSAPoll(&pfd, 1, wait_ms) <= 0 || !(pfd.revents & POLLRDNORM)) {
            continue;
        }
#else
        struct pollfd pfd;
        pfd.fd = rtc->sock;
        pfd.events = POLLIN;
        pfd.revents = 0;
        if (poll(&pfd, 1, wait_ms) <= 0 || !(pfd.revents & POLLIN)) {
            continue;
        }
#endif
        struct sockaddr_storage from;
        socklen_t from_len = sizeof(from);
        ssize_t n = moonrtc_recvfrom(rtc->sock, rx, sizeof(rx), 0,
                                     (struct sockaddr *)&from, &from_len);
        if (n < 20) {
            continue;
        }
        char mapped_ip[64];
        uint16_t mapped_port = 0;
        if (moonrtc_stun_parse_xor_mapped_address(rx, (size_t)n, tx_id,
                                                  mapped_ip, sizeof(mapped_ip),
                                                  &mapped_port) == 0) {
            moonrtc_mutex_lock(&rtc->stats_lock);
            snprintf(rtc->srflx_ip, sizeof(rtc->srflx_ip), "%s", mapped_ip);
            rtc->srflx_port = mapped_port;
            rtc->has_srflx = 1;
            moonrtc_mutex_unlock(&rtc->stats_lock);
            if (out_ip && out_ip_cap > 0) {
                snprintf(out_ip, out_ip_cap, "%s", mapped_ip);
            }
            if (out_port) {
                *out_port = mapped_port;
            }
            return 0;
        }
    }
    return -4;
}

int moonrtc_add_remote_candidate(moonrtc_t *rtc, const char *ip, uint16_t port)
{
    if (!rtc || !ip || ip[0] == '\0' || port == 0) {
        return -1;
    }
    struct sockaddr_storage raw;
    memset(&raw, 0, sizeof(raw));
    struct in_addr a4;
    struct in6_addr a6;
    if (inet_pton(AF_INET, ip, &a4) == 1) {
        struct sockaddr_in *sa4 = (struct sockaddr_in *)&raw;
        sa4->sin_family = AF_INET;
        sa4->sin_port = htons(port);
        sa4->sin_addr = a4;
    } else if (inet_pton(AF_INET6, ip, &a6) == 1) {
        struct sockaddr_in6 *sa6 = (struct sockaddr_in6 *)&raw;
        sa6->sin6_family = AF_INET6;
        sa6->sin6_port = htons(port);
        sa6->sin6_addr = a6;
    } else {
        return -1;
    }

    if (atomic_load_explicit(&rtc->tailscale_only, memory_order_acquire) &&
        !moonrtc_is_tailscale_sockaddr(&raw)) {
        return -2;
    }

    struct sockaddr_storage norm;
    socklen_t norm_len = 0;
    if (moonrtc_normalize_peer_addr(rtc, &raw, &norm, &norm_len) != 0) {
        return -1;
    }

    moonrtc_mutex_lock(&rtc->cand_lock);
    for (size_t i = 0; i < rtc->remote_candidate_count; i++) {
        if (moonrtc_sockaddr_eq((const struct sockaddr *)&rtc->remote_candidates[i],
                                (const struct sockaddr *)&norm)) {
            moonrtc_mutex_unlock(&rtc->cand_lock);
            return 0;
        }
    }
    if (rtc->remote_candidate_count >= MOONRTC_MAX_CANDIDATES) {
        moonrtc_mutex_unlock(&rtc->cand_lock);
        return -3;
    }
    rtc->remote_candidates[rtc->remote_candidate_count] = norm;
    rtc->remote_candidate_lens[rtc->remote_candidate_count] = norm_len;
    rtc->remote_candidate_count++;
    moonrtc_mutex_unlock(&rtc->cand_lock);

    moonrtc_wake_io_thread(rtc);
    return 0;
}

int moonrtc_add_remote_candidate_sdp(moonrtc_t *rtc, const char *candidate_line)
{
    if (!rtc || !candidate_line || candidate_line[0] == '\0') {
        return -1;
    }
    const char *p = candidate_line;
    if (strncmp(p, "a=", 2) == 0) p += 2;
    if (strncmp(p, "candidate:", 10) == 0) p += 10;

    char foundation[64], proto[16], ip[64], typ_kw[16], typ_val[16];
    unsigned comp = 0, prio = 0, port = 0;
    int n = sscanf(p, "%63s %u %15s %u %63s %u %15s %15s",
                   foundation, &comp, proto, &prio, ip, &port, typ_kw, typ_val);
    if (n < 6 || comp != 1u || port == 0u || port > 65535u) {
        return -1;
    }
    if (strncasecmp(proto, "udp", 3) != 0) {
        return -2;
    }
    if (n >= 8 && strncasecmp(typ_kw, "typ", 3) == 0 && strncasecmp(typ_val, "relay", 5) == 0) {
        return -2; /* Strictly reject TURN relay candidates */
    }
    return moonrtc_add_remote_candidate(rtc, ip, (uint16_t)port);
}
