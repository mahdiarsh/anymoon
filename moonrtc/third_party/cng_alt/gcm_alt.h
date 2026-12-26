#ifndef MOONRTC_CNG_GCM_ALT_H
#define MOONRTC_CNG_GCM_ALT_H

typedef struct mbedtls_gcm_context {
    void *key; /* BCRYPT_KEY_HANDLE */
} mbedtls_gcm_context;

#endif /* MOONRTC_CNG_GCM_ALT_H */
