#ifndef MOONRTC_APPLE_SHA1_ALT_H
#define MOONRTC_APPLE_SHA1_ALT_H

#include <CommonCrypto/CommonDigest.h>

typedef struct mbedtls_sha1_context {
    CC_SHA1_CTX cc;
} mbedtls_sha1_context;

#endif /* MOONRTC_APPLE_SHA1_ALT_H */
