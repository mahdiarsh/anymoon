#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tr_host tr_host_t;
typedef struct tr_wan_client tr_wan_client_t;

typedef struct {
    bool enabled;
    char state[24];          /* "connected" | "connecting" | "disconnected" | "error" */
    char rendezvous_url[256]; /* empty when using built-in default server */
    bool is_custom_server;
    char portal_url[256];
    char device_id[16];      /* 9 digits */
    char formatted_id[16];   /* XXX-XXX-XXX */
    char access_pin[32];
    char pin_mode[16];       /* "keep" | "custom" | "rotate" */
    char display_name[64];
    char recordings_dir[256];
    char srflx[64];
    char error[160];
} tr_wan_status_t;

tr_wan_client_t *tr_wan_create(tr_host_t *host);
void tr_wan_destroy(tr_wan_client_t *w);

void tr_wan_start(tr_wan_client_t *w);
void tr_wan_stop(tr_wan_client_t *w);

void tr_wan_get_status(tr_wan_client_t *w, tr_wan_status_t *out);

bool tr_wan_update(tr_wan_client_t *w,
                   const bool *enabled,
                   const char *rendezvous_url,
                   const char *access_pin,
                   const char *pin_mode,
                   const char *display_name,
                   const char *recordings_dir,
                   bool regenerate_id);

#ifdef __cplusplus
}
#endif
