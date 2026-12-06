#ifndef ZEFITE_LIB_SHA512_H
#define ZEFITE_LIB_SHA512_H

#include "zefite/types.h"

#define SHA512_DIGEST_SIZE     64
#define SHA512_BLOCK_SIZE      128
#define SHA512_HEX_STRING_SIZE 129

typedef struct sha512_ctx {
    uint64_t state[8];
    uint64_t bitlen_lo;
    uint64_t bitlen_hi;
    uint8_t  buffer[SHA512_BLOCK_SIZE];
    size_t   buflen;
} sha512_ctx_t;

void sha512_init(sha512_ctx_t *ctx);
void sha512_update(sha512_ctx_t *ctx, const void *data, size_t len);
void sha512_final(sha512_ctx_t *ctx, uint8_t hash[SHA512_DIGEST_SIZE]);
void sha512_hash(const void *data, size_t len, uint8_t hash[SHA512_DIGEST_SIZE]);
void sha512_to_hex(const uint8_t hash[SHA512_DIGEST_SIZE], char hex_out[SHA512_HEX_STRING_SIZE]);

#endif /* ZEFITE_LIB_SHA512_H */
