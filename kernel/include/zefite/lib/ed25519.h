#ifndef ZEFITE_LIB_ED25519_H
#define ZEFITE_LIB_ED25519_H

#include "zefite/types.h"
#include "zefite/lib/sha256.h"
#include "zefite/lib/sha512.h"

#define ED25519_SEED_SIZE       32
#define ED25519_PUBLIC_KEY_SIZE 32
#define ED25519_SIGNATURE_SIZE  64

/* Constant-time byte comparison (returns true if equal) */
bool crypto_ct_equal(const uint8_t *a, const uint8_t *b, size_t len);

/* RFC 2104 HMAC-SHA-256 */
void hmac_sha256(const uint8_t *key,
                 size_t key_len,
                 const void *data,
                 size_t data_len,
                 uint8_t out_mac[SHA256_DIGEST_SIZE]);

/* RFC 8032 Ed25519 Key Derivation, Signing, and Verification */
void ed25519_public_key(const uint8_t seed[ED25519_SEED_SIZE],
                        uint8_t out_pk[ED25519_PUBLIC_KEY_SIZE]);

void ed25519_sign(const uint8_t *msg,
                  size_t msg_len,
                  const uint8_t seed[ED25519_SEED_SIZE],
                  const uint8_t pk[ED25519_PUBLIC_KEY_SIZE],
                  uint8_t out_sig[ED25519_SIGNATURE_SIZE]);

bool ed25519_verify(const uint8_t sig[ED25519_SIGNATURE_SIZE],
                    const uint8_t *msg,
                    size_t msg_len,
                    const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]);

#endif /* ZEFITE_LIB_ED25519_H */
