/* The checker hash build tool (S3). It is not a part of the database library:
 * the Makefile builds it alone and runs it to write build/checker_hash.h.
 * The checker hash is SHA-256 with domain tag "graft-lang/checker/v1" (and a
 * trailing NUL byte) over the source files of the checker. For each file, in
 * list order, the hashed bytes are the path, one NUL byte, the file length as
 * 8 bytes big-endian, then the file bytes.
 * Usage:
 *   checkerhashtool list             print the file list, one path for each
 *                                    line
 *   checkerhashtool hex ROOT         print the hash of the files below ROOT
 *                                    as 64 lowercase hex digits
 *   checkerhashtool header ROOT OUT  write the C header OUT
 * A failure gives status 1; a usage error gives status 2. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/sha256.h"

#define CHECKER_TAG "graft-lang/checker/v1"
#define CHECKER_PATH_BYTES 1024u
#define CHECKER_SIZE_BYTES 8u

/* Each checker file in byte order, plus the canonical tree encoder. */
static const char *const CHECKER_FILES[] = {
  "domain/domain.lang",
  "src/db/tree.c",
  "src/db/tree.h",
  "src/front/ast.h",
  "src/front/base.c",
  "src/front/base.h",
  "src/front/check.c",
  "src/front/check.h",
  "src/front/core.h",
  "src/front/eval.c",
  "src/front/front.c",
  "src/front/front.h",
  "src/front/lexer.c",
  "src/front/lexer.h",
  "src/front/parser.c",
  "src/front/parser.h",
};

#define CHECKER_FILE_COUNT (sizeof CHECKER_FILES / sizeof CHECKER_FILES[0])

typedef struct {
  unsigned char *bytes;
  size_t len;
  size_t cap;
} FileBuf;

static int file_append(FileBuf *buf, const void *src, size_t n) {
  if (n > SIZE_MAX - buf->len) return 0;
  if (buf->len + n > buf->cap) {
    size_t cap = buf->cap == 0 ? 65536u : buf->cap;
    unsigned char *grown;
    while (cap < buf->len + n) {
      if (cap > SIZE_MAX / 2u) return 0;
      cap *= 2u;
    }
    grown = realloc(buf->bytes, cap);
    if (grown == NULL) return 0;
    buf->bytes = grown;
    buf->cap = cap;
  }
  if (n != 0) memcpy(buf->bytes + buf->len, src, n);
  buf->len += n;
  return 1;
}

/* Streams the frame of file NAME below ROOT into CTX: the path NAME, one NUL
   byte, the length as 8 bytes big-endian, then the file bytes. */
static int checker_file(Sha256Ctx *ctx, FileBuf *buf, const char *root, const char *name) {
  char path[CHECKER_PATH_BYTES];
  unsigned char chunk[4096];
  unsigned char size[CHECKER_SIZE_BYTES];
  size_t n = 0;
  unsigned i;
  FILE *f;
  int ok = 1;
  int width;
  if (root == NULL || root[0] == '\0') return 0;
  width = snprintf(path, sizeof path, "%s/%s", root, name);
  if (width < 0 || (size_t)width >= sizeof path) return 0;
  f = fopen(path, "rb");
  if (f == NULL) return 0;
  buf->len = 0;
  while (ok && (n = fread(chunk, 1, sizeof chunk, f)) > 0)
    ok = file_append(buf, chunk, n);
  ok = ok && !ferror(f);
  fclose(f);
  if (!ok) return 0;
  for (i = 0; i < CHECKER_SIZE_BYTES; i++)
    size[i] = (unsigned char)(((uint64_t)buf->len) >> (8u * (CHECKER_SIZE_BYTES - 1u - i)));
  sha256_update(ctx, (const unsigned char *)name, strlen(name) + 1u);
  sha256_update(ctx, size, sizeof size);
  sha256_update(ctx, buf->bytes, buf->len);
  return 1;
}

/* OUT gets the checker hash of the listed files below ROOT. */
static int checker_hash(unsigned char out[SHA256_DIGEST], const char *root) {
  Sha256Ctx ctx;
  FileBuf buf = {NULL, 0, 0};
  size_t i;
  int ok = 1;
  sha256_init_tag(&ctx, CHECKER_TAG);
  for (i = 0; ok && i < CHECKER_FILE_COUNT; i++) {
    ok = checker_file(&ctx, &buf, root, CHECKER_FILES[i]);
    if (!ok) fprintf(stderr, "checkerhashtool: cannot read %s/%s\n", root, CHECKER_FILES[i]);
  }
  free(buf.bytes);
  if (ok) sha256_final(&ctx, out);
  return ok;
}

static int checker_header(const char *root, const char *out_path) {
  unsigned char hash[SHA256_DIGEST];
  FILE *out;
  unsigned i;
  int ok;
  if (!checker_hash(hash, root)) return 1;
  out = fopen(out_path, "w");
  if (out == NULL) {
    fprintf(stderr, "checkerhashtool: cannot write %s\n", out_path);
    return 1;
  }
  fputs("/* Made by src/db/checkerhashtool.c (S3). Do not edit. */\n"
        "#ifndef GRAFT_CHECKER_HASH_H\n"
        "#define GRAFT_CHECKER_HASH_H\n\n"
        "static const unsigned char CHECKER_HASH[32] = {", out);
  for (i = 0; i < SHA256_DIGEST; i++)
    fprintf(out, "%s0x%02x,", i % 8u == 0 ? "\n  " : " ", hash[i]);
  fputs("\n};\n\n#endif\n", out);
  ok = fflush(out) == 0 && !ferror(out);
  ok = fclose(out) == 0 && ok;
  if (!ok) {
    remove(out_path);
    fprintf(stderr, "checkerhashtool: cannot write %s\n", out_path);
  }
  return ok ? 0 : 1;
}

int main(int argc, char **argv) {
  unsigned char hash[SHA256_DIGEST];
  size_t i;
  if (argc == 2 && strcmp(argv[1], "list") == 0) {
    for (i = 0; i < CHECKER_FILE_COUNT; i++)
      puts(CHECKER_FILES[i]);
    if (fflush(stdout) != 0 || ferror(stdout)) {
      fputs("checkerhashtool: cannot write stdout\n", stderr);
      return 1;
    }
    return 0;
  }
  if (argc == 3 && strcmp(argv[1], "hex") == 0 && argv[2][0] != '\0') {
    if (!checker_hash(hash, argv[2])) return 1;
    for (i = 0; i < SHA256_DIGEST; i++)
      printf("%02x", hash[i]);
    putchar('\n');
    if (fflush(stdout) != 0 || ferror(stdout)) {
      fputs("checkerhashtool: cannot write stdout\n", stderr);
      return 1;
    }
    return 0;
  }
  if (argc == 4 && strcmp(argv[1], "header") == 0 &&
      argv[2][0] != '\0' && argv[3][0] != '\0')
    return checker_header(argv[2], argv[3]);
  fputs("usage: checkerhashtool list | checkerhashtool hex ROOT | checkerhashtool header ROOT OUT\n", stderr);
  return 2;
}
