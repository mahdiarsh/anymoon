#ifndef TAIL_RENDEZVOUS_H
#define TAIL_RENDEZVOUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TAIL_RV_MAX_ID_LEN       16
#define TAIL_RV_MAX_URL_LEN      256
#define TAIL_RV_MAX_PIN_LEN      64
#define TAIL_RV_MAX_SECRET_LEN   65
#define TAIL_RV_MAX_STUN_SERVERS 4
#define TAIL_RV_MAX_SESSION_ID   64

typedef enum {
    TAIL_RV_STATE_DISCONNECTED = 0,
    TAIL_RV_STATE_CONNECTING   = 1,
    TAIL_RV_STATE_CONNECTED    = 2,
    TAIL_RV_STATE_ERROR        = 3
} tail_rv_state_t;

typedef struct {
    char host[128];
    uint16_t port;
} tail_rv_stun_server_t;

typedef struct {
    char rendezvous_url[TAIL_RV_MAX_URL_LEN];   /* e.g. wss://signal.example.com/ws */
    char device_id[TAIL_RV_MAX_ID_LEN];         /* 9 digits (empty = allocate new) */
    char device_secret_commit[TAIL_RV_MAX_SECRET_LEN]; /* 64-hex SHA-256(deviceSecret) */
    char access_pin[TAIL_RV_MAX_PIN_LEN];       /* optional PIN for viewer auth */
    char host_name[64];
    char platform[24];
    char version[24];
} tail_rv_config_t;

typedef struct {
    void *user_data;
    /* Platform-provided transport callback: send a UTF-8 WebSocket text frame */
    int (*ws_send_text)(void *user_data, const char *json, size_t len);
    /* Platform-provided HMAC-SHA256 hex (64 lower hex chars + NUL) */
    int (*hmac_sha256_hex)(const char *key, const char *msg, char out_hex[65]);
    /* Protocol events delivered to Host */
    void (*on_state_changed)(void *user_data, tail_rv_state_t state, const char *error_msg);
    void (*on_registered)(void *user_data, const char *device_id, const char *formatted_id);
    void (*on_incoming_connection)(void *user_data, const char *session_id, const char *viewer_platform);
    void (*on_auth_response)(void *user_data, const char *session_id, const char *hmac_hex);
    void (*on_sdp_offer)(void *user_data, const char *session_id, const char *sdp,
                         const char *display_id, int fps, int max_bitrate_mbps, int show_cursor);
    void (*on_ice_candidate)(void *user_data, const char *session_id, const char *candidate,
                             const char *sdp_mid, int sdp_mline_index);
    void (*on_peer_disconnected)(void *user_data, const char *session_id, const char *reason);
    /* Optional Reverse WSS Tunnel fallback callbacks (when strict firewall blocks UDP). */
    void (*on_tunnel_start)(void *user_data, const char *session_id, const char *display_id, int fps);
    void (*on_tunnel_stop)(void *user_data, const char *session_id);
    void (*on_tunnel_input)(void *user_data, const char *session_id, const char *raw_json, size_t len);
} tail_rv_callbacks_t;

typedef struct {
    tail_rv_config_t config;
    tail_rv_callbacks_t cb;
    tail_rv_state_t state;
    char formatted_id[TAIL_RV_MAX_ID_LEN];
    char last_error[160];
    char server_nonce[65];
    uint32_t heartbeat_interval_ms;
    tail_rv_stun_server_t stun_servers[TAIL_RV_MAX_STUN_SERVERS];
    size_t stun_server_count;
} tail_rv_client_t;

/* Initializes a Rendezvous client state machine. */
void tail_rv_init(tail_rv_client_t *c, const tail_rv_config_t *cfg, const tail_rv_callbacks_t *cb);

/* Normalizes a 9-digit Device ID (strips spaces/hyphens). Returns true if valid 9 digits. */
bool tail_rv_normalize_id(const char *raw, char out_9[10]);

/* Formats a 9-digit Device ID as "XXX-XXX-XXX". Returns true on success. */
bool tail_rv_format_id(const char *raw, char out_fmt[12]);

/* Parses a "stun:host:port" URL into host and port (defaults to 3478). Returns true on success. */
bool tail_rv_parse_stun_url(const char *url, char *out_host, size_t host_cap, uint16_t *out_port);

/* Feeds an incoming UTF-8 JSON text frame received from the platform WSS transport. */
int tail_rv_handle_text_frame(tail_rv_client_t *c, const char *json, size_t len);

/* Sends a `register` message (with optional regenerate=true to request a new Device ID). */
int tail_rv_send_register(tail_rv_client_t *c, bool regenerate);

/* Sends a `heartbeat` message with current NAT status ("srflx" / "host" / "unknown"). */
int tail_rv_send_heartbeat(tail_rv_client_t *c, const char *nat_status, int active_sessions);

/* Sends `auth_challenge` to a newly connecting Viewer. */
int tail_rv_send_auth_challenge(tail_rv_client_t *c, const char *session_id,
                                const char *challenge_hex, bool pin_required);

/* Sends `auth_result` (displays_json may be NULL or a JSON array string "[...]"). */
int tail_rv_send_auth_result(tail_rv_client_t *c, const char *session_id,
                             bool ok, const char *err_code, const char *err_msg,
                             const char *displays_json);

/* Sends `sdp_answer` back to the Viewer (srflx_str may be NULL or "ip:port"). */
int tail_rv_send_sdp_answer(tail_rv_client_t *c, const char *session_id,
                            const char *sdp, const char *srflx_str);

/* Sends a trickled `ice_candidate` to the Viewer. */
int tail_rv_send_ice_candidate(tail_rv_client_t *c, const char *session_id,
                               const char *candidate, const char *sdp_mid, int mline_idx);

/* Sends `peer_disconnected`. */
int tail_rv_send_peer_disconnected(tail_rv_client_t *c, const char *session_id, const char *reason);

/* Constant-time verification of Viewer's PIN HMAC-SHA256 response. */
bool tail_rv_verify_pin_hmac(const tail_rv_client_t *c, const char *session_id,
                             const char *challenge_hex, const char *viewer_hmac_hex);

#ifdef __cplusplus
}
#endif

#endif /* TAIL_RENDEZVOUS_H */
