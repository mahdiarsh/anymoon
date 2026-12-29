#include "tr_wan_client.h"
#include "tr_host_internal.h"
#include "tr_settings.h"
#include "AnyDefaultServer.h"
#include "AnyRendezvous.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define WAN_MAX_PENDING 8

typedef struct {
    bool active;
    char session_id[TAIL_RV_MAX_SESSION_ID];
    char challenge[65];
    bool authenticated;
    tr_session_t *session;
} wan_session_slot_t;

struct tr_wan_client {
    tr_host_t *host;
    tr_wan_settings_t cfg;
    tail_rv_client_t rv;

    pthread_mutex_t mu;
    pthread_mutex_t send_mu;
    pthread_t worker;
    bool worker_started;
    atomic_bool stop_req;
    atomic_bool reconnect_req;
    atomic_bool regen_req;

    int sock_fd;
    SSL_CTX *ssl_ctx;
    SSL *ssl;
    bool use_tls;

    char state[24];
    char srflx[64];
    char error[160];
    uint64_t last_rx_ms;

    wan_session_slot_t slots[WAN_MAX_PENDING];
};

static void compute_sha256_hex(const char *input, char out_hex[65]) {
    unsigned char digest[SHA256_DIGEST_LENGTH];
    SHA256((const unsigned char *)input, strlen(input), digest);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < SHA256_DIGEST_LENGTH; ++i) {
        out_hex[i * 2] = hex[digest[i] >> 4];
        out_hex[i * 2 + 1] = hex[digest[i] & 0x0F];
    }
    out_hex[64] = '\0';
}

static int wan_hmac_sha256_hex(const char *key, const char *msg, char out_hex[65]) {
    unsigned char mac[EVP_MAX_MD_SIZE];
    unsigned int mac_len = 0;
    if (!HMAC(EVP_sha256(), key, (int)strlen(key),
              (const unsigned char *)msg, strlen(msg), mac, &mac_len) ||
        mac_len != 32) {
        out_hex[0] = '\0';
        return -1;
    }
    static const char hex[] = "0123456789abcdef";
    for (unsigned int i = 0; i < 32; ++i) {
        out_hex[i * 2] = hex[mac[i] >> 4];
        out_hex[i * 2 + 1] = hex[mac[i] & 0x0F];
    }
    out_hex[64] = '\0';
    return 0;
}

static void derive_portal_url(const char *ws_url, char *out, size_t cap) {
    if (!ws_url || !ws_url[0]) {
        anymoon_default_portal_url(out, cap);
        return;
    }
    char def_ws[256];
    anymoon_default_rendezvous_url(def_ws, sizeof(def_ws));
    if (strcmp(ws_url, def_ws) == 0) {
        anymoon_default_portal_url(out, cap);
        return;
    }
    const char *rest = ws_url;
    const char *scheme = "https://";
    if (strncmp(ws_url, "wss://", 6) == 0) {
        scheme = "https://";
        rest = ws_url + 6;
    } else if (strncmp(ws_url, "ws://", 5) == 0) {
        scheme = "http://";
        rest = ws_url + 5;
    }
    const char *slash = strchr(rest, '/');
    size_t auth_len = slash ? (size_t)(slash - rest) : strlen(rest);
    if (auth_len > 200) auth_len = 200;
    snprintf(out, cap, "%s%.*s", scheme, (int)auth_len, rest);
}

static bool parse_ws_url(const char *url, bool *tls_out, char *host_out, size_t host_cap,
                         uint16_t *port_out, char *path_out, size_t path_cap) {
    if (!url || !url[0]) return false;
    const char *p = url;
    if (strncmp(p, "wss://", 6) == 0) {
        *tls_out = true;
        *port_out = 443;
        p += 6;
    } else if (strncmp(p, "ws://", 5) == 0) {
        *tls_out = false;
        *port_out = 80;
        p += 5;
    } else {
        return false;
    }
    const char *slash = strchr(p, '/');
    const char *auth_end = slash ? slash : (p + strlen(p));
    const char *colon = NULL;
    for (const char *q = p; q < auth_end; ++q) {
        if (*q == ':') colon = q;
    }
    size_t hlen = colon ? (size_t)(colon - p) : (size_t)(auth_end - p);
    if (hlen == 0 || hlen >= host_cap) return false;
    memcpy(host_out, p, hlen);
    host_out[hlen] = '\0';
    if (colon && colon + 1 < auth_end) {
        unsigned long pv = strtoul(colon + 1, NULL, 10);
        if (pv > 0 && pv <= 65535) *port_out = (uint16_t)pv;
    }
    if (slash) {
        snprintf(path_out, path_cap, "%s", slash);
    } else {
        snprintf(path_out, path_cap, "/ws");
    }
    return true;
}

static int transport_write_all(tr_wan_client_t *w, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        int n = 0;
        if (w->use_tls) {
            if (!w->ssl) return -1;
            n = SSL_write(w->ssl, buf + off, (int)(len - off));
        } else {
            if (w->sock_fd < 0) return -1;
            n = (int)send(w->sock_fd, buf + off, len - off, MSG_NOSIGNAL);
        }
        if (n <= 0) {
            if (!w->use_tls && errno == EINTR) continue;
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int transport_read_exact(tr_wan_client_t *w, uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        if (atomic_load(&w->stop_req) || atomic_load(&w->reconnect_req)) return -1;
        int n = 0;
        if (w->use_tls) {
            if (!w->ssl) return -1;
            n = SSL_read(w->ssl, buf + off, (int)(len - off));
        } else {
            if (w->sock_fd < 0) return -1;
            n = (int)recv(w->sock_fd, buf + off, len - off, 0);
        }
        if (n <= 0) {
            if (!w->use_tls && errno == EINTR) continue;
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

static int ws_send_frame(tr_wan_client_t *w, uint8_t opcode, const uint8_t *payload, size_t len) {
    uint8_t hdr[14];
    size_t hlen = 0;
    hdr[hlen++] = (uint8_t)(0x80u | (opcode & 0x0Fu));
    if (len < 126) {
        hdr[hlen++] = (uint8_t)(0x80u | len);
    } else if (len <= 65535) {
        hdr[hlen++] = 0x80u | 126u;
        hdr[hlen++] = (uint8_t)((len >> 8) & 0xFFu);
        hdr[hlen++] = (uint8_t)(len & 0xFFu);
    } else {
        hdr[hlen++] = 0x80u | 127u;
        for (int i = 7; i >= 0; --i) {
            hdr[hlen++] = (uint8_t)((((uint64_t)len) >> (i * 8)) & 0xFFu);
        }
    }
    uint8_t mask[4];
    if (RAND_bytes(mask, 4) != 1) {
        mask[0] = 0x37; mask[1] = 0x91; mask[2] = 0xA4; mask[3] = 0x5C;
    }
    memcpy(hdr + hlen, mask, 4);
    hlen += 4;

    uint8_t *masked = NULL;
    if (len > 0) {
        masked = (uint8_t *)malloc(len);
        if (!masked) return -1;
        for (size_t i = 0; i < len; ++i) {
            masked[i] = payload[i] ^ mask[i & 3u];
        }
    }

    pthread_mutex_lock(&w->send_mu);
    int rc = transport_write_all(w, hdr, hlen);
    if (rc == 0 && len > 0) {
        rc = transport_write_all(w, masked, len);
    }
    pthread_mutex_unlock(&w->send_mu);

    free(masked);
    return rc;
}

static int wan_ws_send_text(void *userdata, const char *json, size_t len) {
    tr_wan_client_t *w = (tr_wan_client_t *)userdata;
    if (!w || !json) return -1;
    return ws_send_frame(w, 0x01u, (const uint8_t *)json, len);
}

static wan_session_slot_t *find_slot_locked(tr_wan_client_t *w, const char *sid, bool create) {
    wan_session_slot_t *empty = NULL;
    for (int i = 0; i < WAN_MAX_PENDING; ++i) {
        if (w->slots[i].active && strcmp(w->slots[i].session_id, sid) == 0) {
            return &w->slots[i];
        }
        if (!w->slots[i].active && !empty) empty = &w->slots[i];
    }
    if (create && empty) {
        memset(empty, 0, sizeof(*empty));
        empty->active = true;
        snprintf(empty->session_id, sizeof(empty->session_id), "%s", sid);
        return empty;
    }
    return NULL;
}

static void rv_on_state_changed(void *userdata, tail_rv_state_t state, const char *err) {
    tr_wan_client_t *w = (tr_wan_client_t *)userdata;
    pthread_mutex_lock(&w->mu);
    switch (state) {
    case TAIL_RV_STATE_CONNECTED:    snprintf(w->state, sizeof(w->state), "connected"); break;
    case TAIL_RV_STATE_CONNECTING:   snprintf(w->state, sizeof(w->state), "connecting"); break;
    case TAIL_RV_STATE_ERROR:        snprintf(w->state, sizeof(w->state), "error"); break;
    default:                         snprintf(w->state, sizeof(w->state), "disconnected"); break;
    }
    if (err && err[0]) snprintf(w->error, sizeof(w->error), "%s", err);
    else if (state == TAIL_RV_STATE_CONNECTED) w->error[0] = '\0';
    pthread_mutex_unlock(&w->mu);
}

static void rv_on_registered(void *userdata, const char *device_id, const char *formatted_id) {
    tr_wan_client_t *w = (tr_wan_client_t *)userdata;
    (void)formatted_id;
    tr_wan_settings_t copy;
    bool changed = false;
    pthread_mutex_lock(&w->mu);
    if (device_id && device_id[0] && strcmp(w->cfg.device_id, device_id) != 0) {
        snprintf(w->cfg.device_id, sizeof(w->cfg.device_id), "%s", device_id);
        changed = true;
    }
    snprintf(w->state, sizeof(w->state), "connected");
    w->error[0] = '\0';
    copy = w->cfg;
    pthread_mutex_unlock(&w->mu);
    if (changed) {
        (void)tr_settings_save_wan(&copy);
    }
}

static void rv_on_incoming_connection(void *userdata, const char *session_id, const char *viewer_platform) {
    tr_wan_client_t *w = (tr_wan_client_t *)userdata;
    (void)viewer_platform;
    if (!w || !session_id || !session_id[0]) return;

    char ch_hex[65];
    tr_host_generate_random_hex(ch_hex, 16);
    bool pin_req = false;

    pthread_mutex_lock(&w->mu);
    wan_session_slot_t *slot = find_slot_locked(w, session_id, true);
    if (slot) {
        snprintf(slot->challenge, sizeof(slot->challenge), "%s", ch_hex);
        slot->authenticated = false;
    }
    pin_req = (w->cfg.access_pin[0] != '\0');
    pthread_mutex_unlock(&w->mu);

    (void)tail_rv_send_auth_challenge(&w->rv, session_id, ch_hex, pin_req);
}

static void rv_on_auth_response(void *userdata, const char *session_id, const char *hmac_hex) {
    tr_wan_client_t *w = (tr_wan_client_t *)userdata;
    if (!w || !session_id || !session_id[0]) return;

    char ch_copy[65] = {0};
    bool pin_req = false;
    pthread_mutex_lock(&w->mu);
    wan_session_slot_t *slot = find_slot_locked(w, session_id, false);
    if (slot) snprintf(ch_copy, sizeof(ch_copy), "%s", slot->challenge);
    pin_req = (w->cfg.access_pin[0] != '\0');
    pthread_mutex_unlock(&w->mu);

    bool ok = !pin_req;
    if (pin_req && ch_copy[0] && hmac_hex && hmac_hex[0]) {
        ok = tail_rv_verify_pin_hmac(&w->rv, session_id, ch_copy, hmac_hex);
    }
    if (!ok) {
        (void)tail_rv_send_auth_result(&w->rv, session_id, false, "invalid_pin", "Incorrect password", NULL);
        return;
    }

    pthread_mutex_lock(&w->mu);
    slot = find_slot_locked(w, session_id, false);
    if (slot) slot->authenticated = true;
    pthread_mutex_unlock(&w->mu);

    tr_display_t disps[TR_MAX_DISPLAYS];
    int dn = tr_capture_list_displays(disps, TR_MAX_DISPLAYS);
    if (dn < 0) dn = 0;

    tr_jb_t jb;
    tr_jb_init(&jb, 512);
    tr_jb_arr_begin(&jb);
    for (int i = 0; i < dn; ++i) {
        tr_host_write_display_json(&jb, &disps[i]);
    }
    tr_jb_arr_end(&jb);
    size_t dlen = 0;
    char *djson = tr_jb_take(&jb, &dlen);
    (void)tail_rv_send_auth_result(&w->rv, session_id, true, NULL, NULL, djson);
    free(djson);
}

static void rv_on_sdp_offer(void *userdata, const char *session_id, const char *sdp,
                            const char *display_id, int fps, int max_bitrate_mbps, int show_cursor) {
    tr_wan_client_t *w = (tr_wan_client_t *)userdata;
    if (!w || !w->host || !session_id || !sdp) return;

    bool authed = false;
    pthread_mutex_lock(&w->mu);
    wan_session_slot_t *slot = find_slot_locked(w, session_id, false);
    if (slot) authed = slot->authenticated;
    pthread_mutex_unlock(&w->mu);
    if (!authed) {
        (void)tail_rv_send_peer_disconnected(&w->rv, session_id, "not_authenticated");
        return;
    }

    tr_display_t disps[TR_MAX_DISPLAYS];
    int dn = tr_capture_list_displays(disps, TR_MAX_DISPLAYS);
    char chosen_disp[64] = {0};
    if (display_id && display_id[0]) {
        for (int i = 0; i < dn; ++i) {
            if (strcmp(disps[i].id, display_id) == 0) {
                snprintf(chosen_disp, sizeof(chosen_disp), "%s", disps[i].id);
                break;
            }
        }
    }
    if (!chosen_disp[0] && dn > 0) {
        snprintf(chosen_disp, sizeof(chosen_disp), "%s", disps[0].id);
    }

    tr_session_t *s = (tr_session_t *)calloc(1, sizeof(*s));
    if (!s) return;
    s->in_use = true;
    snprintf(s->id, sizeof(s->id), "%.39s", session_id);
    snprintf(s->owner, sizeof(s->owner), "wan:%.58s", session_id);
    snprintf(s->display_id, sizeof(s->display_id), "%s", chosen_disp);
    s->direct = true;
    s->fps = (fps == 30 || fps == 60) ? fps : 60;
    uint32_t mbps = (max_bitrate_mbps >= 1 && max_bitrate_mbps <= 30) ? (uint32_t)max_bitrate_mbps : 12u;
    s->max_bitrate_bps = mbps * 1000000u;
    s->target_bitrate_bps = s->max_bitrate_bps;
    s->show_cursor = (show_cursor != 0);
    s->audio_enabled = true;
    s->host = w->host;
    s->created_ms = tr_host_now_ms();
    pthread_mutex_init(&s->media_mu, NULL);
    atomic_init(&s->force_idr, true);
    atomic_init(&s->connected, false);
    atomic_init(&s->pacer_active, false);
    atomic_init(&s->tearing_down, false);
    atomic_init(&s->frames_encoded, 0);
    atomic_init(&s->disconnected_ms, 0);
    s->input = tr_input_create_for_display(s->display_id);
    s->rtc = tr_host_create_rtc(s);
    if (!s->rtc) {
        tr_host_teardown_session_resources(s);
        (void)tail_rv_send_peer_disconnected(&w->rv, session_id, "rtc_init_failed");
        return;
    }
    moonrtc_set_tailscale_only(s->rtc, 0);
    moonrtc_set_preferred_codec(s->rtc, "H264");

    /* Gather server-reflexive WAN candidate via STUN for direct UDP hole punching */
    char srflx_ip[64] = {0};
    uint16_t srflx_port = 0;
    char srflx_str[80] = {0};
    for (size_t i = 0; i < w->rv.stun_server_count; ++i) {
        if (moonrtc_gather_srflx(s->rtc, w->rv.stun_servers[i].host, w->rv.stun_servers[i].port,
                                 1200, srflx_ip, sizeof(srflx_ip), &srflx_port) == 0 &&
            srflx_ip[0] && srflx_port > 0) {
            snprintf(srflx_str, sizeof(srflx_str), "%s:%u", srflx_ip, (unsigned)srflx_port);
            pthread_mutex_lock(&w->mu);
            snprintf(w->srflx, sizeof(w->srflx), "%s", srflx_str);
            pthread_mutex_unlock(&w->mu);
            break;
        }
    }

    char ip_storage[8][64];
    size_t ip_n = tr_tailscale_local_ipv4s(ip_storage, 8);
    const char *host_ips[8];
    for (size_t i = 0; i < ip_n; ++i) host_ips[i] = ip_storage[i];
    if (ip_n == 0) {
        snprintf(ip_storage[0], sizeof(ip_storage[0]), "127.0.0.1");
        host_ips[0] = ip_storage[0];
        ip_n = 1;
    }
    snprintf(s->host_ip, sizeof(s->host_ip), "%s", host_ips[0]);

    char answer_sdp[16384];
    if (moonrtc_handle_offer(s->rtc, sdp, host_ips, ip_n, answer_sdp, sizeof(answer_sdp)) != 0) {
        tr_host_teardown_session_resources(s);
        (void)tail_rv_send_peer_disconnected(&w->rv, session_id, "sdp_offer_failed");
        return;
    }

    moonrtc_stats_t rstats;
    moonrtc_get_stats(s->rtc, &rstats);
    s->codec = (rstats.negotiated_codec == MOONRTC_CODEC_H265) ? TR_CODEC_HEVC : TR_CODEC_H264;
    s->capture_limits = tr_capture_fit_resolve_h264(rstats.negotiated_profile_level_id);

    tr_capture_t *cap = tr_host_create_capture(s);
    if (cap && tr_capture_start(cap) == 0) {
        pthread_mutex_lock(&s->media_mu);
        s->cap = cap;
        pthread_mutex_unlock(&s->media_mu);
    } else if (cap) {
        tr_capture_destroy(cap);
    }
    if (rstats.audio_enabled) {
        tr_host_start_audio(s);
    }

    bool attached = false;
    pthread_mutex_lock(&w->host->mu);
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        if (!w->host->sessions[i]) {
            w->host->sessions[i] = s;
            w->host->idle_since_ms = 0;
            attached = true;
            tr_host_refresh_idle_inhibit_locked(w->host);
            break;
        }
    }
    pthread_mutex_unlock(&w->host->mu);

    if (!attached) {
        tr_host_teardown_session_resources(s);
        (void)tail_rv_send_peer_disconnected(&w->rv, session_id, "session_limit");
        return;
    }

    pthread_mutex_lock(&w->mu);
    slot = find_slot_locked(w, session_id, false);
    if (slot) slot->session = s;
    pthread_mutex_unlock(&w->mu);

    (void)tail_rv_send_sdp_answer(&w->rv, session_id, answer_sdp, srflx_str[0] ? srflx_str : NULL);
}

static void rv_on_ice_candidate(void *userdata, const char *session_id, const char *candidate,
                                const char *sdp_mid, int mline_idx) {
    tr_wan_client_t *w = (tr_wan_client_t *)userdata;
    (void)sdp_mid;
    (void)mline_idx;
    if (!w || !session_id || !candidate || !candidate[0]) return;
    tr_session_t *s = NULL;
    pthread_mutex_lock(&w->mu);
    wan_session_slot_t *slot = find_slot_locked(w, session_id, false);
    if (slot) s = slot->session;
    pthread_mutex_unlock(&w->mu);
    if (s && s->rtc) {
        (void)moonrtc_add_remote_candidate_sdp(s->rtc, candidate);
    }
}

static void rv_on_peer_disconnected(void *userdata, const char *session_id, const char *reason) {
    tr_wan_client_t *w = (tr_wan_client_t *)userdata;
    (void)reason;
    if (!w || !w->host || !session_id) return;
    tr_session_t *s = NULL;
    pthread_mutex_lock(&w->mu);
    wan_session_slot_t *slot = find_slot_locked(w, session_id, false);
    if (slot) {
        s = slot->session;
        memset(slot, 0, sizeof(*slot));
    }
    pthread_mutex_unlock(&w->mu);
    if (s) {
        bool detached = false;
        pthread_mutex_lock(&w->host->mu);
        detached = tr_host_detach_session_locked(w->host, s);
        if (detached) tr_host_refresh_idle_inhibit_locked(w->host);
        pthread_mutex_unlock(&w->host->mu);
        if (detached) tr_host_teardown_session_resources(s);
    }
}

static void close_transport(tr_wan_client_t *w) {
    pthread_mutex_lock(&w->send_mu);
    if (w->ssl) {
        SSL_shutdown(w->ssl);
        SSL_free(w->ssl);
        w->ssl = NULL;
    }
    if (w->sock_fd >= 0) {
        close(w->sock_fd);
        w->sock_fd = -1;
    }
    pthread_mutex_unlock(&w->send_mu);
}

static bool connect_websocket(tr_wan_client_t *w, const char *url) {
    bool use_tls = true;
    char host[128] = {0};
    uint16_t port = 443;
    char path[256] = {0};
    if (!parse_ws_url(url, &use_tls, host, sizeof(host), &port, path, sizeof(path))) {
        rv_on_state_changed(w, TAIL_RV_STATE_ERROR, "Invalid server URL");
        return false;
    }

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
        rv_on_state_changed(w, TAIL_RV_STATE_ERROR, "DNS lookup failed");
        return false;
    }

    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv = { .tv_sec = 8, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        rv_on_state_changed(w, TAIL_RV_STATE_ERROR, "Server unreachable");
        return false;
    }

    w->use_tls = use_tls;
    w->sock_fd = fd;
    if (use_tls) {
        if (!w->ssl_ctx) {
            w->ssl_ctx = SSL_CTX_new(TLS_client_method());
            if (w->ssl_ctx) SSL_CTX_set_default_verify_paths(w->ssl_ctx);
        }
        if (!w->ssl_ctx) {
            close_transport(w);
            return false;
        }
        w->ssl = SSL_new(w->ssl_ctx);
        if (!w->ssl) {
            close_transport(w);
            return false;
        }
        SSL_set_tlsext_host_name(w->ssl, host);
        SSL_set_fd(w->ssl, fd);
        if (SSL_connect(w->ssl) != 1) {
            close_transport(w);
            rv_on_state_changed(w, TAIL_RV_STATE_ERROR, "TLS handshake failed");
            return false;
        }
    }

    /* RFC 6455 HTTP Upgrade request */
    uint8_t key_raw[16];
    if (RAND_bytes(key_raw, sizeof(key_raw)) != 1) {
        for (size_t i = 0; i < sizeof(key_raw); ++i) key_raw[i] = (uint8_t)(i * 19u + 7u);
    }
    char key_b64[32];
    EVP_EncodeBlock((unsigned char *)key_b64, key_raw, (int)sizeof(key_raw));

    char req[768];
    int rlen = snprintf(req, sizeof(req),
                        "GET %s HTTP/1.1\r\n"
                        "Host: %s:%u\r\n"
                        "Upgrade: websocket\r\n"
                        "Connection: Upgrade\r\n"
                        "Sec-WebSocket-Key: %s\r\n"
                        "Sec-WebSocket-Version: 13\r\n"
                        "User-Agent: AnyMoon-Linux/%s\r\n\r\n",
                        path, host, (unsigned)port, key_b64, ANYMOON_VERSION);
    if (rlen <= 0 || transport_write_all(w, (const uint8_t *)req, (size_t)rlen) != 0) {
        close_transport(w);
        return false;
    }

    char resp[2048];
    size_t got = 0;
    bool headers_done = false;
    while (got + 1 < sizeof(resp)) {
        uint8_t ch = 0;
        if (transport_read_exact(w, &ch, 1) != 0) break;
        resp[got++] = (char)ch;
        resp[got] = '\0';
        if (got >= 4 && memcmp(resp + got - 4, "\r\n\r\n", 4) == 0) {
            headers_done = true;
            break;
        }
    }
    if (!headers_done || strstr(resp, " 101 ") == NULL) {
        close_transport(w);
        rv_on_state_changed(w, TAIL_RV_STATE_ERROR, "WebSocket upgrade rejected");
        return false;
    }
    return true;
}

static void *wan_worker_main(void *arg) {
    tr_wan_client_t *w = (tr_wan_client_t *)arg;
    int backoff_ms = 1000;

    while (!atomic_load(&w->stop_req)) {
        tr_wan_settings_t snap;
        pthread_mutex_lock(&w->mu);
        snap = w->cfg;
        pthread_mutex_unlock(&w->mu);

        if (!snap.enabled) {
            rv_on_state_changed(w, TAIL_RV_STATE_DISCONNECTED, NULL);
            for (int i = 0; i < 10 && !atomic_load(&w->stop_req) && !atomic_load(&w->reconnect_req); ++i) {
                usleep(100000);
            }
            atomic_store(&w->reconnect_req, false);
            continue;
        }

        atomic_store(&w->reconnect_req, false);
        rv_on_state_changed(w, TAIL_RV_STATE_CONNECTING, NULL);

        tail_rv_config_t rcfg;
        memset(&rcfg, 0, sizeof(rcfg));
        snprintf(rcfg.rendezvous_url, sizeof(rcfg.rendezvous_url), "%s", snap.rendezvous_url);
        snprintf(rcfg.device_id, sizeof(rcfg.device_id), "%s", snap.device_id);
        compute_sha256_hex(snap.device_secret, rcfg.device_secret_commit);
        snprintf(rcfg.access_pin, sizeof(rcfg.access_pin), "%s", snap.access_pin);
        snprintf(rcfg.host_name, sizeof(rcfg.host_name), "%s",
                 snap.display_name[0] ? snap.display_name : w->host->hostname);
        snprintf(rcfg.platform, sizeof(rcfg.platform), "linux");
        snprintf(rcfg.version, sizeof(rcfg.version), "%s", ANYMOON_VERSION);

        tail_rv_callbacks_t rcb;
        memset(&rcb, 0, sizeof(rcb));
        rcb.user_data = w;
        rcb.ws_send_text = wan_ws_send_text;
        rcb.hmac_sha256_hex = wan_hmac_sha256_hex;
        rcb.on_state_changed = rv_on_state_changed;
        rcb.on_registered = rv_on_registered;
        rcb.on_incoming_connection = rv_on_incoming_connection;
        rcb.on_auth_response = rv_on_auth_response;
        rcb.on_sdp_offer = rv_on_sdp_offer;
        rcb.on_ice_candidate = rv_on_ice_candidate;
        rcb.on_peer_disconnected = rv_on_peer_disconnected;

        tail_rv_init(&w->rv, &rcfg, &rcb);

        if (!connect_websocket(w, snap.rendezvous_url)) {
            int waited = 0;
            while (waited < backoff_ms && !atomic_load(&w->stop_req) && !atomic_load(&w->reconnect_req)) {
                usleep(100000);
                waited += 100;
            }
            backoff_ms = (backoff_ms < 15000) ? (backoff_ms * 2) : 15000;
            continue;
        }

        backoff_ms = 1000;
        w->last_rx_ms = tr_host_now_ms();
        uint64_t last_hb_ms = w->last_rx_ms;

        bool do_regen = atomic_exchange(&w->regen_req, false);
        if (tail_rv_send_register(&w->rv, do_regen) != 0) {
            close_transport(w);
            continue;
        }

        while (!atomic_load(&w->stop_req) && !atomic_load(&w->reconnect_req)) {
            if (atomic_exchange(&w->regen_req, false)) {
                if (tail_rv_send_register(&w->rv, true) != 0) break;
            }
            uint64_t now = tr_host_now_ms();
            uint64_t hb_int = w->rv.heartbeat_interval_ms ? w->rv.heartbeat_interval_ms : 15000u;
            if (now - last_hb_ms >= hb_int) {
                last_hb_ms = now;
                int active = 0;
                pthread_mutex_lock(&w->host->mu);
                for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
                    if (w->host->sessions[i]) active++;
                }
                pthread_mutex_unlock(&w->host->mu);
                if (tail_rv_send_heartbeat(&w->rv, "srflx", active) != 0) break;
            }
            if (now - w->last_rx_ms > 45000ULL) {
                break; /* Stale NAT / half-open socket watchdog */
            }

            bool has_ssl_pending = (w->use_tls && w->ssl && SSL_pending(w->ssl) > 0);
            if (!has_ssl_pending) {
                struct pollfd pfd = { .fd = w->sock_fd, .events = POLLIN };
                int pr = poll(&pfd, 1, 250);
                if (pr == 0) continue;
                if (pr < 0) {
                    if (errno == EINTR) continue;
                    break;
                }
                if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
            }

            uint8_t h2[2];
            if (transport_read_exact(w, h2, 2) != 0) break;
            uint8_t opcode = h2[0] & 0x0Fu;
            bool masked = (h2[1] & 0x80u) != 0;
            uint64_t plen = h2[1] & 0x7Fu;
            if (plen == 126) {
                uint8_t e2[2];
                if (transport_read_exact(w, e2, 2) != 0) break;
                plen = ((uint64_t)e2[0] << 8) | e2[1];
            } else if (plen == 127) {
                uint8_t e8[8];
                if (transport_read_exact(w, e8, 8) != 0) break;
                plen = 0;
                for (int i = 0; i < 8; ++i) plen = (plen << 8) | e8[i];
            }
            uint8_t mkey[4] = {0};
            if (masked && transport_read_exact(w, mkey, 4) != 0) break;
            if (plen > 512 * 1024) break;

            uint8_t *payload = (uint8_t *)malloc((size_t)plen + 1);
            if (!payload) break;
            if (plen > 0 && transport_read_exact(w, payload, (size_t)plen) != 0) {
                free(payload);
                break;
            }
            if (masked) {
                for (uint64_t i = 0; i < plen; ++i) payload[i] ^= mkey[i & 3u];
            }
            payload[plen] = '\0';
            w->last_rx_ms = tr_host_now_ms();

            if (opcode == 0x01u) {
                (void)tail_rv_handle_text_frame(&w->rv, (const char *)payload, (size_t)plen);
            } else if (opcode == 0x09u) {
                (void)ws_send_frame(w, 0x0Au, payload, (size_t)plen); /* Pong */
            } else if (opcode == 0x08u) {
                free(payload);
                break; /* Close */
            }
            free(payload);
        }

        close_transport(w);
    }

    close_transport(w);
    return NULL;
}

tr_wan_client_t *tr_wan_create(tr_host_t *host) {
    tr_wan_client_t *w = (tr_wan_client_t *)calloc(1, sizeof(*w));
    if (!w) return NULL;
    w->host = host;
    w->sock_fd = -1;
    pthread_mutex_init(&w->mu, NULL);
    pthread_mutex_init(&w->send_mu, NULL);
    atomic_init(&w->stop_req, false);
    atomic_init(&w->reconnect_req, false);
    atomic_init(&w->regen_req, false);
    snprintf(w->state, sizeof(w->state), "disconnected");

    tr_settings_load_wan(&w->cfg);
    bool need_save = false;
    if (!w->cfg.rendezvous_url[0]) {
        anymoon_default_rendezvous_url(w->cfg.rendezvous_url, sizeof(w->cfg.rendezvous_url));
        need_save = true;
    }
    if (!w->cfg.device_secret[0]) {
        tr_host_generate_random_hex(w->cfg.device_secret, 32);
        need_save = true;
    }
    if (!w->cfg.access_pin[0] && strcmp(w->cfg.pin_mode, "custom") != 0) {
        uint8_t r[2] = {0};
        if (RAND_bytes(r, 2) != 1) { r[0] = 0x24; r[1] = 0x71; }
        unsigned v = 1000u + ((((unsigned)r[0] << 8) | r[1]) % 9000u);
        snprintf(w->cfg.access_pin, sizeof(w->cfg.access_pin), "%04u", v);
        need_save = true;
    }
    if (need_save) (void)tr_settings_save_wan(&w->cfg);
    return w;
}

void tr_wan_start(tr_wan_client_t *w) {
    if (!w || w->worker_started) return;
    atomic_store(&w->stop_req, false);
    if (pthread_create(&w->worker, NULL, wan_worker_main, w) == 0) {
        w->worker_started = true;
    }
}

void tr_wan_stop(tr_wan_client_t *w) {
    if (!w) return;
    atomic_store(&w->stop_req, true);
    if (w->sock_fd >= 0) shutdown(w->sock_fd, SHUT_RDWR);
    if (w->worker_started) {
        pthread_join(w->worker, NULL);
        w->worker_started = false;
    }
    close_transport(w);
}

void tr_wan_destroy(tr_wan_client_t *w) {
    if (!w) return;
    tr_wan_stop(w);
    if (w->ssl_ctx) {
        SSL_CTX_free(w->ssl_ctx);
        w->ssl_ctx = NULL;
    }
    pthread_mutex_destroy(&w->send_mu);
    pthread_mutex_destroy(&w->mu);
    free(w);
}

void tr_wan_get_status(tr_wan_client_t *w, tr_wan_status_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!w) {
        snprintf(out->state, sizeof(out->state), "disconnected");
        return;
    }
    char def_ws[256];
    anymoon_default_rendezvous_url(def_ws, sizeof(def_ws));
    pthread_mutex_lock(&w->mu);
    out->enabled = w->cfg.enabled;
    snprintf(out->state, sizeof(out->state), "%s", w->state);
    bool is_custom = (w->cfg.rendezvous_url[0] != '\0' && strcmp(w->cfg.rendezvous_url, def_ws) != 0);
    out->is_custom_server = is_custom;
    if (is_custom) {
        snprintf(out->rendezvous_url, sizeof(out->rendezvous_url), "%s", w->cfg.rendezvous_url);
    }
    derive_portal_url(w->cfg.rendezvous_url, out->portal_url, sizeof(out->portal_url));
    snprintf(out->device_id, sizeof(out->device_id), "%s", w->cfg.device_id);
    if (w->cfg.device_id[0]) {
        tail_rv_format_id(w->cfg.device_id, out->formatted_id);
    }
    snprintf(out->access_pin, sizeof(out->access_pin), "%s", w->cfg.access_pin);
    snprintf(out->pin_mode, sizeof(out->pin_mode), "%s", w->cfg.pin_mode[0] ? w->cfg.pin_mode : "keep");
    snprintf(out->display_name, sizeof(out->display_name), "%s", w->cfg.display_name);
    snprintf(out->recordings_dir, sizeof(out->recordings_dir), "%s", w->cfg.recordings_dir);
    snprintf(out->srflx, sizeof(out->srflx), "%s", w->srflx);
    snprintf(out->error, sizeof(out->error), "%s", w->error);
    pthread_mutex_unlock(&w->mu);
}

bool tr_wan_update(tr_wan_client_t *w,
                   const bool *enabled,
                   const char *rendezvous_url,
                   const char *access_pin,
                   const char *pin_mode,
                   const char *display_name,
                   const char *recordings_dir,
                   bool regenerate_id) {
    if (!w) return false;
    bool need_reconn = false;
    tr_wan_settings_t copy;

    pthread_mutex_lock(&w->mu);
    if (enabled) {
        if (w->cfg.enabled != *enabled) need_reconn = true;
        w->cfg.enabled = *enabled;
    }
    if (rendezvous_url) {
        char next_url[256];
        if (rendezvous_url[0]) {
            snprintf(next_url, sizeof(next_url), "%s", rendezvous_url);
        } else {
            anymoon_default_rendezvous_url(next_url, sizeof(next_url));
        }
        if (strcmp(w->cfg.rendezvous_url, next_url) != 0) {
            snprintf(w->cfg.rendezvous_url, sizeof(w->cfg.rendezvous_url), "%s", next_url);
            need_reconn = true;
        }
    }
    if (access_pin) {
        snprintf(w->cfg.access_pin, sizeof(w->cfg.access_pin), "%s", access_pin);
        snprintf(w->rv.config.access_pin, sizeof(w->rv.config.access_pin), "%s", access_pin);
    }
    if (pin_mode && pin_mode[0]) {
        snprintf(w->cfg.pin_mode, sizeof(w->cfg.pin_mode), "%s", pin_mode);
    }
    if (display_name) {
        if (strcmp(w->cfg.display_name, display_name) != 0) {
            snprintf(w->cfg.display_name, sizeof(w->cfg.display_name), "%s", display_name);
            need_reconn = true;
        }
    }
    if (recordings_dir) {
        snprintf(w->cfg.recordings_dir, sizeof(w->cfg.recordings_dir), "%s", recordings_dir);
    }
    if (regenerate_id) {
        w->cfg.device_id[0] = '\0';
        atomic_store(&w->regen_req, true);
    }
    copy = w->cfg;
    pthread_mutex_unlock(&w->mu);

    (void)tr_settings_save_wan(&copy);
    if (need_reconn) {
        atomic_store(&w->reconnect_req, true);
    }
    return true;
}
