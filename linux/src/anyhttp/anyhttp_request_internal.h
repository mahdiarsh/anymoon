#pragma once

#include "anyhttp_internal.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define ANYHTTP_MAX_HEADER_BYTES  (64 * 1024)
#define ANYHTTP_MAX_BODY_BYTES    (4 * 1024 * 1024)
#define ANYHTTP_MAX_CONNS         64
#define ANYHTTP_KEEPALIVE_IDLE_MS 15000
#define ANYHTTP_INITIAL_IDLE_MS   30000
#define ANYHTTP_RECV_TIMEOUT_MS   30000
#define ANYHTTP_POLL_SLICE_MS     100

typedef enum {
    PARSE_OK = 0,
    PARSE_EOF = 1,
    PARSE_BAD_REQUEST = 2,
    PARSE_HEADER_TOO_LARGE = 3,
} parse_status_t;


ssize_t anyhttp_recv_interruptible(anyhttp_conn_t *conn, void *buf, size_t len, int timeout_ms);
void anyhttp_free_req(anyhttp_req_t *req);
parse_status_t anyhttp_parse_request_head(anyhttp_conn_t *conn, anyhttp_req_t *req);
