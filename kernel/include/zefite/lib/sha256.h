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

static inline void sha256_feed_u8(sha256_ctx_t* ctx, uint8_t v) {
    sha256_update(ctx, &v, 1U);
}

static inline void sha256_feed_u16_le(sha256_ctx_t* ctx, uint16_t v) {
    uint8_t le[2] = {
        (uint8_t)(v & 0xFFU),
        (uint8_t)((v >> 8) & 0xFFU)
    };
    sha256_update(ctx, le, sizeof(le));
}

static inline void sha256_feed_u32_le(sha256_ctx_t* ctx, uint32_t v) {
    uint8_t le[4] = {
        (uint8_t)(v & 0xFFU),
        (uint8_t)((v >> 8) & 0xFFU),
        (uint8_t)((v >> 16) & 0xFFU),
        (uint8_t)((v >> 24) & 0xFFU)
    };
    sha256_update(ctx, le, sizeof(le));
}

static inline void sha256_feed_u64_le(sha256_ctx_t* ctx, uint64_t v) {
    uint8_t le[8];
    for (int i = 0; i < 8; i++) {
        le[i] = (uint8_t)((v >> (i * 8)) & 0xFFULL);
    }
    sha256_update(ctx, le, sizeof(le));
}

static inline void sha256_feed_str_le(sha256_ctx_t* ctx, const char* s, size_t max_buf) {
    size_t len = 0U;
    if (!s || max_buf == 0U) {
        sha256_feed_u32_le(ctx, 0U);
        return;
    }
    while (len < max_buf && s[len] != '\0') {
        len++;
    }
    sha256_feed_u32_le(ctx, (uint32_t)len);
    if (len > 0U) {
        sha256_update(ctx, s, len);
    }
}

#endif /* ZEFITE_LIB_SHA256_H */
