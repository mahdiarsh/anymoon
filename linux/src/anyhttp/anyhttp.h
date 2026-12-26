#ifndef ANYHTTP_H
#define ANYHTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ANYHTTP_MAX_HEADERS 64

typedef struct {
    char *name;
    char *value;
} anyhttp_header_t;

typedef struct {
    char method[16];
    char raw_target[2048];
    char path[1024];
    char query[1024];
    char peer_ip[64];
    anyhttp_header_t headers[ANYHTTP_MAX_HEADERS];
    size_t header_count;
    int64_t content_length;
    bool chunked;
    char *body;
    size_t body_len;
} anyhttp_req_t;

typedef struct anyhttp_conn anyhttp_conn_t;
typedef struct anyhttp_server anyhttp_server_t;

typedef bool (*anyhttp_body_chunk_cb)(const uint8_t *data, size_t len, void *userdata);
typedef void (*anyhttp_handler_cb)(anyhttp_conn_t *conn, const anyhttp_req_t *req, void *userdata);
typedef bool (*anyhttp_is_streaming_cb)(const anyhttp_req_t *req, void *userdata);

typedef struct {
    const char *bind_addr;
    uint16_t port;
    anyhttp_handler_cb on_request;
    anyhttp_is_streaming_cb is_streaming;
    void *userdata;
} anyhttp_config_t;

anyhttp_server_t *anyhttp_create(const anyhttp_config_t *cfg);
int anyhttp_start(anyhttp_server_t *srv);
void anyhttp_stop(anyhttp_server_t *srv);
void anyhttp_destroy(anyhttp_server_t *srv);
uint16_t anyhttp_port(const anyhttp_server_t *srv);

const char *anyhttp_header(const anyhttp_req_t *req, const char *name);
bool anyhttp_query_param(const anyhttp_req_t *req, const char *key, char *out, size_t out_cap);
bool anyhttp_cookie(const anyhttp_req_t *req, const char *name, char *out, size_t out_cap);
bool anyhttp_percent_decode(const char *src, char *dst, size_t dst_cap);

int anyhttp_stream_body(anyhttp_conn_t *conn, anyhttp_body_chunk_cb cb, void *userdata);

int anyhttp_send_bytes(anyhttp_conn_t *conn, int status, const char *content_type,
                        const void *data, size_t len, const char *extra_headers);
int anyhttp_send_json(anyhttp_conn_t *conn, int status, const char *json, size_t len,
                       const char *extra_headers);
int anyhttp_send_error(anyhttp_conn_t *conn, int status, const char *message,
                        const char *code, bool auth_required);
int anyhttp_send_file(anyhttp_conn_t *conn, const char *filepath, const char *content_type,
                       const char *extra_headers);
int anyhttp_serve_static(anyhttp_conn_t *conn, const char *web_dir, const char *req_path);

bool anyhttp_const_time_eq(const char *a, const char *b);
bool anyhttp_origin_matches(const char *origin_hdr, const char *expected_origin);
const char *anyhttp_mime_for_path(const char *path);

void anyhttp_pacer_session_started(void);
void anyhttp_pacer_session_ended(void);
void anyhttp_pacer_note_congestion(void);
void anyhttp_pacer_pace(anyhttp_conn_t *conn, size_t bytes, bool check_rdhup);
uint64_t anyhttp_pacer_current_cap_bps(void);

#ifdef __cplusplus
}
#endif

#endif
