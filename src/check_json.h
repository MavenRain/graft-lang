/* Structured JSON output and deterministic repair hints for `langc check --json`
   and MCP `check` (S10 U2/U3, Q-S10-2 (a)). Pure C99, TinyCC clean, total UTF-8
   escaping, zero edits to src/front/ so CHECKER_HASH stays unchanged. */
#ifndef GRAFT_CHECK_JSON_H
#define GRAFT_CHECK_JSON_H

#include <stddef.h>
#include <stdint.h>

#include "fmt.h"
#include "front/base.h"
#include "front/check.h"

typedef struct {
  uint64_t parsed;
  uint64_t typed;
  uint64_t laws;
} CheckCounts;

typedef struct {
  uint64_t line;
  uint64_t col;
} CheckLoc;

/* Appends LEN bytes of TEXT as a quoted UTF-8 JSON string to OUT. Total on all
   byte values: escapes quotes, backslashes, control bytes (including embedded
   NUL as \u0000), and replaces invalid UTF-8 bytes with U+FFFD. */
void check_json_string_n(FmtBuf *out, const char *text, size_t len);

/* Appends NUL-terminated TEXT as a quoted UTF-8 JSON string to OUT. */
void check_json_string(FmtBuf *out, const char *text);

/* Returns the deterministic repair hint for CODE, or the fallback hint when
   CODE is NULL or unknown. Never NULL and never empty. */
const char *check_json_hint(const char *code);

/* Extracts 1-based line and col from a lex/parse diagnostic message prefixed
   with "SOURCE:LINE:COL:". Writes {0, 0} when no prefix matches. */
void check_json_loc_from_msg(const char *source, const char *msg, CheckLoc *out);

/* Appends one graft-check-v1 JSON line plus LF to OUT. LOC may be NULL (0, 0). */
void check_json_line(FmtBuf *out, int ok, const CheckCounts *counts,
                     const Diag *diag, const CheckLoc *loc);

/* Runs front_load and check_program on TEXT, computes CheckCounts and CheckLoc,
   and writes the graft-check-v1 JSON line to OUT. Returns 0 when ok, 1 when
   refused. */
int check_json_run(Arena *arena, CheckMode mode, const char *source,
                   const char *text, size_t len, FmtBuf *out, Diag *diag);

/* Read-only hint table inspection for unit and gate tests. */
size_t check_json_hint_count(void);
const char *check_json_hint_code_at(size_t index);
const char *check_json_hint_text_at(size_t index);
const char *check_json_hint_fallback(void);

#endif
