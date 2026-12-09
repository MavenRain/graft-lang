/* SHA-256 (FIPS 180-4 sections 4.2.2, 5.1.1, 5.3.3 and 6.2). Words are
 * read and written big-endian byte by byte, so the result does not depend
 * on the byte order of the host. Ported from notary-lang src/base/sha256.c. */
#include "base/sha256.h"

#include <stdint.h>

enum { SHA256_BLOCK = 64, SHA256_ROUNDS = 64 };

static const uint32_t sha256_round_constant[SHA256_ROUNDS] = {
  0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
  0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
  0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
  0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
  0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
  0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
  0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
  0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static const uint32_t sha256_initial_hash[8] = {
  0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
  0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
};

static uint32_t sha256_rotate(uint32_t value, unsigned bits) {
  return (value >> bits) | (value << (32 - bits));
}

/* One 64-byte block into STATE (section 6.2.2). */
static void sha256_compress(uint32_t state[8], const unsigned char *block) {
  uint32_t w[SHA256_ROUNDS];
  uint32_t v[8];
  for (unsigned t = 0; t < 16; t++)
    w[t] = ((uint32_t)block[4 * t] << 24) | ((uint32_t)block[4 * t + 1] << 16) |
           ((uint32_t)block[4 * t + 2] << 8) | (uint32_t)block[4 * t + 3];
  for (unsigned t = 16; t < SHA256_ROUNDS; t++) {
    uint32_t s0 = sha256_rotate(w[t - 15], 7) ^ sha256_rotate(w[t - 15], 18) ^ (w[t - 15] >> 3);
    uint32_t s1 = sha256_rotate(w[t - 2], 17) ^ sha256_rotate(w[t - 2], 19) ^ (w[t - 2] >> 10);
    w[t] = s1 + w[t - 7] + s0 + w[t - 16];
  }
  for (unsigned i = 0; i < 8; i++)
    v[i] = state[i];
  for (unsigned t = 0; t < SHA256_ROUNDS; t++) {
    uint32_t a = v[0];
    uint32_t e = v[4];
    uint32_t ch = (e & v[5]) ^ (~e & v[6]);
    uint32_t maj = (a & v[1]) ^ (a & v[2]) ^ (v[1] & v[2]);
    uint32_t t1 = v[7] + (sha256_rotate(e, 6) ^ sha256_rotate(e, 11) ^ sha256_rotate(e, 25)) + ch + sha256_round_constant[t] + w[t];
    uint32_t t2 = (sha256_rotate(a, 2) ^ sha256_rotate(a, 13) ^ sha256_rotate(a, 22)) + maj;
    v[7] = v[6];
    v[6] = v[5];
    v[5] = v[4];
    v[4] = v[3] + t1;
    v[3] = v[2];
    v[2] = v[1];
    v[1] = v[0];
    v[0] = t1 + t2;
  }
  for (unsigned i = 0; i < 8; i++)
    state[i] += v[i];
}

void sha256_init(Sha256Ctx *ctx) {
  for (unsigned i = 0; i < 8; i++)
    ctx->state[i] = sha256_initial_hash[i];
  ctx->total = 0u;
  ctx->filled = 0u;
}

void sha256_init_tag(Sha256Ctx *ctx, const char *tag) {
  size_t len = 0u;
  while (tag[len] != '\0')
    len++;
  sha256_init(ctx);
  sha256_update(ctx, (const unsigned char *)tag, len + 1u);
}

void sha256_update(Sha256Ctx *ctx, const unsigned char *data, size_t size) {
  size_t off = 0u;
  if (size == 0u)
    return;
  ctx->total += (uint64_t)size;
  if (ctx->filled > 0u) {
    size_t need = (size_t)SHA256_BLOCK - ctx->filled;
    size_t take = size < need ? size : need;
    for (size_t i = 0u; i < take; i++)
      ctx->block[ctx->filled + i] = data[i];
    ctx->filled += take;
    off += take;
    if (ctx->filled == (size_t)SHA256_BLOCK) {
      sha256_compress(ctx->state, ctx->block);
      ctx->filled = 0u;
    }
  }
  for (; size - off >= (size_t)SHA256_BLOCK; off += (size_t)SHA256_BLOCK)
    sha256_compress(ctx->state, data + off);
  for (; off < size; off++)
    ctx->block[ctx->filled++] = data[off];
}

void sha256_final(Sha256Ctx *ctx, unsigned char digest[SHA256_DIGEST]) {
  uint64_t bits = ctx->total * 8u;
  size_t rest = ctx->filled;
  /* The pad (section 5.1.1): 0x80, zero bytes, then the 64-bit length in
     bits. A tail of 56 bytes or more leaves no room for the length, so the
     pad takes a second block. */
  ctx->block[rest] = 0x80u;
  for (size_t i = rest + 1u; i < (size_t)SHA256_BLOCK; i++)
    ctx->block[i] = 0u;
  if (rest + 9u > (size_t)SHA256_BLOCK) {
    sha256_compress(ctx->state, ctx->block);
    for (size_t i = 0u; i < (size_t)SHA256_BLOCK; i++)
      ctx->block[i] = 0u;
  }
  for (unsigned i = 0u; i < 8u; i++)
    ctx->block[SHA256_BLOCK - 1u - i] = (unsigned char)(bits >> (8u * i));
  sha256_compress(ctx->state, ctx->block);
  for (unsigned i = 0u; i < SHA256_DIGEST; i++)
    digest[i] = (unsigned char)(ctx->state[i / 4u] >> (24u - 8u * (i % 4u)));
  ctx->filled = 0u;
}

void sha256(const unsigned char *data, size_t size, unsigned char digest[SHA256_DIGEST]) {
  Sha256Ctx ctx;
  sha256_init(&ctx);
  sha256_update(&ctx, data, size);
  sha256_final(&ctx, digest);
}
