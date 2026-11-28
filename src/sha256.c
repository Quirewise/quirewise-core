/* SHA-256 (FIPS 180-4), used for Document ids and option fingerprints. */

#include <string.h>

#include "quirewise/core/base.h"
#include "internal.h"

static const uint32_t qw_sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

#define QW_ROTR(x, n) (((x) >> (n)) | ((x) << (32u - (n))))

static void qw_sha256_transform(uint32_t state[8], const unsigned char block[64]) {
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = QW_ROTR(w[i - 15], 7) ^ QW_ROTR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = QW_ROTR(w[i - 2], 17) ^ QW_ROTR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    a = state[0];
    b = state[1];
    c = state[2];
    d = state[3];
    e = state[4];
    f = state[5];
    g = state[6];
    h = state[7];

    for (i = 0; i < 64; i++) {
        uint32_t s1 = QW_ROTR(e, 6) ^ QW_ROTR(e, 11) ^ QW_ROTR(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + s1 + ch + qw_sha256_k[i] + w[i];
        uint32_t s0 = QW_ROTR(a, 2) ^ QW_ROTR(a, 13) ^ QW_ROTR(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void qw_sha256_init(QwSha256Ctx *ctx) {
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->bit_count = 0;
    ctx->buffer_size = 0;
}

void qw_sha256_update(QwSha256Ctx *ctx, const void *data, size_t size) {
    const unsigned char *bytes = (const unsigned char *)data;
    size_t offset = 0;

    ctx->bit_count += (uint64_t)size * 8u;
    if (ctx->buffer_size > 0) {
        size_t want = 64u - ctx->buffer_size;
        size_t take = size < want ? size : want;
        memcpy(ctx->buffer + ctx->buffer_size, bytes, take);
        ctx->buffer_size += take;
        offset += take;
        if (ctx->buffer_size == 64u) {
            qw_sha256_transform(ctx->state, ctx->buffer);
            ctx->buffer_size = 0;
        }
    }
    while (offset + 64u <= size) {
        qw_sha256_transform(ctx->state, bytes + offset);
        offset += 64u;
    }
    if (offset < size) {
        memcpy(ctx->buffer, bytes + offset, size - offset);
        ctx->buffer_size = size - offset;
    }
}

void qw_sha256_final(QwSha256Ctx *ctx, unsigned char digest[32]) {
    unsigned char padding[72];
    size_t pad_length;
    uint64_t bit_count = ctx->bit_count;
    int i;

    memset(padding, 0, sizeof(padding));
    padding[0] = 0x80u;
    pad_length = (ctx->buffer_size < 56u) ? (56u - ctx->buffer_size)
                                          : (120u - ctx->buffer_size);
    qw_sha256_update(ctx, padding, pad_length);

    for (i = 0; i < 8; i++) {
        padding[i] = (unsigned char)((bit_count >> (56u - 8u * (uint64_t)i)) & 0xFFu);
    }
    qw_sha256_update(ctx, padding, 8u);

    for (i = 0; i < 8; i++) {
        digest[i * 4] = (unsigned char)((ctx->state[i] >> 24) & 0xFFu);
        digest[i * 4 + 1] = (unsigned char)((ctx->state[i] >> 16) & 0xFFu);
        digest[i * 4 + 2] = (unsigned char)((ctx->state[i] >> 8) & 0xFFu);
        digest[i * 4 + 3] = (unsigned char)(ctx->state[i] & 0xFFu);
    }
}

void qw_sha256_hex_from_ctx(const QwSha256Ctx *ctx, char out[65]) {
    QwSha256Ctx copy = *ctx;
    unsigned char digest[32];
    static const char hex[] = "0123456789abcdef";
    int i;

    qw_sha256_final(&copy, digest);
    for (i = 0; i < 32; i++) {
        out[i * 2] = hex[(digest[i] >> 4) & 0x0Fu];
        out[i * 2 + 1] = hex[digest[i] & 0x0Fu];
    }
    out[64] = '\0';
}

void qw_sha256_hex(const void *data, size_t size, char out[65]) {
    QwSha256Ctx ctx;
    qw_sha256_init(&ctx);
    qw_sha256_update(&ctx, data, size);
    qw_sha256_hex_from_ctx(&ctx, out);
}

char *qw_sha256_tag(QwArena *arena, const void *data, size_t size) {
    char hex[65];
    qw_sha256_hex(data, size, hex);
    return qw_arena_printf(arena, "sha256:%s", hex);
}
