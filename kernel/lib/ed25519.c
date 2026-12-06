#include "zefite/lib/ed25519.h"
#include "zefite/kstring.h"

/* --------------------------------------------------------------------------
 * Constant-Time Comparison & RFC 2104 HMAC-SHA-256
 * -------------------------------------------------------------------------- */

bool crypto_ct_equal(const uint8_t *a, const uint8_t *b, size_t len) {
    if (!a || !b) {
        return false;
    }
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

void hmac_sha256(const uint8_t *key,
                 size_t key_len,
                 const void *data,
                 size_t data_len,
                 uint8_t out_mac[SHA256_DIGEST_SIZE]) {
    if (!out_mac) {
        return;
    }

    uint8_t k_pad[64];
    kmemset(k_pad, 0, sizeof(k_pad));

    if (key && key_len > 0) {
        if (key_len > sizeof(k_pad)) {
            sha256_hash(key, key_len, k_pad);
        } else {
            kmemcpy(k_pad, key, key_len);
        }
    }

    uint8_t i_key_pad[64];
    uint8_t o_key_pad[64];
    for (size_t i = 0; i < 64; i++) {
        i_key_pad[i] = (uint8_t)(k_pad[i] ^ 0x36U);
        o_key_pad[i] = (uint8_t)(k_pad[i] ^ 0x5CU);
    }

    uint8_t inner_hash[SHA256_DIGEST_SIZE];
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, i_key_pad, sizeof(i_key_pad));
    if (data && data_len > 0) {
        sha256_update(&ctx, data, data_len);
    }
    sha256_final(&ctx, inner_hash);

    sha256_init(&ctx);
    sha256_update(&ctx, o_key_pad, sizeof(o_key_pad));
    sha256_update(&ctx, inner_hash, sizeof(inner_hash));
    sha256_final(&ctx, out_mac);

    kmemset(k_pad, 0, sizeof(k_pad));
    kmemset(i_key_pad, 0, sizeof(i_key_pad));
    kmemset(o_key_pad, 0, sizeof(o_key_pad));
    kmemset(inner_hash, 0, sizeof(inner_hash));
}

/* --------------------------------------------------------------------------
 * RFC 8032 Ed25519 Field Arithmetic (GF(2^255 - 19), radix 2^16)
 * -------------------------------------------------------------------------- */

typedef int64_t gf[16];

static const gf GF_ZERO = { 0 };
static const gf GF_ONE  = { 1, 0 };

static const gf ED_D = {
    0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
    0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203
};

static const gf ED_D2 = {
    0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
    0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406
};

static const gf ED_I = {
    0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
    0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83
};

static const gf ED_XB = {
    0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
    0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169
};

static const gf ED_YB = {
    0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
    0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666
};

/* Group order L in little-endian bytes */
static const uint8_t ED_L[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
    0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10
};

static void gf_copy(gf o, const gf a) {
    for (int i = 0; i < 16; i++) {
        o[i] = a[i];
    }
}

static void gf_add(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; i++) {
        o[i] = a[i] + b[i];
    }
}

static void gf_sub(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; i++) {
        o[i] = a[i] - b[i];
    }
}

static void gf_cswap(gf p, gf q, int b) {
    int64_t mask = ~(int64_t)(b - 1);
    for (int i = 0; i < 16; i++) {
        int64_t t = mask & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void gf_carry(gf o) {
    for (int i = 0; i < 16; i++) {
        int64_t c = o[i] >> 16;
        o[i] -= c * (1LL << 16);
        if (i < 15) {
            o[i + 1] += c;
        } else {
            o[0] += 38 * c;
        }
    }
}

static void gf_mul(gf o, const gf a, const gf b) {
    int64_t t[31];
    for (int i = 0; i < 31; i++) {
        t[i] = 0;
    }
    for (int i = 0; i < 16; i++) {
        for (int j = 0; j < 16; j++) {
            t[i + j] += a[i] * b[j];
        }
    }
    for (int i = 0; i < 15; i++) {
        t[i] += 38 * t[i + 16];
    }
    for (int i = 0; i < 16; i++) {
        o[i] = t[i];
    }
    gf_carry(o);
    gf_carry(o);
}

static void gf_sqr(gf o, const gf a) {
    gf_mul(o, a, a);
}

static void gf_inv(gf o, const gf i) {
    gf c;
    gf_copy(c, i);
    for (int a = 253; a >= 0; a--) {
        gf_sqr(c, c);
        if (a != 2 && a != 4) {
            gf_mul(c, c, i);
        }
    }
    gf_copy(o, c);
}

static void gf_pow2523(gf o, const gf i) {
    gf c;
    gf_copy(c, i);
    for (int a = 250; a >= 0; a--) {
        gf_sqr(c, c);
        if (a != 1) {
            gf_mul(c, c, i);
        }
    }
    gf_copy(o, c);
}

static void gf_pack(uint8_t *o, const gf n) {
    gf t, m;
    gf_copy(t, n);
    gf_carry(t);
    gf_carry(t);
    gf_carry(t);

    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        gf_cswap(t, m, 1 - b);
    }

    for (int i = 0; i < 16; i++) {
        o[2 * i]     = (uint8_t)(t[i] & 0xff);
        o[2 * i + 1] = (uint8_t)((t[i] >> 8) & 0xff);
    }
}

static int gf_neq(const gf a, const gf b) {
    uint8_t c[32], d[32];
    gf_pack(c, a);
    gf_pack(d, b);
    return !crypto_ct_equal(c, d, 32);
}

static int gf_parity(const gf a) {
    uint8_t d[32];
    gf_pack(d, a);
    return d[0] & 1;
}

static int gf_unpack_canonical(gf o, const uint8_t *n) {
    for (int i = 0; i < 16; i++) {
        o[i] = (int64_t)n[2 * i] | ((int64_t)n[2 * i + 1] << 8);
    }
    o[15] &= 0x7fff;

    /* Reject non-canonical field encodings >= 2^255 - 19 */
    if (o[15] == 0x7fff) {
        bool all_ff = true;
        for (int i = 1; i < 15; i++) {
            if (o[i] != 0xffff) {
                all_ff = false;
                break;
            }
        }
        if (all_ff && o[0] >= 0xffed) {
            return -1;
        }
    }
    return 0;
}

/* --------------------------------------------------------------------------
 * Curve Point Operations in Extended Coordinates (X:Y:Z:T)
 * -------------------------------------------------------------------------- */

static void pt_cswap(gf p[4], gf q[4], int b) {
    for (int i = 0; i < 4; i++) {
        gf_cswap(p[i], q[i], b);
    }
}

static void pt_add(gf p[4], gf q[4]) {
    gf a, b, c, d, t, e, f, g, h;

    gf_sub(a, p[1], p[0]);
    gf_sub(t, q[1], q[0]);
    gf_mul(a, a, t);

    gf_add(b, p[0], p[1]);
    gf_add(t, q[0], q[1]);
    gf_mul(b, b, t);

    gf_mul(c, p[3], q[3]);
    gf_mul(c, c, ED_D2);

    gf_mul(d, p[2], q[2]);
    gf_add(d, d, d);

    gf_sub(e, b, a);
    gf_sub(f, d, c);
    gf_add(g, d, c);
    gf_add(h, b, a);

    gf_mul(p[0], e, f);
    gf_mul(p[1], h, g);
    gf_mul(p[2], g, f);
    gf_mul(p[3], e, h);
}

static void pt_scalarmult(gf p[4], gf q[4], const uint8_t *s) {
    gf_copy(p[0], GF_ZERO);
    gf_copy(p[1], GF_ONE);
    gf_copy(p[2], GF_ONE);
    gf_copy(p[3], GF_ZERO);

    for (int i = 255; i >= 0; i--) {
        int b = (s[i / 8] >> (i & 7)) & 1;
        pt_cswap(p, q, b);
        pt_add(q, p);
        pt_add(p, p);
        pt_cswap(p, q, b);
    }
}

static void pt_scalarbase(gf p[4], const uint8_t *s) {
    gf q[4];
    gf_copy(q[0], ED_XB);
    gf_copy(q[1], ED_YB);
    gf_copy(q[2], GF_ONE);
    gf_mul(q[3], ED_XB, ED_YB);
    pt_scalarmult(p, q, s);
}

static void pt_pack(uint8_t *r, gf p[4]) {
    gf tx, ty, zi;
    gf_inv(zi, p[2]);
    gf_mul(tx, p[0], zi);
    gf_mul(ty, p[1], zi);
    gf_pack(r, ty);
    r[31] ^= (uint8_t)(gf_parity(tx) << 7);
}

static int pt_unpackneg(gf r[4], const uint8_t p[32]) {
    gf t, chk, num, den, den2, den4, den6;

    gf_copy(r[2], GF_ONE);
    if (gf_unpack_canonical(r[1], p) != 0) {
        return -1;
    }

    gf_sqr(num, r[1]);
    gf_mul(den, num, ED_D);
    gf_sub(num, num, r[2]);
    gf_add(den, r[2], den);

    gf_sqr(den2, den);
    gf_sqr(den4, den2);
    gf_mul(den6, den4, den2);
    gf_mul(t, den6, num);
    gf_mul(t, t, den);

    gf_pow2523(t, t);
    gf_mul(t, t, num);
    gf_mul(t, t, den);
    gf_mul(t, t, den);
    gf_mul(r[0], t, den);

    gf_sqr(chk, r[0]);
    gf_mul(chk, chk, den);
    if (gf_neq(chk, num)) {
        gf_mul(r[0], r[0], ED_I);
    }

    gf_sqr(chk, r[0]);
    gf_mul(chk, chk, den);
    if (gf_neq(chk, num)) {
        return -1;
    }

    /* RFC 8032 Section 5.1.3: x = 0 with sign bit 1 is invalid */
    uint8_t x_sign = (uint8_t)(p[31] >> 7);
    if (gf_neq(r[0], GF_ZERO) == 0 && x_sign == 1) {
        return -1;
    }

    if (gf_parity(r[0]) == x_sign) {
        gf_sub(r[0], GF_ZERO, r[0]);
    }
    gf_mul(r[3], r[0], r[1]);
    return 0;
}

/* --------------------------------------------------------------------------
 * Scalar Arithmetic Modulo L
 * -------------------------------------------------------------------------- */

static void modL(uint8_t *r, int64_t x[64]) {
    for (int i = 63; i >= 32; i--) {
        int64_t carry = 0;
        for (int j = i - 32; j < i - 12; j++) {
            x[j] += carry - 16 * x[i] * (int64_t)ED_L[j - (i - 32)];
            carry = (x[j] + 128) >> 8;
            x[j] -= carry * 256;
        }
        x[i - 12] += carry;
        x[i] = 0;
    }

    int64_t carry = 0;
    for (int j = 0; j < 32; j++) {
        x[j] += carry - (x[31] >> 4) * (int64_t)ED_L[j];
        carry = x[j] >> 8;
        x[j] &= 255;
    }

    for (int j = 0; j < 32; j++) {
        x[j] -= carry * (int64_t)ED_L[j];
    }

    for (int i = 0; i < 32; i++) {
        x[i + 1] += x[i] >> 8;
        r[i] = (uint8_t)(x[i] & 255);
    }
}

static void reduce_scalar(uint8_t *r) {
    int64_t x[64];
    for (int i = 0; i < 64; i++) {
        x[i] = (int64_t)r[i];
    }
    kmemset(r, 0, 64);
    modL(r, x);
}

static bool scalar_is_canonical(const uint8_t s[32]) {
    for (int i = 31; i >= 0; i--) {
        if (s[i] < ED_L[i]) return true;
        if (s[i] > ED_L[i]) return false;
    }
    return false; /* Equal to L is non-canonical */
}

static void clamp_scalar(uint8_t d[32]) {
    d[0] &= 248;
    d[31] &= 127;
    d[31] |= 64;
}

/* --------------------------------------------------------------------------
 * Public Ed25519 API
 * -------------------------------------------------------------------------- */

void ed25519_public_key(const uint8_t seed[ED25519_SEED_SIZE],
                        uint8_t out_pk[ED25519_PUBLIC_KEY_SIZE]) {
    if (!seed || !out_pk) {
        return;
    }

    uint8_t d[SHA512_DIGEST_SIZE];
    sha512_hash(seed, ED25519_SEED_SIZE, d);
    clamp_scalar(d);

    gf p[4];
    pt_scalarbase(p, d);
    pt_pack(out_pk, p);
    kmemset(d, 0, sizeof(d));
}

void ed25519_sign(const uint8_t *msg,
                  size_t msg_len,
                  const uint8_t seed[ED25519_SEED_SIZE],
                  const uint8_t pk[ED25519_PUBLIC_KEY_SIZE],
                  uint8_t out_sig[ED25519_SIGNATURE_SIZE]) {
    if (!seed || !pk || !out_sig || (!msg && msg_len > 0)) {
        return;
    }

    uint8_t d[SHA512_DIGEST_SIZE];
    uint8_t r[SHA512_DIGEST_SIZE];
    uint8_t h[SHA512_DIGEST_SIZE];

    sha512_hash(seed, ED25519_SEED_SIZE, d);
    clamp_scalar(d);

    sha512_ctx_t ctx;
    sha512_init(&ctx);
    sha512_update(&ctx, d + 32, 32);
    if (msg_len > 0) {
        sha512_update(&ctx, msg, msg_len);
    }
    sha512_final(&ctx, r);
    reduce_scalar(r);

    gf p[4];
    pt_scalarbase(p, r);
    pt_pack(out_sig, p);

    sha512_init(&ctx);
    sha512_update(&ctx, out_sig, 32);
    sha512_update(&ctx, pk, ED25519_PUBLIC_KEY_SIZE);
    if (msg_len > 0) {
        sha512_update(&ctx, msg, msg_len);
    }
    sha512_final(&ctx, h);
    reduce_scalar(h);

    int64_t x[64];
    for (int i = 0; i < 64; i++) {
        x[i] = 0;
    }
    for (int i = 0; i < 32; i++) {
        x[i] = (int64_t)r[i];
    }
    for (int i = 0; i < 32; i++) {
        for (int j = 0; j < 32; j++) {
            x[i + j] += (int64_t)h[i] * (int64_t)d[j];
        }
    }
    modL(out_sig + 32, x);

    kmemset(d, 0, sizeof(d));
    kmemset(r, 0, sizeof(r));
    kmemset(h, 0, sizeof(h));
    kmemset(x, 0, sizeof(x));
}

bool ed25519_verify(const uint8_t sig[ED25519_SIGNATURE_SIZE],
                    const uint8_t *msg,
                    size_t msg_len,
                    const uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    if (!sig || !pk || (!msg && msg_len > 0)) {
        return false;
    }

    if (!scalar_is_canonical(sig + 32)) {
        return false;
    }

    gf r_pt[4], p[4], q[4];
    if (pt_unpackneg(r_pt, sig) != 0) {
        return false;
    }
    if (pt_unpackneg(q, pk) != 0) {
        return false;
    }

    uint8_t h[SHA512_DIGEST_SIZE];
    sha512_ctx_t ctx;
    sha512_init(&ctx);
    sha512_update(&ctx, sig, 32);
    sha512_update(&ctx, pk, ED25519_PUBLIC_KEY_SIZE);
    if (msg_len > 0) {
        sha512_update(&ctx, msg, msg_len);
    }
    sha512_final(&ctx, h);
    reduce_scalar(h);

    /* q holds -A because pt_unpackneg negates X when matching sign bit */
    pt_scalarmult(p, q, h);
    pt_scalarbase(q, sig + 32);
    pt_add(p, q);

    uint8_t r_check[32];
    pt_pack(r_check, p);
    return crypto_ct_equal(sig, r_check, 32);
}
