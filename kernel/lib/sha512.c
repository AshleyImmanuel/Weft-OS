#include "zefite/lib/sha512.h"
#include "zefite/kstring.h"

#define ROTR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))
#define CH64(x, y, z) (((x) & (y)) ^ (~(x) & (z)))
#define MAJ64(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define BIG_SIGMA0(x) (ROTR64(x, 28) ^ ROTR64(x, 34) ^ ROTR64(x, 39))
#define BIG_SIGMA1(x) (ROTR64(x, 14) ^ ROTR64(x, 18) ^ ROTR64(x, 41))
#define SMALL_SIGMA0(x) (ROTR64(x, 1) ^ ROTR64(x, 8) ^ ((x) >> 7))
#define SMALL_SIGMA1(x) (ROTR64(x, 19) ^ ROTR64(x, 61) ^ ((x) >> 6))

/* FIPS 180-4 Section 4.2.3 SHA-512 round constants */
static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

static void sha512_transform(sha512_ctx_t *ctx, const uint8_t block[SHA512_BLOCK_SIZE]) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
        const uint8_t *p = block + (i * 8);
        w[i] = ((uint64_t)p[0] << 56) | ((uint64_t)p[1] << 48) |
               ((uint64_t)p[2] << 40) | ((uint64_t)p[3] << 32) |
               ((uint64_t)p[4] << 24) | ((uint64_t)p[5] << 16) |
               ((uint64_t)p[6] << 8)  | ((uint64_t)p[7]);
    }
    for (int i = 16; i < 80; i++) {
        w[i] = SMALL_SIGMA1(w[i - 2]) + w[i - 7] + SMALL_SIGMA0(w[i - 15]) + w[i - 16];
    }

    uint64_t a = ctx->state[0];
    uint64_t b = ctx->state[1];
    uint64_t c = ctx->state[2];
    uint64_t d = ctx->state[3];
    uint64_t e = ctx->state[4];
    uint64_t f = ctx->state[5];
    uint64_t g = ctx->state[6];
    uint64_t h = ctx->state[7];

    for (int i = 0; i < 80; i++) {
        uint64_t t1 = h + BIG_SIGMA1(e) + CH64(e, f, g) + K512[i] + w[i];
        uint64_t t2 = BIG_SIGMA0(a) + MAJ64(a, b, c);
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static void add_bits(sha512_ctx_t *ctx, uint64_t bits) {
    uint64_t prev = ctx->bitlen_lo;
    ctx->bitlen_lo += bits;
    if (ctx->bitlen_lo < prev) {
        ctx->bitlen_hi++;
    }
}

void sha512_init(sha512_ctx_t *ctx) {
    if (!ctx) {
        return;
    }
    ctx->state[0] = 0x6a09e667f3bcc908ULL;
    ctx->state[1] = 0xbb67ae8584caa73bULL;
    ctx->state[2] = 0x3c6ef372fe94f82bULL;
    ctx->state[3] = 0xa54ff53a5f1d36f1ULL;
    ctx->state[4] = 0x510e527fade682d1ULL;
    ctx->state[5] = 0x9b05688c2b3e6c1fULL;
    ctx->state[6] = 0x1f83d9abfb41bd6bULL;
    ctx->state[7] = 0x5be0cd19137e2179ULL;
    ctx->bitlen_lo = 0;
    ctx->bitlen_hi = 0;
    ctx->buflen = 0;
}

void sha512_update(sha512_ctx_t *ctx, const void *data, size_t len) {
    if (!ctx || !data || len == 0) {
        return;
    }
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        ctx->buffer[ctx->buflen++] = p[i];
        if (ctx->buflen == SHA512_BLOCK_SIZE) {
            sha512_transform(ctx, ctx->buffer);
            add_bits(ctx, SHA512_BLOCK_SIZE * 8ULL);
            ctx->buflen = 0;
        }
    }
}

void sha512_final(sha512_ctx_t *ctx, uint8_t hash[SHA512_DIGEST_SIZE]) {
    if (!ctx || !hash) {
        return;
    }

    add_bits(ctx, (uint64_t)ctx->buflen * 8ULL);
    size_t i = ctx->buflen;
    ctx->buffer[i++] = 0x80;

    if (i > 112) {
        while (i < SHA512_BLOCK_SIZE) {
            ctx->buffer[i++] = 0x00;
        }
        sha512_transform(ctx, ctx->buffer);
        kmemset(ctx->buffer, 0, 112);
    } else {
        while (i < 112) {
            ctx->buffer[i++] = 0x00;
        }
    }

    for (int b = 0; b < 8; b++) {
        ctx->buffer[119 - b] = (uint8_t)(ctx->bitlen_hi >> (b * 8));
        ctx->buffer[127 - b] = (uint8_t)(ctx->bitlen_lo >> (b * 8));
    }
    sha512_transform(ctx, ctx->buffer);

    for (int w = 0; w < 8; w++) {
        for (int b = 0; b < 8; b++) {
            hash[w * 8 + (7 - b)] = (uint8_t)(ctx->state[w] >> (b * 8));
        }
    }
}

void sha512_hash(const void *data, size_t len, uint8_t hash[SHA512_DIGEST_SIZE]) {
    sha512_ctx_t ctx;
    sha512_init(&ctx);
    sha512_update(&ctx, data, len);
    sha512_final(&ctx, hash);
}

void sha512_to_hex(const uint8_t hash[SHA512_DIGEST_SIZE], char hex_out[SHA512_HEX_STRING_SIZE]) {
    static const char hex_chars[] = "0123456789abcdef";
    if (!hash || !hex_out) {
        return;
    }
    for (size_t i = 0; i < SHA512_DIGEST_SIZE; i++) {
        hex_out[i * 2]     = hex_chars[(hash[i] >> 4) & 0x0F];
        hex_out[i * 2 + 1] = hex_chars[hash[i] & 0x0F];
    }
    hex_out[SHA512_HEX_STRING_SIZE - 1] = '\0';
}
