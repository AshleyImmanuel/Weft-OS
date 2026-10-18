#ifndef ZEFITE_LIB_SHA256_H
#define ZEFITE_LIB_SHA256_H

#include <stdint.h>
#include <stddef.h>

#define SHA256_DIGEST_SIZE      32
#define SHA256_HEX_STRING_SIZE  65

typedef struct sha256_ctx {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buffer[64];
    size_t   buflen;
} sha256_ctx_t;

void sha256_init(sha256_ctx_t* ctx);
void sha256_update(sha256_ctx_t* ctx, const void* data, size_t len);
void sha256_final(sha256_ctx_t* ctx, uint8_t hash[SHA256_DIGEST_SIZE]);
void sha256_hash(const void* data, size_t len, uint8_t hash[SHA256_DIGEST_SIZE]);
void sha256_to_hex(const uint8_t hash[SHA256_DIGEST_SIZE], char hex_out[SHA256_HEX_STRING_SIZE]);

#endif /* ZEFITE_LIB_SHA256_H */
