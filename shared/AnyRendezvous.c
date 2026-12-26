#include "AnyRendezvous.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_state(tail_rv_client_t *c, tail_rv_state_t st, const char *err)
{
    c->state = st;
    if (err && err[0] != '\0') {
        snprintf(c->last_error, sizeof(c->last_error), "%s", err);
    } else if (st != TAIL_RV_STATE_ERROR) {
        c->last_error[0] = '\0';
    }
    if (c->cb.on_state_changed) {
        c->cb.on_state_changed(c->cb.user_data, st, c->last_error);
    }
}

void tail_rv_init(tail_rv_client_t *c, const tail_rv_config_t *cfg, const tail_rv_callbacks_t *cb)
{
    if (!c) return;
    memset(c, 0, sizeof(*c));
    if (cfg) c->config = *cfg;
    if (cb) c->cb = *cb;
    c->state = TAIL_RV_STATE_DISCONNECTED;
    c->heartbeat_interval_ms = 25000u;
    if (c->config.device_id[0] != '\0') {
        tail_rv_format_id(c->config.device_id, c->formatted_id);
    }
}

bool tail_rv_normalize_id(const char *raw, char out_9[10])
{
    if (!raw || !out_9) return false;
    size_t n = 0;
    for (const char *p = raw; *p; p++) {
        if (*p == '-' || *p == ' ' || *p == '\t') continue;
        if (!isdigit((unsigned char)*p) || n >= 9u) return false;
        out_9[n++] = *p;
    }
    if (n != 9u) return false;
    out_9[9] = '\0';
    return true;
}

bool tail_rv_format_id(const char *raw, char out_fmt[12])
{
    char d[10];
    if (!out_fmt || !tail_rv_normalize_id(raw, d)) return false;
    snprintf(out_fmt, 12, "%.3s-%.3s-%.3s", d, d + 3, d + 6);
    return true;
}

bool tail_rv_parse_stun_url(const char *url, char *out_host, size_t host_cap, uint16_t *out_port)
{
    if (!url || !out_host || host_cap < 4 || !out_port) return false;
    if (strncmp(url, "stun:", 5) != 0) return false;
    const char *p = url + 5;
    if (strncmp(p, "//", 2) == 0) p += 2;
    const char *colon = strrchr(p, ':');
    size_t host_len = colon ? (size_t)(colon - p) : strlen(p);
    if (host_len == 0 || host_len >= host_cap) return false;
    memcpy(out_host, p, host_len);
    out_host[host_len] = '\0';
    if (colon && colon[1] != '\0') {
        unsigned long port = strtoul(colon + 1, NULL, 10);
        if (port == 0 || port > 65535u) return false;
        *out_port = (uint16_t)port;
    } else {
        *out_port = 3478u;
    }
    return true;
}

/* Minimal JSON string escaper */
static size_t json_escape(const char *src, char *dst, size_t cap)
{
    if (!dst || cap == 0) return 0;
    size_t pos = 0;
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    for (const unsigned char *p = (const unsigned char *)src; *p && pos + 6 < cap; p++) {
        switch (*p) {
            case '"':  dst[pos++] = '\\'; dst[pos++] = '"'; break;
            case '\\': dst[pos++] = '\\'; dst[pos++] = '\\'; break;
            case '\r': dst[pos++] = '\\'; dst[pos++] = 'r'; break;
            case '\n': dst[pos++] = '\\'; dst[pos++] = 'n'; break;
            case '\t': dst[pos++] = '\\'; dst[pos++] = 't'; break;
            default:
                if (*p >= 0x20u) {
                    dst[pos++] = (char)*p;
                }
                break;
        }
    }
    dst[pos] = '\0';
    return pos;
}

/* Minimal flat JSON string field extractor (handles escaped \r, \n, \", \\) */
static bool json_get_string(const char *json, const char *key, char *out, size_t out_cap)
{
    if (!json || !key || !out || out_cap == 0) return false;
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return false;
    p++;
    size_t pos = 0;
    while (*p && *p != '"') {
        char ch = *p++;
        if (ch == '\\' && *p) {
            char esc = *p++;
            if (esc == 'r') ch = '\r';
            else if (esc == 'n') ch = '\n';
            else if (esc == 't') ch = '\t';
            else ch = esc;
        }
        if (pos + 1 < out_cap) {
            out[pos++] = ch;
        }
    }
    out[pos] = '\0';
    return true;
}

static int json_get_int(const char *json, const char *key, int fallback)
{
    if (!json || !key) return fallback;
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return fallback;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p == '-' || isdigit((unsigned char)*p)) {
        return (int)strtol(p, NULL, 10);
    }
    return fallback;
}

static bool json_get_bool(const char *json, const char *key, bool fallback)
{
    if (!json || !key) return fallback;
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return fallback;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (strncmp(p, "true", 4) == 0) return true;
    if (strncmp(p, "false", 5) == 0) return false;
    return fallback;
}

static void parse_stun_list(tail_rv_client_t *c, const char *json)
{
    c->stun_server_count = 0;
    const char *p = json;
    while (c->stun_server_count < TAIL_RV_MAX_STUN_SERVERS && (p = strstr(p, "stun:")) != NULL) {
        char url[160];
        size_t n = 0;
        while (p[n] && p[n] != '"' && p[n] != '\'' && !isspace((unsigned char)p[n]) && n + 1 < sizeof(url)) {
            url[n] = p[n];
            n++;
        }
        url[n] = '\0';
        tail_rv_stun_server_t *dst = &c->stun_servers[c->stun_server_count];
        if (tail_rv_parse_stun_url(url, dst->host, sizeof(dst->host), &dst->port)) {
            c->stun_server_count++;
        }
        p += (n > 0 ? n : 5);
    }
}

int tail_rv_send_register(tail_rv_client_t *c, bool regenerate)
{
    if (!c || !c->cb.ws_send_text || !c->cb.hmac_sha256_hex || c->server_nonce[0] == '\0') {
        return -1;
    }
    char proof[65];
    if (c->cb.hmac_sha256_hex(c->config.device_secret_commit, c->server_nonce, proof) != 0) {
        return -2;
    }
    char esc_name[128], esc_plat[48], esc_ver[48];
    json_escape(c->config.host_name, esc_name, sizeof(esc_name));
    json_escape(c->config.platform, esc_plat, sizeof(esc_plat));
    json_escape(c->config.version, esc_ver, sizeof(esc_ver));

    char buf[1024];
    int n = snprintf(
        buf, sizeof(buf),
        "{\"type\":\"register\",\"role\":\"host\",\"deviceId\":\"%s\","
        "\"deviceSecretCommit\":\"%s\",\"proof\":\"%s\",\"regenerate\":%s,"
        "\"hostMeta\":{\"name\":\"%s\",\"platform\":\"%s\",\"version\":\"%s\",\"codecs\":[\"H265\",\"H264\"]}}",
        regenerate ? "" : c->config.device_id,
        c->config.device_secret_commit,
        proof,
        regenerate ? "true" : "false",
        esc_name, esc_plat, esc_ver);
    if (n <= 0 || (size_t)n >= sizeof(buf)) return -3;
    return c->cb.ws_send_text(c->cb.user_data, buf, (size_t)n);
}

int tail_rv_send_heartbeat(tail_rv_client_t *c, const char *nat_status, int active_sessions)
{
    if (!c || !c->cb.ws_send_text) return -1;
    char buf[256];
    int n = snprintf(buf, sizeof(buf),
                     "{\"type\":\"heartbeat\",\"natStatus\":\"%s\",\"activeSessions\":%d}",
                     nat_status ? nat_status : "unknown",
                     active_sessions < 0 ? 0 : active_sessions);
    if (n <= 0 || (size_t)n >= sizeof(buf)) return -2;
    return c->cb.ws_send_text(c->cb.user_data, buf, (size_t)n);
}

int tail_rv_send_auth_challenge(tail_rv_client_t *c, const char *session_id,
                                const char *challenge_hex, bool pin_required)
{
    if (!c || !c->cb.ws_send_text || !session_id || !challenge_hex) return -1;
    char esc_name[128];
    json_escape(c->config.host_name, esc_name, sizeof(esc_name));
    char buf[512];
    int n = snprintf(
        buf, sizeof(buf),
        "{\"type\":\"auth_challenge\",\"sessionId\":\"%s\",\"challenge\":\"%s\","
        "\"pinRequired\":%s,\"hostName\":\"%s\",\"codecs\":[\"H265\",\"H264\"]}",
        session_id, challenge_hex, pin_required ? "true" : "false", esc_name);
    if (n <= 0 || (size_t)n >= sizeof(buf)) return -2;
    return c->cb.ws_send_text(c->cb.user_data, buf, (size_t)n);
}

int tail_rv_send_auth_result(tail_rv_client_t *c, const char *session_id,
                             bool ok, const char *err_code, const char *err_msg,
                             const char *displays_json)
{
    if (!c || !c->cb.ws_send_text || !session_id) return -1;
    char buf[2048];
    int n;
    if (ok) {
        n = snprintf(buf, sizeof(buf),
                     "{\"type\":\"auth_result\",\"sessionId\":\"%s\",\"ok\":true,\"displays\":%s}",
                     session_id, (displays_json && displays_json[0]) ? displays_json : "[]");
    } else {
        char esc_msg[256];
        json_escape(err_msg ? err_msg : "Authentication failed", esc_msg, sizeof(esc_msg));
        n = snprintf(buf, sizeof(buf),
                     "{\"type\":\"auth_result\",\"sessionId\":\"%s\",\"ok\":false,\"code\":\"%s\",\"message\":\"%s\"}",
                     session_id, err_code ? err_code : "AUTH_FAILED", esc_msg);
    }
    if (n <= 0 || (size_t)n >= sizeof(buf)) return -2;
    return c->cb.ws_send_text(c->cb.user_data, buf, (size_t)n);
}

int tail_rv_send_sdp_answer(tail_rv_client_t *c, const char *session_id,
                            const char *sdp, const char *srflx_str)
{
    if (!c || !c->cb.ws_send_text || !session_id || !sdp) return -1;
    size_t sdp_cap = strlen(sdp) * 2u + 32u;
    size_t total_cap = sdp_cap + 256u;
    char *esc_sdp = (char *)malloc(sdp_cap);
    char *buf = (char *)malloc(total_cap);
    if (!esc_sdp || !buf) {
        free(esc_sdp);
        free(buf);
        return -2;
    }
    json_escape(sdp, esc_sdp, sdp_cap);
    int n = snprintf(buf, total_cap,
                     "{\"type\":\"sdp_answer\",\"sessionId\":\"%s\",\"sdp\":\"%s\",\"srflx\":\"%s\"}",
                     session_id, esc_sdp, srflx_str ? srflx_str : "");
    int rc = (n > 0 && (size_t)n < total_cap)
        ? c->cb.ws_send_text(c->cb.user_data, buf, (size_t)n)
        : -3;
    free(esc_sdp);
    free(buf);
    return rc;
}

int tail_rv_send_ice_candidate(tail_rv_client_t *c, const char *session_id,
                               const char *candidate, const char *sdp_mid, int mline_idx)
{
    if (!c || !c->cb.ws_send_text || !session_id) return -1;
    char esc_cand[1024];
    json_escape(candidate ? candidate : "", esc_cand, sizeof(esc_cand));
    char buf[1400];
    int n = snprintf(
        buf, sizeof(buf),
        "{\"type\":\"ice_candidate\",\"sessionId\":\"%s\",\"candidate\":\"%s\",\"sdpMid\":\"%s\",\"sdpMLineIndex\":%d}",
        session_id, esc_cand, sdp_mid ? sdp_mid : "0", mline_idx);
    if (n <= 0 || (size_t)n >= sizeof(buf)) return -2;
    return c->cb.ws_send_text(c->cb.user_data, buf, (size_t)n);
}

int tail_rv_send_peer_disconnected(tail_rv_client_t *c, const char *session_id, const char *reason)
{
    if (!c || !c->cb.ws_send_text || !session_id) return -1;
    char buf[256];
    int n = snprintf(buf, sizeof(buf),
                     "{\"type\":\"peer_disconnected\",\"sessionId\":\"%s\",\"reason\":\"%s\"}",
                     session_id, reason ? reason : "peer_closed");
    if (n <= 0 || (size_t)n >= sizeof(buf)) return -2;
    return c->cb.ws_send_text(c->cb.user_data, buf, (size_t)n);
}

bool tail_rv_verify_pin_hmac(const tail_rv_client_t *c, const char *session_id,
                             const char *challenge_hex, const char *viewer_hmac_hex)
{
    if (!c || !session_id || !challenge_hex) return false;
    if (c->config.access_pin[0] == '\0') return true; /* no PIN required */
    if (!viewer_hmac_hex || strlen(viewer_hmac_hex) != 64u || !c->cb.hmac_sha256_hex) return false;

    char msg[200];
    snprintf(msg, sizeof(msg), "%s:%s", challenge_hex, session_id);
    char expected[65];
    if (c->cb.hmac_sha256_hex(c->config.access_pin, msg, expected) != 0) return false;

    uint8_t diff = 0;
    for (size_t i = 0; i < 64u; i++) {
        diff |= (uint8_t)(tolower((unsigned char)expected[i]) ^ tolower((unsigned char)viewer_hmac_hex[i]));
    }
    return diff == 0;
}

int tail_rv_handle_text_frame(tail_rv_client_t *c, const char *json, size_t len)
{
    if (!c || !json || len == 0) return -1;
    char type[40];
    if (!json_get_string(json, "type", type, sizeof(type))) return -1;

    if (strcmp(type, "hello") == 0) {
        json_get_string(json, "nonce", c->server_nonce, sizeof(c->server_nonce));
        c->heartbeat_interval_ms = (uint32_t)json_get_int(json, "heartbeatIntervalMs", 25000);
        parse_stun_list(c, json);
        set_state(c, TAIL_RV_STATE_CONNECTING, NULL);
        return tail_rv_send_register(c, false);
    }
    if (strcmp(type, "registered") == 0) {
        char id[16], fmt[16];
        if (json_get_string(json, "deviceId", id, sizeof(id))) {
            snprintf(c->config.device_id, sizeof(c->config.device_id), "%s", id);
            if (!json_get_string(json, "formattedId", fmt, sizeof(fmt))) {
                tail_rv_format_id(id, fmt);
            }
            snprintf(c->formatted_id, sizeof(c->formatted_id), "%s", fmt);
        }
        parse_stun_list(c, json);
        set_state(c, TAIL_RV_STATE_CONNECTED, NULL);
        if (c->cb.on_registered) {
            c->cb.on_registered(c->cb.user_data, c->config.device_id, c->formatted_id);
        }
        return 0;
    }
    if (strcmp(type, "heartbeat_ack") == 0) {
        return 0;
    }
    if (strcmp(type, "incoming_connection") == 0) {
        char sid[TAIL_RV_MAX_SESSION_ID], plat[32] = "web", caller[96] = "";
        if (json_get_string(json, "sessionId", sid, sizeof(sid)) && c->cb.on_incoming_connection) {
            (void)json_get_string(json, "name", caller, sizeof(caller));
            (void)json_get_string(json, "platform", plat, sizeof(plat));
            c->cb.on_incoming_connection(c->cb.user_data, sid, caller[0] ? caller : plat);
        }
        return 0;
    }
    if (strcmp(type, "auth_response") == 0) {
        char sid[TAIL_RV_MAX_SESSION_ID], hmac[68] = "";
        if (json_get_string(json, "sessionId", sid, sizeof(sid)) && c->cb.on_auth_response) {
            (void)json_get_string(json, "hmac", hmac, sizeof(hmac));
            c->cb.on_auth_response(c->cb.user_data, sid, hmac);
        }
        return 0;
    }
    if (strcmp(type, "sdp_offer") == 0) {
        char sid[TAIL_RV_MAX_SESSION_ID], disp[64] = "display-0";
        if (!json_get_string(json, "sessionId", sid, sizeof(sid))) return -1;
        (void)json_get_string(json, "displayId", disp, sizeof(disp));
        int fps = json_get_int(json, "fps", 60);
        int mbps = json_get_int(json, "maxBitrateMbps", 25);
        bool cursor = json_get_bool(json, "showCursor", true);
        char *sdp = (char *)malloc(len + 1u);
        if (!sdp) return -2;
        if (json_get_string(json, "sdp", sdp, len + 1u) && c->cb.on_sdp_offer) {
            c->cb.on_sdp_offer(c->cb.user_data, sid, sdp, disp, fps, mbps, cursor ? 1 : 0);
        }
        free(sdp);
        return 0;
    }
    if (strcmp(type, "ice_candidate") == 0) {
        char sid[TAIL_RV_MAX_SESSION_ID], cand[1024] = "", mid[32] = "0";
        if (json_get_string(json, "sessionId", sid, sizeof(sid)) && c->cb.on_ice_candidate) {
            (void)json_get_string(json, "candidate", cand, sizeof(cand));
            (void)json_get_string(json, "sdpMid", mid, sizeof(mid));
            int mline = json_get_int(json, "sdpMLineIndex", 0);
            c->cb.on_ice_candidate(c->cb.user_data, sid, cand, mid, mline);
        }
        return 0;
    }
    if (strcmp(type, "tunnel_start") == 0) {
        char sid[TAIL_RV_MAX_SESSION_ID], disp[64] = "display-0";
        if (json_get_string(json, "sessionId", sid, sizeof(sid)) && c->cb.on_tunnel_start) {
            (void)json_get_string(json, "displayId", disp, sizeof(disp));
            int fps = json_get_int(json, "fps", 10);
            c->cb.on_tunnel_start(c->cb.user_data, sid, disp, fps);
        }
        return 0;
    }
    if (strcmp(type, "tunnel_stop") == 0) {
        char sid[TAIL_RV_MAX_SESSION_ID];
        if (json_get_string(json, "sessionId", sid, sizeof(sid)) && c->cb.on_tunnel_stop) {
            c->cb.on_tunnel_stop(c->cb.user_data, sid);
        }
        return 0;
    }
    if (strcmp(type, "tunnel_input") == 0) {
        char sid[TAIL_RV_MAX_SESSION_ID];
        if (json_get_string(json, "sessionId", sid, sizeof(sid)) && c->cb.on_tunnel_input) {
            c->cb.on_tunnel_input(c->cb.user_data, sid, json, len);
        }
        return 0;
    }
    if (strcmp(type, "peer_disconnected") == 0) {
        char sid[TAIL_RV_MAX_SESSION_ID], reason[64] = "peer_closed";
        if (json_get_string(json, "sessionId", sid, sizeof(sid)) && c->cb.on_peer_disconnected) {
            (void)json_get_string(json, "reason", reason, sizeof(reason));
            c->cb.on_peer_disconnected(c->cb.user_data, sid, reason);
        }
        return 0;
    }
    if (strcmp(type, "error") == 0) {
        char code[48] = "";
        char msg[160] = "Signaling error";
        (void)json_get_string(json, "code", code, sizeof(code));
        (void)json_get_string(json, "message", msg, sizeof(msg));
        /* Do not flip the host's online registration state to ERROR for a single ended session. */
        if (strcmp(code, "SESSION_NOT_FOUND") == 0) {
            return 0;
        }
        set_state(c, TAIL_RV_STATE_ERROR, msg);
        return 0;
    }
    return 0;
}
