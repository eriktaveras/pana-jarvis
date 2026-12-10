/* Pana: el mbedtls precompilado de arduino-esp32 no trae ChaCha20-Poly1305, así que el Noise de
 * Tailscale usa la implementación de referencia que ya viene con wireguard-lwip (misma AEAD, RFC 7539).
 * Su nonce es 4 ceros + contador de 64 bits little-endian; Tailscale lo quiere big-endian: se le da la vuelta. */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "crypto/refc/chacha20poly1305.h"

int ml_aead_seal(const uint8_t *key, uint64_t nonce_be, const uint8_t *ad, size_t ad_len,
                 const uint8_t *pt, size_t pt_len, uint8_t *ct) {
    chacha20poly1305_encrypt(ct, pt, pt_len, ad, ad_len, __builtin_bswap64(nonce_be), key);
    return 0;
}

int ml_aead_open(const uint8_t *key, uint64_t nonce_be, const uint8_t *ad, size_t ad_len,
                 const uint8_t *ct, size_t ct_len, uint8_t *pt) {
    return chacha20poly1305_decrypt(pt, ct, ct_len, ad, ad_len, __builtin_bswap64(nonce_be), key) ? 0 : -1;
}
