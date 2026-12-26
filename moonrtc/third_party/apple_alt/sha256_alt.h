#ifndef MOONRTC_APPLE_SHA256_ALT_H
#define MOONRTC_APPLE_SHA256_ALT_H

#include <CommonCrypto/CommonDigest.h>

typedef struct mbedtls_sha256_context {
    CC_SHA256_CTX cc;
} mbedtls_sha256_context;

#endif /* MOONRTC_APPLE_SHA256_ALT_H */
