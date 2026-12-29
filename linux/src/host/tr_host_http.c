#include "tr_host_internal.h"
#include "tr_settings.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TR_AUTH_MAX_FAILS            10
#define TR_AUTH_WINDOW_MS            60000ULL

static bool is_loopback_ip(const char *ip) {
    return ip && (strcmp(ip, "127.0.0.1") == 0 || strcmp(ip, "::1") == 0);
}

static bool extract_xff_last_ip(const anyhttp_req_t *req, char *out, size_t cap) {
    if (!req || !out || cap == 0) return false;
    const char *xff = anyhttp_header(req, "X-Forwarded-For");
    if (!xff || !xff[0]) return false;
    const char *last = strrchr(xff, ',');
    const char *p = last ? last + 1 : xff;
    while (*p == ' ' || *p == '\t') p++;
    snprintf(out, cap, "%s", p);
    size_t l = strlen(out);
    while (l > 0 && (out[l - 1] == ' ' || out[l - 1] == '\t')) out[--l] = '\0';
    return out[0] != '\0';
}

void tr_host_get_caller_ip(const tr_host_t *host, const anyhttp_req_t *req, bool is_direct_req,
                           char *out, size_t cap) {
    if (!is_direct_req && !host->cfg.direct_mode) {
        if (extract_xff_last_ip(req, out, cap)) {
            return;
        }
    }
    snprintf(out, cap, "%s", req->peer_ip);
}

bool tr_host_is_local_request(const tr_host_t *host, const anyhttp_req_t *req, bool is_direct_req) {
    if (!host || !req || is_direct_req || host->cfg.direct_mode) return false;
    if (!is_loopback_ip(req->peer_ip)) return false;
    if (anyhttp_header(req, "X-Forwarded-For") != NULL) return false;
    const char *host_hdr = anyhttp_header(req, "Host");
    if (!host_hdr || !host_hdr[0]) return false;
    uint16_t bound_port = host->http ? anyhttp_port(host->http) : host->cfg.port;
    char expected_host[64];
    snprintf(expected_host, sizeof(expected_host), "127.0.0.1:%u", (unsigned)bound_port);
    return strcmp(host_hdr, expected_host) == 0;
}

static bool is_tailnet_ip(const char *ip) {
    if (!ip || !ip[0]) return false;
    struct in_addr v4;
    if (inet_pton(AF_INET, ip, &v4) == 1) {
        uint32_t addr = ntohl(v4.s_addr);
        return (addr & 0xFFC00000u) == 0x64400000u;
    }
    struct in6_addr v6;
    if (inet_pton(AF_INET6, ip, &v6) == 1) {
        return v6.s6_addr[0] == 0xfd && v6.s6_addr[1] == 0x7a &&
               v6.s6_addr[2] == 0x11 && v6.s6_addr[3] == 0x5c &&
               v6.s6_addr[4] == 0xa1 && v6.s6_addr[5] == 0xe0;
    }
    return false;
}

static bool auth_is_rate_limited(tr_host_t *host, const char *ip) {
    uint64_t now = tr_host_now_ms();
    bool limited = false;
    pthread_mutex_lock(&host->mu);
    for (int i = 0; i < TR_MAX_AUTH_TRACK; ++i) {
        if (host->auth_fails[i].ip[0] && strcmp(host->auth_fails[i].ip, ip) == 0) {
            if (now - host->auth_fails[i].window_start_ms > TR_AUTH_WINDOW_MS) {
                host->auth_fails[i].fails = 0;
            } else if (host->auth_fails[i].fails >= TR_AUTH_MAX_FAILS) {
                limited = true;
            }
            break;
        }
    }
    pthread_mutex_unlock(&host->mu);
    return limited;
}

static void auth_record_failure(tr_host_t *host, const char *ip) {
    uint64_t now = tr_host_now_ms();
    pthread_mutex_lock(&host->mu);
    int slot = -1;
    for (int i = 0; i < TR_MAX_AUTH_TRACK; ++i) {
        if (host->auth_fails[i].ip[0] && strcmp(host->auth_fails[i].ip, ip) == 0) {
            slot = i;
            break;
        }
        if (!host->auth_fails[i].ip[0] && slot < 0) slot = i;
    }
    if (slot < 0) slot = 0;
    auth_fail_entry_t *e = &host->auth_fails[slot];
    if (strcmp(e->ip, ip) != 0 || now - e->window_start_ms > TR_AUTH_WINDOW_MS) {
        snprintf(e->ip, sizeof(e->ip), "%s", ip);
        e->fails = 1;
        e->window_start_ms = now;
    } else {
        e->fails++;
    }
    pthread_mutex_unlock(&host->mu);
}

static void auth_clear_failures(tr_host_t *host, const char *ip) {
    pthread_mutex_lock(&host->mu);
    for (int i = 0; i < TR_MAX_AUTH_TRACK; ++i) {
        if (host->auth_fails[i].ip[0] && strcmp(host->auth_fails[i].ip, ip) == 0) {
            host->auth_fails[i].ip[0] = '\0';
            host->auth_fails[i].fails = 0;
            break;
        }
    }
    pthread_mutex_unlock(&host->mu);
}

static bool is_direct_cookie_valid(tr_host_t *host, const anyhttp_req_t *req, uint64_t *auth_gen_out) {
    char cookie[128] = {0};
    if (!anyhttp_cookie(req, "tr_auth", cookie, sizeof(cookie))) return false;
    char token_copy[65] = {0};
    uint64_t gen = 0;
    pthread_mutex_lock(&host->mu);
    snprintf(token_copy, sizeof(token_copy), "%s", host->direct_token);
    gen = host->direct_auth_gen;
    pthread_mutex_unlock(&host->mu);
    if (!anyhttp_const_time_eq(cookie, token_copy)) return false;
    if (auth_gen_out) *auth_gen_out = gen;
    return true;
}

static bool host_is_streaming(const anyhttp_req_t *req, void *userdata) {
    (void)userdata;
    return strcmp(req->method, "POST") == 0 &&
           (strcmp(req->path, "/api/files/upload") == 0 ||
            strcmp(req->path, "/api/recordings/save") == 0);
}

static void resolve_recordings_dir(tr_host_t *host, char *out, size_t cap) {
    if (host && host->wan) {
        tr_wan_status_t ws;
        tr_wan_get_status(host->wan, &ws);
        if (ws.recordings_dir[0]) {
            snprintf(out, cap, "%s", ws.recordings_dir);
            return;
        }
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, cap, "%s/Documents/AnyMoon Recorder", home);
    } else {
        snprintf(out, cap, "/tmp/AnyMoon Recorder");
    }
}

static void ensure_dir_recursive(const char *path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
    (void)mkdir(tmp, 0755);
}

typedef struct {
    FILE *fp;
    size_t bytes;
    bool error;
} rec_stream_ctx_t;

static bool rec_stream_chunk(const uint8_t *data, size_t len, void *userdata) {
    rec_stream_ctx_t *ctx = (rec_stream_ctx_t *)userdata;
    if (!ctx || !ctx->fp || ctx->error) return false;
    if (ctx->bytes + len > 2ULL * 1024ULL * 1024ULL * 1024ULL) {
        ctx->error = true;
        return false;
    }
    if (len > 0 && fwrite(data, 1, len, ctx->fp) != len) {
        ctx->error = true;
        return false;
    }
    ctx->bytes += len;
    return true;
}

static void handle_recordings_save(tr_host_t *host, anyhttp_conn_t *conn, const anyhttp_req_t *req) {
    static const char kCors[] =
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: POST, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Content-Type, X-Filename\r\n"
        "Access-Control-Allow-Private-Network: true\r\n";

    char raw_name[192] = {0};
    if (!anyhttp_query_param(req, "filename", raw_name, sizeof(raw_name)) || !raw_name[0]) {
        const char *hdr = anyhttp_header(req, "X-Filename");
        if (hdr && hdr[0]) snprintf(raw_name, sizeof(raw_name), "%s", hdr);
    }
    if (!raw_name[0]) snprintf(raw_name, sizeof(raw_name), "AnyMoon-Recording.webm");

    char safe_name[160];
    size_t j = 0;
    for (size_t i = 0; raw_name[i] && j + 1 < sizeof(safe_name); ++i) {
        unsigned char c = (unsigned char)raw_name[i];
        if (c == '/' || c == '\\' || c < 0x20 || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            safe_name[j++] = '_';
        } else {
            safe_name[j++] = (char)c;
        }
    }
    safe_name[j] = '\0';
    if (safe_name[0] == '.' || !safe_name[0]) snprintf(safe_name, sizeof(safe_name), "AnyMoon-Recording.webm");

    char dir[PATH_MAX];
    resolve_recordings_dir(host, dir, sizeof(dir));
    ensure_dir_recursive(dir);

    char full_path[PATH_MAX];
    snprintf(full_path, sizeof(full_path), "%s/%s", dir, safe_name);
    FILE *fp = fopen(full_path, "wb");
    if (!fp) {
        const char *err = "{\"ok\":false,\"error\":\"Cannot open output file\"}";
        anyhttp_send_json(conn, 500, err, strlen(err), kCors);
        return;
    }

    rec_stream_ctx_t ctx = { .fp = fp, .bytes = 0, .error = false };
    int rc = anyhttp_stream_body(conn, rec_stream_chunk, &ctx);
    fclose(fp);
    if (rc != 0 || ctx.error) {
        unlink(full_path);
        const char *err = "{\"ok\":false,\"error\":\"Failed writing recording\"}";
        anyhttp_send_json(conn, 500, err, strlen(err), kCors);
        return;
    }

    tr_jb_t jb;
    tr_jb_init(&jb, 384);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_bool(&jb, "ok", true);
    tr_jb_kv_str(&jb, "path", full_path);
    tr_jb_kv_str(&jb, "dir", dir);
    tr_jb_kv_uint(&jb, "bytes", (uint64_t)ctx.bytes);
    tr_jb_obj_end(&jb);
    size_t jlen = 0;
    char *json = tr_jb_take(&jb, &jlen);
    anyhttp_send_json(conn, 200, json, jlen, kCors);
    free(json);
}

static void handle_recordings_open(tr_host_t *host, anyhttp_conn_t *conn) {
    static const char kCors[] =
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: POST, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Content-Type\r\n"
        "Access-Control-Allow-Private-Network: true\r\n";
    char dir[PATH_MAX];
    resolve_recordings_dir(host, dir, sizeof(dir));
    ensure_dir_recursive(dir);
    pid_t pid = fork();
    if (pid == 0) {
        execlp("xdg-open", "xdg-open", dir, (char *)NULL);
        _exit(127);
    }
    const char *ok = "{\"ok\":true}";
    anyhttp_send_json(conn, 200, ok, strlen(ok), kCors);
}

static void handle_wan_control(tr_host_t *host, anyhttp_conn_t *conn, const anyhttp_req_t *req) {
    if (!host->wan) {
        anyhttp_send_error(conn, 503, "WAN client not available.", NULL, false);
        return;
    }
    tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
    bool enabled_val = false;
    const bool *enabled_ptr = NULL;
    const tr_jv_t *en_v = tr_jv_get(body, "enabled");
    if (en_v) {
        enabled_val = tr_jv_bool(en_v, true);
        enabled_ptr = &enabled_val;
    }
    const tr_jv_t *url_v = tr_jv_get(body, "rendezvousUrl");
    const char *url_ptr = url_v ? tr_jv_str(url_v, "") : NULL;
    if (tr_jv_bool(tr_jv_get(body, "resetServer"), false)) {
        url_ptr = "";
    }
    const tr_jv_t *pin_v = tr_jv_get(body, "accessPin");
    const char *pin_ptr = pin_v ? tr_jv_str(pin_v, "") : NULL;
    const tr_jv_t *pm_v = tr_jv_get(body, "pinMode");
    const char *pm_ptr = pm_v ? tr_jv_str(pm_v, "") : NULL;
    const tr_jv_t *dn_v = tr_jv_get(body, "displayName");
    const char *dn_ptr = dn_v ? tr_jv_str(dn_v, "") : NULL;
    const tr_jv_t *rd_v = tr_jv_get(body, "recordingsDir");
    const char *rd_ptr = rd_v ? tr_jv_str(rd_v, "") : NULL;
    bool regen = tr_jv_bool(tr_jv_get(body, "regenerateId"), false);

    tr_wan_update(host->wan, enabled_ptr, url_ptr, pin_ptr, pm_ptr, dn_ptr, rd_ptr, regen);
    tr_json_free(body);

    tr_wan_status_t ws;
    tr_wan_get_status(host->wan, &ws);
    tr_jb_t jb;
    tr_jb_init(&jb, 384);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_bool(&jb, "enabled", ws.enabled);
    tr_jb_kv_str(&jb, "state", ws.state);
    tr_jb_kv_str(&jb, "deviceId", ws.device_id);
    tr_jb_kv_str(&jb, "formattedId", ws.formatted_id);
    tr_jb_kv_str(&jb, "accessPin", ws.access_pin);
    tr_jb_kv_str(&jb, "pinMode", ws.pin_mode);
    tr_jb_kv_bool(&jb, "isCustomServer", ws.is_custom_server);
    tr_jb_kv_str(&jb, "portalUrl", ws.portal_url);
    if (ws.display_name[0]) tr_jb_kv_str(&jb, "displayName", ws.display_name);
    if (ws.recordings_dir[0]) tr_jb_kv_str(&jb, "recordingsDir", ws.recordings_dir);
    if (ws.error[0]) tr_jb_kv_str(&jb, "error", ws.error);
    tr_jb_obj_end(&jb);
    size_t jlen = 0;
    char *json = tr_jb_take(&jb, &jlen);
    anyhttp_send_json(conn, 200, json, jlen, NULL);
    free(json);
}

static void host_on_direct_request(anyhttp_conn_t *conn, const anyhttp_req_t *req, void *userdata);

anyhttp_server_t *tr_host_start_direct_listener(tr_host_t *host, uint16_t port) {
    anyhttp_config_t dcfg;
    memset(&dcfg, 0, sizeof(dcfg));
    dcfg.bind_addr = "0.0.0.0";
    dcfg.port = port;
    dcfg.on_request = host_on_direct_request;
    dcfg.is_streaming = host_is_streaming;
    dcfg.userdata = host;
    anyhttp_server_t *srv = anyhttp_create(&dcfg);
    if (srv && anyhttp_start(srv) == 0) {
        return srv;
    }
    if (srv) anyhttp_destroy(srv);
    return NULL;
}

static void handle_direct_control(tr_host_t *host, anyhttp_conn_t *conn, const anyhttp_req_t *req) {
    tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
    const tr_jv_t *en_val = tr_jv_get(body, "enabled");
    const tr_jv_t *port_val = tr_jv_get(body, "port");
    bool want_rotate = tr_jv_bool(tr_jv_get(body, "rotate"), false) ||
                       tr_jv_bool(tr_jv_get(body, "rotateToken"), false);
    bool has_enabled = (en_val != NULL);
    bool want_enabled = has_enabled ? tr_jv_bool(en_val, false) : false;
    bool has_port = (port_val != NULL);
    uint16_t main_port = host->http ? anyhttp_port(host->http) : host->cfg.port;
    uint16_t parsed_port = 0;
    bool port_ok = !has_port || tr_settings_parse_direct_port_jv(port_val, main_port, &parsed_port);
    tr_json_free(body);

    if (!port_ok) {
        anyhttp_send_error(conn, 400,
                            "Port must be between 1024 and 65535 (excluding 7443 and 17581).",
                            NULL, false);
        return;
    }

    pthread_mutex_lock(&host->direct_ctrl_mu);

    pthread_mutex_lock(&host->mu);
    bool direct_mode = host->cfg.direct_mode;
    bool was_enabled = (host->direct_http != NULL);
    uint16_t prev_port = host->direct_port ? host->direct_port : TR_DIRECT_DEFAULT_PORT;
    char cand_tok[65];
    snprintf(cand_tok, sizeof(cand_tok), "%s", host->direct_token);
    pthread_mutex_unlock(&host->mu);

    if (want_rotate) {
        tr_host_generate_random_hex(cand_tok, 16);
    }

    uint16_t target_port = has_port ? parsed_port : prev_port;
    bool port_changed = has_port && (target_port != prev_port);
    bool next_enabled = direct_mode ? true : (has_enabled ? want_enabled : was_enabled);
    bool need_start = !direct_mode && next_enabled && (!was_enabled || port_changed);

    anyhttp_server_t *new_srv = NULL;
    if (need_start) {
        new_srv = tr_host_start_direct_listener(host, target_port);
        if (!new_srv) {
            pthread_mutex_lock(&host->mu);
            snprintf(host->direct_error, sizeof(host->direct_error),
                     "Failed to bind Direct Network port %u.", (unsigned)target_port);
            pthread_mutex_unlock(&host->mu);
            pthread_mutex_unlock(&host->direct_ctrl_mu);
            char emsg[128];
            snprintf(emsg, sizeof(emsg), "Failed to bind Direct Network port %u.", (unsigned)target_port);
            anyhttp_send_error(conn, 500, emsg, NULL, false);
            return;
        }
        target_port = anyhttp_port(new_srv);
    }

    if (!direct_mode) {
        tr_direct_settings_t ds;
        memset(&ds, 0, sizeof(ds));
        ds.enabled = next_enabled;
        ds.port = target_port;
        snprintf(ds.token, sizeof(ds.token), "%s", cand_tok);
        if (!tr_settings_save_direct(&ds)) {
            if (new_srv) {
                anyhttp_stop(new_srv);
                anyhttp_destroy(new_srv);
            }
            pthread_mutex_unlock(&host->direct_ctrl_mu);
            anyhttp_send_error(conn, 500, "Failed to persist Direct Network settings.", NULL, false);
            return;
        }
    }

    anyhttp_server_t *to_stop = NULL;
    tr_session_t *to_close[TR_MAX_SESSIONS];
    int close_count = 0;
    bool need_wake = false;

    pthread_mutex_lock(&host->mu);
    snprintf(host->direct_token, sizeof(host->direct_token), "%s", cand_tok);
    if (!direct_mode) {
        if (new_srv) {
            to_stop = host->direct_http;
            host->direct_http = new_srv;
        } else if (!next_enabled && host->direct_http) {
            to_stop = host->direct_http;
            host->direct_http = NULL;
        }
        host->direct_port = target_port;
        host->direct_want_enabled = next_enabled;
        host->direct_error[0] = '\0';
    }
    if (want_rotate || port_changed || (has_enabled && !want_enabled)) {
        host->direct_auth_gen++;
        for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
            tr_session_t *s = host->sessions[i];
            if (s && s->direct) {
                tr_host_detach_session_locked(host, s);
                to_close[close_count++] = s;
            }
        }
        if (close_count > 0) {
            tr_host_refresh_idle_inhibit_locked(host);
            need_wake = tr_host_update_idle_state_locked(host);
        }
    }
    bool enabled = direct_mode || (host->direct_http != NULL);
    uint16_t port = direct_mode
                        ? (host->http ? anyhttp_port(host->http) : host->cfg.port)
                        : (host->direct_port ? host->direct_port : TR_DIRECT_DEFAULT_PORT);
    pthread_mutex_unlock(&host->mu);

    pthread_mutex_unlock(&host->direct_ctrl_mu);

    for (int i = 0; i < close_count; ++i) {
        tr_host_teardown_session_resources(to_close[i]);
    }
    if (need_wake) tr_host_wake_reaper(host);
    if (to_stop) {
        anyhttp_stop(to_stop);
        anyhttp_destroy(to_stop);
    }

    tr_jb_t jb;
    tr_jb_init(&jb, 192);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_bool(&jb, "enabled", enabled);
    tr_jb_kv_uint(&jb, "port", port);
    tr_jb_kv_str(&jb, "token", cand_tok);
    tr_jb_obj_end(&jb);
    size_t jlen = 0;
    char *json = tr_jb_take(&jb, &jlen);
    anyhttp_send_json(conn, 200, json, jlen, NULL);
    free(json);
}

static void host_handle_request(tr_host_t *host, anyhttp_conn_t *conn,
                                const anyhttp_req_t *req, bool is_direct_req) {
    /* Reject public Tailscale Funnel requests */
    if (anyhttp_header(req, "Tailscale-Funnel-Request") != NULL) {
        anyhttp_send_error(conn, 403, "Private connection required.", NULL, false);
        return;
    }

    const char *host_hdr = anyhttp_header(req, "Host");
    if (!host_hdr || !host_hdr[0]) {
        anyhttp_send_error(conn, 403, "Host header required.", NULL, false);
        return;
    }

    bool local = tr_host_is_local_request(host, req, is_direct_req);

    /* Allow loopback browser CORS for local recording/screenshot saves */
    if (!is_direct_req && is_loopback_ip(req->peer_ip) &&
        anyhttp_header(req, "X-Forwarded-For") == NULL &&
        (strcmp(req->path, "/api/recordings/save") == 0 ||
         strcmp(req->path, "/api/recordings/open") == 0)) {
        if (strcmp(req->method, "OPTIONS") == 0) {
            static const char kPreflight[] =
                "Access-Control-Allow-Origin: *\r\n"
                "Access-Control-Allow-Methods: POST, OPTIONS\r\n"
                "Access-Control-Allow-Headers: Content-Type, X-Filename\r\n"
                "Access-Control-Allow-Private-Network: true\r\n"
                "Access-Control-Max-Age: 86400\r\n";
            anyhttp_send_bytes(conn, 204, "text/plain", "", 0, kPreflight);
            return;
        }
        if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/recordings/save") == 0) {
            handle_recordings_save(host, conn, req);
            return;
        }
        if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/recordings/open") == 0) {
            handle_recordings_open(host, conn);
            return;
        }
    }

    char expected_origin[320];
    expected_origin[0] = '\0';

    if (is_direct_req) {
        snprintf(expected_origin, sizeof(expected_origin), "http://%s", host_hdr);
    } else if (local) {
        uint16_t bound_port = host->http ? anyhttp_port(host->http) : host->cfg.port;
        snprintf(expected_origin, sizeof(expected_origin), "http://127.0.0.1:%u",
                 (unsigned)bound_port);
    } else {
        char caller_ip[64] = {0};
        if (!is_loopback_ip(req->peer_ip) || !extract_xff_last_ip(req, caller_ip, sizeof(caller_ip))) {
            anyhttp_send_error(conn, 403, "Private connection required.", NULL, false);
            return;
        }
        bool allowed = false;
        pthread_mutex_lock(&host->mu);
        if (strncmp(host->ts.url, "https://", 8) == 0 && host->ts.url[8] != '\0') {
            const char *ts_authority = host->ts.url + 8;
            if (strcmp(host_hdr, ts_authority) == 0 && is_tailnet_ip(caller_ip)) {
                snprintf(expected_origin, sizeof(expected_origin), "%s", host->ts.url);
                allowed = true;
            }
        }
        pthread_mutex_unlock(&host->mu);
        if (!allowed) {
            anyhttp_send_error(conn, 403, "Unknown host.", NULL, false);
            return;
        }
    }

    /* Enforce Origin match on state-changing API requests */
    if (strcmp(req->method, "POST") == 0 || strcmp(req->method, "DELETE") == 0 ||
        strcmp(req->method, "PUT") == 0 || strcmp(req->method, "PATCH") == 0) {
        const char *origin = anyhttp_header(req, "Origin");
        if (!anyhttp_origin_matches(origin, expected_origin)) {
            anyhttp_send_error(conn, 403, "Open this action from AnyMoon.", NULL, false);
            return;
        }
    }

    /* Direct Network authentication */
    uint64_t direct_auth_gen = 0;
    if (is_direct_req) {
        char qtok[128] = {0};
        if (strcmp(req->method, "GET") == 0 && strncmp(req->path, "/api/", 5) != 0 &&
            anyhttp_query_param(req, "token", qtok, sizeof(qtok)) && qtok[0]) {
            if (auth_is_rate_limited(host, req->peer_ip)) {
                anyhttp_send_error(conn, 429, "Too many failed attempts. Try again in a minute.", NULL, true);
                return;
            }
            char cur_tok[65] = {0};
            pthread_mutex_lock(&host->mu);
            snprintf(cur_tok, sizeof(cur_tok), "%s", host->direct_token);
            pthread_mutex_unlock(&host->mu);
            if (anyhttp_const_time_eq(qtok, cur_tok)) {
                auth_clear_failures(host, req->peer_ip);
                char cookie_hdr[256];
                snprintf(cookie_hdr, sizeof(cookie_hdr),
                         "Cache-Control: no-store\r\n"
                         "Referrer-Policy: no-referrer\r\n"
                         "Set-Cookie: tr_auth=%s; HttpOnly; SameSite=Strict; Path=/\r\n",
                         cur_tok);
                tr_host_handle_index_html(host, conn, req, is_direct_req, true, cookie_hdr);
                return;
            }
            auth_record_failure(host, req->peer_ip);
        }

        if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/auth") == 0) {
            if (auth_is_rate_limited(host, req->peer_ip)) {
                anyhttp_send_error(conn, 429, "Too many failed attempts. Try again in a minute.", NULL, true);
                return;
            }
            tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
            const char *tok = tr_jv_str(tr_jv_get(body, "token"), "");
            char cur_tok[65] = {0};
            pthread_mutex_lock(&host->mu);
            snprintf(cur_tok, sizeof(cur_tok), "%s", host->direct_token);
            pthread_mutex_unlock(&host->mu);
            bool valid = anyhttp_const_time_eq(tok, cur_tok);
            tr_json_free(body);
            if (!valid) {
                auth_record_failure(host, req->peer_ip);
                anyhttp_send_error(conn, 401, "Invalid access token.", NULL, true);
                return;
            }
            auth_clear_failures(host, req->peer_ip);
            char cookie_hdr[256];
            snprintf(cookie_hdr, sizeof(cookie_hdr),
                     "Set-Cookie: tr_auth=%s; HttpOnly; SameSite=Strict; Path=/\r\n",
                     cur_tok);
            anyhttp_send_json(conn, 200, "{}", 2, cookie_hdr);
            return;
        }

        if (strncmp(req->path, "/api/", 5) == 0 && !is_direct_cookie_valid(host, req, &direct_auth_gen)) {
            anyhttp_send_error(conn, 401, "Authentication required.", NULL, true);
            return;
        }
    }

    /* API Routes */
    if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/device") == 0) {
        tr_host_handle_device(host, conn, req, is_direct_req);
        return;
    }

    if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/status") == 0) {
        tr_host_handle_status(host, conn, req, is_direct_req);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/wake") == 0) {
        tr_host_handle_wake(host, conn, req, is_direct_req, local);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/direct") == 0) {
        if (!local || is_direct_req) {
            anyhttp_send_error(conn, 403, "Local access required.", NULL, false);
            return;
        }
        handle_direct_control(host, conn, req);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/wan") == 0) {
        if (!local || is_direct_req) {
            anyhttp_send_error(conn, 403, "Local access required.", NULL, false);
            return;
        }
        handle_wan_control(host, conn, req);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/quit") == 0) {
        if (!local || is_direct_req) {
            anyhttp_send_error(conn, 403, "Local access required.", NULL, false);
            return;
        }
        atomic_store(&host->quit_requested, true);
        const char *ok = "{\"ok\":true}";
        anyhttp_send_json(conn, 200, ok, strlen(ok), NULL);
        return;
    }

    if ((strcmp(req->method, "GET") == 0 || strcmp(req->method, "POST") == 0) &&
        strcmp(req->path, "/api/control-state") == 0) {
        tr_host_handle_control_state(host, conn, req, is_direct_req);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/offer") == 0) {
        tr_host_handle_offer(host, conn, req, is_direct_req, direct_auth_gen);
        return;
    }

    if (strncmp(req->path, "/api/sessions/", 14) == 0) {
        tr_host_handle_session_routes(host, conn, req, is_direct_req);
        return;
    }

    if (strcmp(req->path, "/api/displays") == 0 || strncmp(req->path, "/api/displays/", 14) == 0) {
        tr_host_handle_displays(host, conn, req);
        return;
    }

    if (strcmp(req->path, "/api/drop-target") == 0) {
        tr_host_handle_drop_target(host, conn, req);
        return;
    }

    if (strcmp(req->path, "/api/clipboard") == 0) {
        tr_host_handle_clipboard(host, conn, req);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/files/upload") == 0) {
        tr_host_handle_upload(host, conn, req);
        return;
    }

    if (strcmp(req->method, "GET") == 0 && strcmp(req->path, "/api/files/download") == 0) {
        tr_host_handle_download(host, conn, req);
        return;
    }

    if (strncmp(req->path, "/api/", 5) == 0) {
        anyhttp_send_error(conn, 404, "Endpoint not implemented", NULL, false);
        return;
    }

    /* SPA entry points & static web/ assets */
    if (strcmp(req->path, "/") == 0 || strcmp(req->path, "/index.html") == 0 ||
        strncmp(req->path, "/display/", 9) == 0) {
        bool allow_inline = !is_direct_req || is_direct_cookie_valid(host, req, NULL);
        tr_host_handle_index_html(host, conn, req, is_direct_req, allow_inline, NULL);
        return;
    }

    anyhttp_serve_static(conn, host->web_dir, req->path);
}

static void host_on_request(anyhttp_conn_t *conn, const anyhttp_req_t *req, void *userdata) {
    tr_host_t *host = (tr_host_t *)userdata;
    host_handle_request(host, conn, req, host->cfg.direct_mode);
}

static void host_on_direct_request(anyhttp_conn_t *conn, const anyhttp_req_t *req, void *userdata) {
    tr_host_t *host = (tr_host_t *)userdata;
    host_handle_request(host, conn, req, true);
}

int tr_host_start_http(tr_host_t *host) {
    anyhttp_config_t hcfg;
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.bind_addr = host->cfg.direct_mode ? "0.0.0.0" : "127.0.0.1";
    hcfg.port = host->cfg.port;
    hcfg.on_request = host_on_request;
    hcfg.is_streaming = host_is_streaming;
    hcfg.userdata = host;

    host->http = anyhttp_create(&hcfg);
    if (!host->http || anyhttp_start(host->http) != 0) {
        return -1;
    }
    return 0;
}
