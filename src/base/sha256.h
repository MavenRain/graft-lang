/* SHA-256 (FIPS 180-4) with domain-tag support for slice S3 (Q-S3-1 (a)).
 * Ported from notary-lang src/base/sha256.h. */
#ifndef GRAFT_BASE_SHA256_H
#define GRAFT_BASE_SHA256_H

#include <stddef.h>
#include <stdint.h>

#define SHA256_DIGEST 32u

typedef struct {
  uint32_t state[8];
  unsigned char block[64];
  uint64_t total;
  size_t filled;
} Sha256Ctx;

/* Streaming SHA-256 (FIPS 180-4) for chunked hashing without a full copy. */
void sha256_init(Sha256Ctx *ctx);
void sha256_init_tag(Sha256Ctx *ctx, const char *tag);
void sha256_update(Sha256Ctx *ctx, const unsigned char *data, size_t size);
void sha256_final(Sha256Ctx *ctx, unsigned char digest[SHA256_DIGEST]);

/* DIGEST = SHA-256 of the SIZE bytes at DATA. */
void sha256(const unsigned char *data, size_t size, unsigned char digest[SHA256_DIGEST]);

#endif
