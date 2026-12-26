#ifndef MOONRTC_APPLE_AES_ALT_H
#define MOONRTC_APPLE_AES_ALT_H

#include <CommonCrypto/CommonCryptor.h>

typedef struct mbedtls_aes_context {
    CCCryptorRef enc;
} mbedtls_aes_context;

#endif /* MOONRTC_APPLE_AES_ALT_H */
