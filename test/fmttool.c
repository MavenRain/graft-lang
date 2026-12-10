/* Test driver for canonical formatter and check --json (S10 U4, Q-S10-4 (a)).
   Usage: fmttool unit
          fmttool fixed FILE...
          fmttool hints CODE...
   Pure C99, TinyCC clean, total operations. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check_json.h"
#include "fmt.h"
#include "front/base.h"
#include "front/lexer.h"
#include "front/parser.h"

#define FMTTOOL_ARENA_BYTES ((size_t)64 << 20)
#define FMTTOOL_MAX_FILE ((size_t)16 << 20)

static int unit_fails = 0;

static void fail_msg(const char *name, const char *detail) {
  fprintf(stderr, "FAIL %s: %s\n", name, detail);
  unit_fails++;
}

static char *read_all(const char *path, size_t *out_len) {
  FILE *f = fopen(path, "rb");
  char *buf;
  size_t cap = 4096u;
  size_t len = 0u;
  if (f == NULL) return NULL;
  buf = malloc(cap);
  if (buf == NULL) {
    fclose(f);
    return NULL;
  }
  for (;;) {
    size_t got;
    if (len + 1u >= cap) {
      size_t next_cap = cap * 2u;
      char *next;
      if (next_cap > FMTTOOL_MAX_FILE + 1u || next_cap < cap) {
        free(buf);
        fclose(f);
        return NULL;
      }
      next = realloc(buf, next_cap);
      if (next == NULL) {
        free(buf);
        fclose(f);
        return NULL;
      }
      buf = next;
      cap = next_cap;
    }
    got = fread(buf + len, 1u, cap - len - 1u, f);
    len += got;
    if (got == 0u) {
      if (ferror(f)) {
        free(buf);
        fclose(f);
        return NULL;
      }
      break;
    }
  }
  fclose(f);
  buf[len] = '\0';
  *out_len = len;
  return buf;
}

static int parse_text(Arena *arena, const char *source, const char *text, size_t len, DeclList *out, Diag *diag) {
  TokenList toks;
  memset(&toks, 0, sizeof toks);
  memset(out, 0, sizeof *out);
  if (!lex_source(arena, source, text, len, &toks, diag)) return 0;
  return parse_source(arena, source, ORIGIN_PROGRAM, &toks, out, diag);
}

static int cmd_fixed(int argc, char **argv) {
  size_t files = 0u;
  size_t skipped = 0u;
  size_t diffs = 0u;
  int io_errs = 0;
  int i;

  for (i = 2; i < argc; i++) {
    const char *path = argv[i];
    size_t len = 0u;
    char *text = read_all(path, &len);
    Arena arena;
    Diag diag;
    DeclList d1;
    DeclList d2;
    FmtBuf t1;
    FmtBuf t2;
    const char *t1_data;
    const char *t2_data;

    if (text == NULL) {
      fprintf(stderr, "FAIL fixed io: cannot read %s\n", path);
      io_errs++;
      continue;
    }
    arena_init(&arena, FMTTOOL_ARENA_BYTES);
    diag_init(&diag);
    if (!parse_text(&arena, path, text, len, &d1, &diag)) {
      skipped++;
      arena_release(&arena);
      free(text);
      continue;
    }
    files++;
    diag_init(&diag);
    if (!fmt_source(&arena, path, text, len, &t1, &diag)) {
      fprintf(stderr, "FAIL fixed fmt1 %s: %s: %s\n", path, diag.code == NULL ? "?" : diag.code, diag.msg);
      diffs++;
      arena_release(&arena);
      free(text);
      continue;
    }
    t1_data = t1.data == NULL ? "" : t1.data;
    diag_init(&diag);
    if (!parse_text(&arena, path, t1_data, t1.len, &d2, &diag)) {
      fprintf(stderr, "FAIL fixed reparse %s: %s: %s\n", path, diag.code == NULL ? "?" : diag.code, diag.msg);
      diffs++;
      arena_release(&arena);
      free(text);
      continue;
    }
    if (!fmt_decls_equal(&d1, &d2)) {
      fprintf(stderr, "FAIL fixed ast %s: reparsed AST differs\n", path);
      diffs++;
      arena_release(&arena);
      free(text);
      continue;
    }
    diag_init(&diag);
    if (!fmt_source(&arena, path, t1_data, t1.len, &t2, &diag)) {
      fprintf(stderr, "FAIL fixed fmt2 %s: %s: %s\n", path, diag.code == NULL ? "?" : diag.code, diag.msg);
      diffs++;
      arena_release(&arena);
      free(text);
      continue;
    }
    t2_data = t2.data == NULL ? "" : t2.data;
    if (t1.len != t2.len || (t1.len > 0u && memcmp(t1_data, t2_data, t1.len) != 0)) {
      fprintf(stderr, "FAIL fixed idempotence %s: fmt(fmt(x)) != fmt(x)\n", path);
      diffs++;
    }
    arena_release(&arena);
    free(text);
  }
  printf("%zu files / %zu skipped / %zu diffs\n", files, skipped, diffs);
  return diffs == 0u && io_errs == 0 ? 0 : 1;
}

static int cmd_hints(int argc, char **argv) {
  const char *fb = check_json_hint_fallback();
  size_t checked = 0u;
  int missing = 0;
  int i;
  for (i = 2; i < argc; i++) {
    const char *h = check_json_hint(argv[i]);
    checked++;
    if (h == NULL || h[0] == '\0' || strcmp(h, fb) == 0) {
      fprintf(stderr, "FAIL hint missing for code: %s\n", argv[i]);
      missing++;
    }
  }
  printf("hints: %zu checked / %d missing\n", checked, missing);
  return missing == 0 ? 0 : 1;
}

static void check_fmt_case(const char *name, const char *input, const char *want) {
  Arena arena;
  Diag diag;
  DeclList d1;
  DeclList d2;
  FmtBuf t1;
  FmtBuf t2;
  const char *got1;
  const char *got2;
  size_t want_len = want == NULL ? 0u : strlen(want);

  arena_init(&arena, FMTTOOL_ARENA_BYTES);
  diag_init(&diag);
  if (!parse_text(&arena, name, input, strlen(input), &d1, &diag)) {
    fail_msg(name, diag.msg);
    arena_release(&arena);
    return;
  }
  diag_init(&diag);
  if (!fmt_source(&arena, name, input, strlen(input), &t1, &diag)) {
    fail_msg(name, diag.msg);
    arena_release(&arena);
    return;
  }
  got1 = t1.data == NULL ? "" : t1.data;
  if (want != NULL && (t1.len != want_len || (want_len > 0u && memcmp(got1, want, want_len) != 0))) {
    fprintf(stderr, "FAIL %s: output mismatch\n  want: [%s]\n  got:  [%s]\n", name, want, got1);
    unit_fails++;
    arena_release(&arena);
    return;
  }
  diag_init(&diag);
  if (!parse_text(&arena, name, got1, t1.len, &d2, &diag)) {
    fail_msg(name, "reparse failed");
    arena_release(&arena);
    return;
  }
  if (!fmt_decls_equal(&d1, &d2)) {
    fail_msg(name, "AST round-trip mismatch");
    arena_release(&arena);
    return;
  }
  diag_init(&diag);
  if (!fmt_source(&arena, name, got1, t1.len, &t2, &diag)) {
    fail_msg(name, "second fmt failed");
    arena_release(&arena);
    return;
  }
  got2 = t2.data == NULL ? "" : t2.data;
  if (t2.len != t1.len || (t1.len > 0u && memcmp(got1, got2, t1.len) != 0)) {
    fail_msg(name, "not a fixed point");
  }
  arena_release(&arena);
}

static void check_fmt_refusal(const char *name, const char *input, size_t len, const char *want_code) {
  Arena arena;
  Diag diag;
  FmtBuf out;

  arena_init(&arena, FMTTOOL_ARENA_BYTES);
  diag_init(&diag);
  if (fmt_source(&arena, name, input, len, &out, &diag)) {
    fail_msg(name, "expected refusal, got success");
  } else if (!diag.set || diag.code == NULL || strcmp(diag.code, want_code) != 0) {
    fprintf(stderr, "FAIL %s: want code %s, got %s\n", name, want_code, diag.code == NULL ? "NULL" : diag.code);
    unit_fails++;
  }
  arena_release(&arena);
}

static void test_fmt_terms_and_decls(void) {
  /* Empty and comment-only */
  check_fmt_case("empty", "", "");
  check_fmt_case("comment_only", "-- only a comment\n  -- another\n", "");

  /* Atoms: var, nat leading zeros, max u64, univ, ineg */
  check_fmt_case("atoms_nat",
    "def a : Nat := 007\n"
    "def b : Nat := 000\n"
    "def c : Nat := 18446744073709551615\n",
    "def a : Nat :=\n  7\n\n"
    "def b : Nat :=\n  0\n\n"
    "def c : Nat :=\n  18446744073709551615\n");

  /* Precedence L0..L5 pairs */
  check_fmt_case("univ_positions",
    "def u1 : Type 1 := Type 0\n"
    "def u2 : Type 1 := f (Type 0)\n"
    "def u3 : Type 1 := (Type 0) x\n",
    "def u1 : Type 1 :=\n  Type 0\n\n"
    "def u2 : Type 1 :=\n  f Type 0\n\n"
    "def u3 : Type 1 :=\n  Type 0 x\n");

  check_fmt_case("ineg_levels",
    "def n1 : I := ~i\n"
    "def n2 : I := ~(~i)\n"
    "def n3 : I := ~(i /\\ j)\n"
    "def n4 : I := ~(f x)\n"
    "def n5 : I := f (~i)\n"
    "def n6 : I := ~(Type 0)\n",
    "def n1 : I :=\n  ~i\n\n"
    "def n2 : I :=\n  ~~i\n\n"
    "def n3 : I :=\n  ~(i /\\ j)\n\n"
    "def n4 : I :=\n  ~(f x)\n\n"
    "def n5 : I :=\n  f ~i\n\n"
    "def n6 : I :=\n  ~Type 0\n");

  check_fmt_case("app_papp_meet_join",
    "def t1 : T := ((f x) y) (g z)\n"
    "def t2 : T := (f x) @ (g y)\n"
    "def t3 : T := (p @ i) @ (q @ j)\n"
    "def t4 : T := (p @ i) /\\ (q @ j) /\\ (r /\\ s)\n"
    "def t5 : T := (i /\\ j) \\/ (k \\/ (l \\/ m))\n"
    "def t6 : T := (i \\/ j) /\\ k\n"
    "def t7 : T := (i /\\ j) @ k\n"
    "def t8 : T := f (p @ i) (i /\\ j) (i \\/ j) (A -> B) (fun x => x)\n",
    "def t1 : T :=\n  f x y (g z)\n\n"
    "def t2 : T :=\n  f x @ g y\n\n"
    "def t3 : T :=\n  p @ i @ (q @ j)\n\n"
    "def t4 : T :=\n  p @ i /\\ q @ j /\\ (r /\\ s)\n\n"
    "def t5 : T :=\n  i /\\ j \\/ (k \\/ (l \\/ m))\n\n"
    "def t6 : T :=\n  (i \\/ j) /\\ k\n\n"
    "def t7 : T :=\n  (i /\\ j) @ k\n\n"
    "def t8 : T :=\n  f (p @ i) (i /\\ j) (i \\/ j) (A -> B) (fun x => x)\n");

  /* Pi, binder runs, unnamed arrow */
  check_fmt_case("pi_and_runs",
    "def p1 : (A -> B) -> (B -> C) -> A -> C := x\n"
    "def p2 : ((x : A) -> B) -> C := x\n"
    "def p3 : (x : A) -> (y : A) -> (z : B) -> A -> C := x\n",
    "def p1 : (A -> B) -> (B -> C) -> A -> C :=\n  x\n\n"
    "def p2 : ((x : A) -> B) -> C :=\n  x\n\n"
    "def p3 : (x y : A) -> (z : B) -> A -> C :=\n  x\n");

  /* Sigma star form, binder runs, nested diff types, arg position */
  check_fmt_case("sigma_canonical",
    "def s1 : (x : A) * B := x\n"
    "def s2 : (x : A) * (y : A) * B := x\n"
    "def s3 : Sigma (x : A) Sigma (y : B) C := x\n"
    "def s4 : f (Sigma (x : A) (g x)) := x\n"
    "def s5 : (Sigma (x : A) B) y := x\n"
    "def s6 : Sigma (x : A) ~i := x\n"
    "def s7 : Sigma (x : A) (Sigma (y : B) (g x)) := x\n",
    "def s1 : Sigma (x : A) B :=\n  x\n\n"
    "def s2 : Sigma (x y : A) B :=\n  x\n\n"
    "def s3 : Sigma (x : A) Sigma (y : B) C :=\n  x\n\n"
    "def s4 : f Sigma (x : A) (g x) :=\n  x\n\n"
    "def s5 : Sigma (x : A) B y :=\n  x\n\n"
    "def s6 : Sigma (x : A) ~i :=\n  x\n\n"
    "def s7 : (x : A) * (y : B) * g x :=\n  x\n");

  /* fun merge + system + empty system */
  check_fmt_case("fun_and_system",
    "def l1 : T := fun x => fun (y : A) => fun (z : A) => fun w => b\n"
    "def l2 : T := fun (i : I) => [ ]\n"
    "def l3 : T := fun (i : I) => [ ~i -> a, i \\/ j -> c -> d ]\n",
    "def l1 : T :=\n  fun x (y z : A) w => b\n\n"
    "def l2 : T :=\n  fun (i : I) => [ ]\n\n"
    "def l3 : T :=\n  fun (i : I) => [ ~i -> a, i \\/ j -> c -> d ]\n");

  /* All declaration forms in graft-lang */
  check_fmt_case("all_decls",
    "-- leading comment stripped\n"
    "def rec r : Nat -> Nat := fun x => x\n"
    "axiom ax : Nat\n"
    "family F (p : A) (q : A) (r : B) : Nat -> Type 0 :=\n"
    "  c1 (f : A) (g : A) : F p q r 0 [ ~i -> x, i -> y ]\n"
    "  | c2 [ ]\n"
    "and G (p : A) := g1\n"
    "cofamily Co (a : Type 0) := mkCo (obs : a)\n",
    "def rec r : Nat -> Nat :=\n  fun x => x\n\n"
    "axiom ax : Nat\n\n"
    "family F (p q : A) (r : B) : Nat -> Type 0 :=\n"
    "  c1 (f g : A) : F p q r 0 [ ~i -> x, i -> y ]\n"
    "  | c2 [ ]\n"
    "and G (p : A) :=\n  g1\n\n"
    "cofamily Co (a : Type 0) :=\n  mkCo (obs : a)\n");
}

static void test_fmt_refusals(void) {
  char *deep;
  size_t i;

  check_fmt_refusal("refuse_lex_char_sym", "def a : Nat := $\n", 17u, "LEX_CHAR");
  check_fmt_refusal("refuse_lex_char_letter_nat", "def a : Nat := 12x\n", 19u, "LEX_CHAR");
  check_fmt_refusal("refuse_lex_nat_range", "def a : Nat := 18446744073709551616\n", 36u, "LEX_NAT_RANGE");
  check_fmt_refusal("refuse_parse_expect", "def := 1\n", 9u, "PARSE_EXPECT");

  deep = malloc(2400u);
  if (deep == NULL) {
    fail_msg("refuse_parse_depth", "malloc failed");
  } else {
    size_t pos = 0u;
    memcpy(deep + pos, "def a : Nat := ", 15u);
    pos += 15u;
    for (i = 0u; i < 1010u; i++) deep[pos++] = '(';
    deep[pos++] = '0';
    for (i = 0u; i < 1010u; i++) deep[pos++] = ')';
    deep[pos++] = '\n';
    deep[pos] = '\0';
    check_fmt_refusal("refuse_parse_depth", deep, pos, "PARSE_DEPTH");
    free(deep);
  }
}

static void test_sigma_at_parse_depth(void) {
  Arena arena;
  FmtBuf input;
  arena_init(&arena, FMTTOOL_ARENA_BYTES);
  fmt_buf_init(&input, &arena);
  fmt_buf_puts(&input, "def s : ");
  for (size_t i = 0u; i < 999u; i++) {
    fmt_buf_puts(&input, i % 2u == 0u ? "(x : A) * " : "(y : B) * ");
  }
  fmt_buf_puts(&input, "F A := x\n");
  if (input.failed) {
    fail_msg("sigma_at_parse_depth", "could not build input");
  } else {
    check_fmt_case("sigma_at_parse_depth", input.data, NULL);
  }
  arena_release(&arena);
}

static void test_deep_left_spines(void) {
  const size_t N = 100000u;
  size_t cap = 32u + N * 2u;
  char *src = malloc(cap);
  size_t pos = 0u;
  size_t i;
  Arena arena;
  Diag diag;
  FmtBuf t1;
  FmtBuf t2;

  if (src == NULL) {
    fail_msg("spine_100k", "malloc failed");
    return;
  }
  memcpy(src + pos, "def s : Nat :=\n  f", 18u);
  pos += 18u;
  for (i = 0u; i < N; i++) {
    src[pos++] = ' ';
    src[pos++] = 'x';
  }
  src[pos++] = '\n';
  src[pos] = '\0';

  arena_init(&arena, FMTTOOL_ARENA_BYTES);
  diag_init(&diag);
  if (!fmt_source(&arena, "spine_100k", src, pos, &t1, &diag)) {
    fail_msg("spine_100k", diag.msg);
  } else if (t1.len != pos || memcmp(t1.data, src, pos) != 0) {
    fail_msg("spine_100k", "formatted output differs from canonical spine");
  } else {
    diag_init(&diag);
    if (!fmt_source(&arena, "spine_100k", t1.data, t1.len, &t2, &diag)
        || t2.len != t1.len || memcmp(t1.data, t2.data, t1.len) != 0) {
      fail_msg("spine_100k", "second format mismatch");
    }
  }
  arena_release(&arena);
  free(src);
}

static void check_jstr(const char *name, const char *in, const char *want) {
  Arena arena;
  FmtBuf out;
  size_t wlen = strlen(want);

  arena_init(&arena, 65536u);
  fmt_buf_init(&out, &arena);
  check_json_string(&out, in);
  if (out.failed || out.data == NULL || out.len != wlen || memcmp(out.data, want, wlen) != 0) {
    fprintf(stderr, "FAIL jstr %s: want [%s], got [%s]\n", name, want, out.data == NULL ? "NULL" : out.data);
    unit_fails++;
  }
  arena_release(&arena);
}

static void check_jstr_n(const char *name, const char *in, size_t len, const char *want) {
  Arena arena;
  FmtBuf out;
  size_t wlen = strlen(want);

  arena_init(&arena, 65536u);
  fmt_buf_init(&out, &arena);
  check_json_string_n(&out, in, len);
  if (out.failed || out.data == NULL || out.len != wlen || memcmp(out.data, want, wlen) != 0) {
    fprintf(stderr, "FAIL jstr_n %s: want [%s], got [%s]\n", name, want, out.data == NULL ? "NULL" : out.data);
    unit_fails++;
  }
  arena_release(&arena);
}

static void test_json_string_cases(void) {
  static const char NUL_BAD_UTF8[4] = {'a', '\0', (char)0xFF, 'b'};
  static const char NUL_OK_UTF8[4] = {'a', '\0', (char)0xC3, (char)0xA9};
  static const char TRUNC_BEFORE_NUL[3] = {(char)0xE2, (char)0x82, '\0'};
  static const char TRUNC_AT_LEN[3] = {(char)0xE2, (char)0x82, (char)0xAC};
  check_jstr("null", NULL, "\"\"");
  check_jstr("empty", "", "\"\"");
  check_jstr("plain", "hello world 123", "\"hello world 123\"");
  check_jstr("escapes", "a\"b\\c\nd\re\tf", "\"a\\\"b\\\\c\\nd\\re\\tf\"");
  check_jstr("ctrl", "\x01\x08\x0c\x1f", "\"\\u0001\\u0008\\u000c\\u001f\"");
  check_jstr("utf8_valid", "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80", "\"\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\"");
  check_jstr("utf8_stray_cont", "\x80", "\"\xEF\xBF\xBD\"");
  check_jstr("utf8_overlong2", "\xC0\xAF", "\"\xEF\xBF\xBD\xEF\xBF\xBD\"");
  check_jstr("utf8_overlong3", "\xE0\x80\xAF", "\"\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\"");
  check_jstr("utf8_surrogate", "\xED\xA0\x80", "\"\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\"");
  check_jstr("utf8_above_max", "\xF4\x90\x80\x80", "\"\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\"");
  check_jstr("utf8_trunc3", "ok\xE2\x82", "\"ok\xEF\xBF\xBD\xEF\xBF\xBD\"");
  check_jstr("utf8_trunc4", "\xF0\x9F\x98", "\"\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\"");
  check_jstr("utf8_ff", "\xFF", "\"\xEF\xBF\xBD\"");
  check_jstr_n("nul_bad_utf8", NUL_BAD_UTF8, 4u, "\"a\\u0000\xEF\xBF\xBD" "b\"");
  check_jstr_n("nul_ok_utf8", NUL_OK_UTF8, 4u, "\"a\\u0000\xC3\xA9\"");
  check_jstr_n("trunc_before_nul", TRUNC_BEFORE_NUL, 3u, "\"\xEF\xBF\xBD\xEF\xBF\xBD\\u0000\"");
  check_jstr_n("trunc_at_len", TRUNC_AT_LEN, 2u, "\"\xEF\xBF\xBD\xEF\xBF\xBD\"");
}

static void test_hint_table(void) {
  static const char *const ALL_CODES[] = {
    "BLOCK_ORDER", "CHECK_DEPTH", "DB", "DOMAIN_FAMILY",
    "EVAL_ARGS", "EVAL_DEPTH", "EVAL_ENTRY", "EVAL_FUEL", "EVAL_PRINT",
    "FIN_CASE", "FIN_RANGE", "FMT_DIFF", "FMT_INTERNAL",
    "GLUE_BINDER", "GLUE_BOUNDARY", "GLUE_EQUIV",
    "HCOMP_CAP", "HCOMP_UNIVERSE", "HIT_BOUNDARY", "HIT_INDEX",
    "INTERNAL", "INTERVAL_TYPE", "IO", "IO_SIZE",
    "LEX_CHAR", "LEX_NAT_RANGE", "MODEL_URL", "NAME_UNKNOWN", "OOM",
    "PARSE_DEPTH", "PARSE_EXPECT", "PATH_END", "PATH_UIP", "QUERY_SIG",
    "REFUSE_AXIOM", "REFUSE_CELL", "REFUSE_DATA", "REFUSE_KIT",
    "REFUSE_LOWER", "REFUSE_NAME", "REFUSE_PARTIAL", "REFUSE_REC",
    "REFUSE_RUNTIME_CLOSURE", "REFUSE_RUNTIME_TREE", "REFUSE_TIME", "REFUSE_TRAP",
    "SYSTEM_COVER", "SYSTEM_OVERLAP", "TRANSP_LINE",
    "TYPE_ARITY", "TYPE_INFER", "TYPE_MISMATCH", "TYPE_NOT_FUNCTION",
    "TYPE_UNIVERSE", "UNGLUE_TYPE", "USAGE"
  };
  size_t expect_n = sizeof ALL_CODES / sizeof ALL_CODES[0];
  size_t n = check_json_hint_count();
  const char *fb = check_json_hint_fallback();
  size_t i;

  if (fb == NULL || fb[0] == '\0') fail_msg("hints_fallback", "empty fallback");
  if (n != expect_n) {
    fprintf(stderr, "FAIL hints_count: want %zu, got %zu\n", expect_n, n);
    unit_fails++;
  }
  for (i = 0u; i < n; i++) {
    const char *c = check_json_hint_code_at(i);
    const char *h = check_json_hint_text_at(i);
    if (c == NULL || c[0] == '\0' || h == NULL || h[0] == '\0') {
      fail_msg("hints_nonempty", "null or empty entry");
      continue;
    }
    if (strcmp(h, fb) == 0) fail_msg("hints_not_fallback", c);
    if (strcmp(check_json_hint(c), h) != 0) fail_msg("hints_lookup", c);
    if (i + 1u < n) {
      const char *next = check_json_hint_code_at(i + 1u);
      if (next == NULL || strcmp(c, next) >= 0) {
        fail_msg("hints_sorted", c);
      }
    }
  }
  for (i = 0u; i < expect_n; i++) {
    const char *h = check_json_hint(ALL_CODES[i]);
    if (h == NULL || h[0] == '\0' || strcmp(h, fb) == 0) {
      fail_msg("hints_embedded", ALL_CODES[i]);
    }
  }
  if (strcmp(check_json_hint("NO_SUCH_CODE"), fb) != 0) fail_msg("hints_unknown", "expected fallback");
  if (strcmp(check_json_hint(""), fb) != 0) fail_msg("hints_empty_code", "expected fallback");
  if (strcmp(check_json_hint(NULL), fb) != 0) fail_msg("hints_null_code", "expected fallback");
}

static void test_check_json_run(void) {
  Arena arena;
  Diag diag;
  FmtBuf out;
  int rc;
  const char *ok_src = "def v : Size := sz0\ndef p : Path Size sz0 sz0 := refl\n";
  const char *ok_want = "{\"schema\":\"graft-check-v1\",\"ok\":true,\"counts\":{\"parsed\":2,\"typed\":2,\"laws\":1},\"diagnostics\":[]}\n";
  const char *bad_src = "def p : Path Size sz0 sz0 := refl\ndef bad : Size := termKind\n";
  const char *dup_src = "def dup : Size := sz0\ndef dup : Size := szS sz0\n";
  const char *cell_src = "def xs : List Size := nil Size\n";
  const char *trap_src = "def o : Nat := natAdd 18446744073709551615 1 fits\n";

  arena_init(&arena, FMTTOOL_ARENA_BYTES);
  diag_init(&diag);
  rc = check_json_run(&arena, CHECK_GUEST, "ok.lang", ok_src, strlen(ok_src), &out, &diag);
  if (rc != 0 || out.failed || out.len != strlen(ok_want) || memcmp(out.data, ok_want, out.len) != 0) {
    fprintf(stderr, "FAIL check_json_run ok: rc=%d got=%s\n", rc, out.data == NULL ? "NULL" : out.data);
    unit_fails++;
  }
  arena_release(&arena);

  arena_init(&arena, FMTTOOL_ARENA_BYTES);
  diag_init(&diag);
  rc = check_json_run(&arena, CHECK_GUEST, "bad.lang", bad_src, strlen(bad_src), &out, &diag);
  if (rc != 1 || out.failed || out.data == NULL
      || strstr(out.data, "\"ok\":false,\"counts\":{\"parsed\":2,\"typed\":1,\"laws\":1}") == NULL
      || strstr(out.data, "\"code\":\"TYPE_MISMATCH\",\"def\":\"bad\",\"line\":2,\"col\":1,") == NULL) {
    fprintf(stderr, "FAIL check_json_run bad: rc=%d got=%s\n", rc, out.data == NULL ? "NULL" : out.data);
    unit_fails++;
  }
  arena_release(&arena);

  /* Duplicate def points at line 2, not line 1. */
  arena_init(&arena, FMTTOOL_ARENA_BYTES);
  diag_init(&diag);
  rc = check_json_run(&arena, CHECK_GUEST, "dup.lang", dup_src, strlen(dup_src), &out, &diag);
  if (rc != 1 || out.failed || out.data == NULL
      || strstr(out.data, "\"counts\":{\"parsed\":2,\"typed\":1,\"laws\":0}") == NULL
      || strstr(out.data, "\"code\":\"REFUSE_NAME\",\"def\":\"dup\",\"line\":2,\"col\":1,") == NULL) {
    fprintf(stderr, "FAIL check_json_run dup: rc=%d got=%s\n", rc, out.data == NULL ? "NULL" : out.data);
    unit_fails++;
  }
  arena_release(&arena);

  /* Cell monad refusal (REFUSE_CELL) in guest mode. */
  arena_init(&arena, FMTTOOL_ARENA_BYTES);
  diag_init(&diag);
  rc = check_json_run(&arena, CHECK_GUEST, "cell.lang", cell_src, strlen(cell_src), &out, &diag);
  if (rc != 1 || out.failed || out.data == NULL
      || strstr(out.data, "\"code\":\"REFUSE_CELL\",\"def\":\"xs\",\"line\":1,\"col\":1,") == NULL
      || strstr(out.data, "FreeMon") == NULL) {
    fprintf(stderr, "FAIL check_json_run cell: rc=%d got=%s\n", rc, out.data == NULL ? "NULL" : out.data);
    unit_fails++;
  }
  arena_release(&arena);

  /* R1 overflow trap refusal (REFUSE_TRAP) in kit mode. */
  arena_init(&arena, FMTTOOL_ARENA_BYTES);
  diag_init(&diag);
  rc = check_json_run(&arena, CHECK_KIT, "trap.lang", trap_src, strlen(trap_src), &out, &diag);
  if (rc != 1 || out.failed || out.data == NULL
      || strstr(out.data, "\"code\":\"REFUSE_TRAP\",\"def\":\"o\",\"line\":1,\"col\":1,") == NULL) {
    fprintf(stderr, "FAIL check_json_run trap: rc=%d got=%s\n", rc, out.data == NULL ? "NULL" : out.data);
    unit_fails++;
  }
  arena_release(&arena);

  /* Lex refusal extracts exact line and col from source:line:col: prefix. */
  arena_init(&arena, FMTTOOL_ARENA_BYTES);
  diag_init(&diag);
  rc = check_json_run(&arena, CHECK_GUEST, "lex:name.lang", "def x : Nat := $\n", 17u, &out, &diag);
  if (rc != 1 || out.failed || out.data == NULL
      || strstr(out.data, "\"ok\":false,\"counts\":{\"parsed\":0,\"typed\":0,\"laws\":0}") == NULL
      || strstr(out.data, "\"code\":\"LEX_CHAR\",\"def\":\"\",\"line\":1,\"col\":16,") == NULL) {
    fprintf(stderr, "FAIL check_json_run lex: rc=%d got=%s\n", rc, out.data == NULL ? "NULL" : out.data);
    unit_fails++;
  }
  arena_release(&arena);
}

static int cmd_unit(void) {
  test_fmt_terms_and_decls();
  test_fmt_refusals();
  test_sigma_at_parse_depth();
  test_deep_left_spines();
  test_json_string_cases();
  test_hint_table();
  test_check_json_run();
  if (unit_fails == 0) {
    puts("fmttool unit: ok");
    return 0;
  }
  fprintf(stderr, "fmttool unit: %d failures\n", unit_fails);
  return 1;
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "unit") == 0) {
    return cmd_unit();
  }
  if (argc >= 3 && strcmp(argv[1], "fixed") == 0) {
    return cmd_fixed(argc, argv);
  }
  if (argc >= 3 && strcmp(argv[1], "hints") == 0) {
    return cmd_hints(argc, argv);
  }
  fputs("usage: fmttool unit\n       fmttool fixed FILE...\n       fmttool hints CODE...\n", stderr);
  return 2;
}
