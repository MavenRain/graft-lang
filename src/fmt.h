/* Canonical surface syntax printer and structural AST equality (S10 U1).
   Pure C99, TinyCC clean, total operations, iterative on left spines. */
#ifndef GRAFT_FMT_H
#define GRAFT_FMT_H

#include <stddef.h>
#include <stdint.h>

#include "front/ast.h"
#include "front/base.h"

/* Shared growable text buffer backed by an Arena. */
typedef struct {
  Arena *arena;
  char *data;
  size_t len;
  size_t cap;
  int failed;
} FmtBuf;

void fmt_buf_init(FmtBuf *b, Arena *arena);
void fmt_buf_put(FmtBuf *b, const char *text, size_t len);
void fmt_buf_puts(FmtBuf *b, const char *text);
void fmt_buf_u64(FmtBuf *b, uint64_t value);

/* Structural equality: compares all AST data except line and col. */
int fmt_term_equal(const Term *a, const Term *b);
int fmt_decls_equal(const DeclList *a, const DeclList *b);

/* Prints LIST in canonical surface syntax into OUT. Returns 1, or 0 with OOM. */
int fmt_decls(const DeclList *list, FmtBuf *out, Diag *diag);

/* Lexes, parses (ORIGIN_PROGRAM), prints TEXT into OUT, and verifies the AST
   round-trip. Returns 1, or 0 with a LEX_*, PARSE_*, OOM, or FMT_INTERNAL
   diagnostic. */
int fmt_source(Arena *arena, const char *source, const char *text, size_t len, FmtBuf *out, Diag *diag);

#endif
