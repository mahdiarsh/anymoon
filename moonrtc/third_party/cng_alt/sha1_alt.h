#ifndef MOONRTC_CNG_SHA1_ALT_H
#define MOONRTC_CNG_SHA1_ALT_H

typedef struct mbedtls_sha1_context {
    void *hash; /* BCRYPT_HASH_HANDLE */
    unsigned char reusable_ready;
} mbedtls_sha1_context;

#endif /* MOONRTC_CNG_SHA1_ALT_H */
