/* The ES module back end (S7 U2). It writes one standalone ES module from an
   IrProgram.

   Values and operations:
   - Each value is an unsigned 64-bit BigInt (`...n` literals).
   - ADD and MUL wrap modulo 2^64 via BigInt.asUintN(64, ...).
   - SUB truncates at 0n. ADD_CARRY, EQ, LE return 0n or 1n.
   - DIV uses `d === 0n ? x : x / d` (mirroring wasm.c `b | (b == 0)`) and MOD
     uses `d === 0n ? 0n : x % d` (Q-S7-2 (a)).
   - Heap: `const nl_heap = new BigUint64Array(W)`, W >= 1, with word-indexed
     bump pointer `nl_top` reset to 0n on each entry call. `nl_load` defaults
     out-of-range reads with `?? 0n`; `nl_store` bound-checks against `nl_cap`.
   - Entry ABI (Q-S7-1 (a)): one exported function per entry. Parameters are
     normalized to 64-bit unsigned BigInt without throwing. Entries with a Flag
     parameter return `[status, value]`: a Flag argument > 1n returns `[1n, 0n]`
     without running the body, else `[0n, result]`. Entries without a Flag
     parameter return one BigInt. No `throw` anywhere. */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "esm.h"

#define ESM_DEPTH_MAX 200u

/* The uses of a program: bit K for IrOp K, then ALLOC, LOAD, PARAM. */
enum { USE_ALLOC = 256, USE_LOAD = 512, USE_PARAM = 1024 };

typedef struct {
  FILE *out;
  FILE *err;
  unsigned uses;
  int pair;
} Writer;

static int put(Writer *w, const char *text) {
  return fputs(text, w->out) != EOF;
}

static int indent(Writer *w, unsigned level) {
  unsigned k;
  int ok = 1;
  for (k = 0; k < level && ok; k++) ok = put(w, "  ");
  return ok;
}

static int deep(Writer *w) {
  fprintf(w->err, "langc: ESM_DEPTH: -: the IR nests deeper than %u levels\n", ESM_DEPTH_MAX);
  return 0;
}

static unsigned expr_uses(const IrExpr *e, unsigned depth) {
  if (e == NULL || depth > ESM_DEPTH_MAX) return 0;
  switch (e->kind) {
    case IR_EXPR_CONST:
    case IR_EXPR_LOCAL:
      return 0;
    case IR_EXPR_BINARY:
      return (1u << (unsigned)e->op) | expr_uses(e->left, depth + 1u) | expr_uses(e->right, depth + 1u);
    case IR_EXPR_LOAD:
      return USE_LOAD | expr_uses(e->left, depth + 1u);
  }
  return 0;
}

static unsigned block_uses(const IrBlock *b, unsigned depth);

static unsigned stmt_uses(const IrStmt *st, unsigned depth) {
  size_t k;
  unsigned u = expr_uses(st->expr, depth + 1u);
  if (depth > ESM_DEPTH_MAX) return 0;
  switch (st->kind) {
    case IR_STMT_SET:
    case IR_STMT_RETURN:
      return u;
    case IR_STMT_ALLOC:
      for (k = 0; k < st->field_count; k++) u |= expr_uses(st->fields[k], depth + 1u);
      return u | USE_ALLOC;
    case IR_STMT_IF:
      return u | block_uses(&st->body, depth + 1u) | block_uses(&st->otherwise, depth + 1u);
    case IR_STMT_SWITCH:
      for (k = 0; k < st->arm_count; k++) u |= block_uses(&st->arms[k], depth + 1u);
      return u;
    case IR_STMT_REPEAT:
    case IR_STMT_WHILE:
      return u | block_uses(&st->body, depth + 1u);
  }
  return u;
}

static unsigned block_uses(const IrBlock *b, unsigned depth) {
  size_t i;
  unsigned u = 0;
  for (i = 0; i < b->count && depth <= ESM_DEPTH_MAX; i++) u |= stmt_uses(b->items[i], depth + 1u);
  return u;
}

static const char *helper(IrOp op) {
  switch (op) {
    case IR_OP_ADD:
      return "nl_add";
    case IR_OP_SUB:
      return "nl_sub";
    case IR_OP_MUL:
      return "nl_mul";
    case IR_OP_EQ:
      return "nl_eq";
    case IR_OP_LE:
      return "nl_le";
    case IR_OP_ADD_CARRY:
      return "nl_carry";
    case IR_OP_DIV:
      return "nl_div";
    case IR_OP_MOD:
      return "nl_mod";
  }
  return NULL;
}

static int emit_expr(Writer *w, const IrExpr *e, unsigned depth) {
  const char *h;
  if (depth > ESM_DEPTH_MAX) return deep(w);
  switch (e->kind) {
    case IR_EXPR_CONST:
      return fprintf(w->out, "%" PRIu64 "n", e->value) > 0;
    case IR_EXPR_LOCAL:
      return fprintf(w->out, "v%" PRIu32, e->local) > 0;
    case IR_EXPR_BINARY:
      h = helper(e->op);
      return h != NULL && fprintf(w->out, "%s(", h) > 0 && emit_expr(w, e->left, depth + 1u) && put(w, ", ") &&
             emit_expr(w, e->right, depth + 1u) && put(w, ")");
    case IR_EXPR_LOAD:
      return put(w, "nl_load(") && emit_expr(w, e->left, depth + 1u) &&
             fprintf(w->out, ", %" PRIu32 "n)", e->field) > 0;
  }
  return 0;
}

static int emit_block(Writer *w, const IrBlock *b, unsigned level, unsigned depth);

static int emit_alloc(Writer *w, const IrStmt *st, unsigned level, unsigned depth) {
  size_t k;
  int ok = indent(w, level) && fprintf(w->out, "nl_a = nl_alloc(%" PRIu64 "n);\n", (uint64_t)st->field_count) > 0;
  for (k = 0; k < st->field_count && ok; k++) {
    ok = indent(w, level) && fprintf(w->out, "nl_store(nl_a, %" PRIu64 "n, ", (uint64_t)k) > 0 &&
         emit_expr(w, st->fields[k], depth + 1u) && put(w, ");\n");
  }
  return ok && indent(w, level) && fprintf(w->out, "v%" PRIu32 " = nl_a;\n", st->local) > 0;
}

/* Arm k for the value kn; the last arm is default, so any value >= (n - 1)n
   runs it. With no arm, nothing runs. */
static int emit_switch(Writer *w, const IrStmt *st, unsigned level, unsigned depth) {
  size_t k;
  size_t n = st->arm_count;
  int ok;
  if (n == 0) return 1;
  ok = indent(w, level) && put(w, "switch (") && emit_expr(w, st->expr, depth + 1u) && put(w, ") {\n");
  for (k = 0; k < n && ok; k++) {
    ok = indent(w, level + 1u) &&
         (k + 1u < n ? fprintf(w->out, "case %" PRIu64 "n: {\n", (uint64_t)k) > 0 : put(w, "default: {\n")) &&
         emit_block(w, &st->arms[k], level + 2u, depth + 1u) && indent(w, level + 2u) && put(w, "break;\n") &&
         indent(w, level + 1u) && put(w, "}\n");
  }
  return ok && indent(w, level) && put(w, "}\n");
}

static int emit_loop(Writer *w, const IrStmt *st, int is_while, unsigned level, unsigned depth) {
  int ok = indent(w, level) && fprintf(w->out, "v%" PRIu32 " = ", st->counter) > 0 &&
           emit_expr(w, st->expr, depth + 1u) && put(w, ";\n") && indent(w, level) &&
           fprintf(w->out, "while (v%" PRIu32 " !== 0n", st->counter) > 0 &&
           (!is_while || fprintf(w->out, " && v%" PRIu32 " !== 0n", st->local) > 0);
  return ok && put(w, ") {\n") && emit_block(w, &st->body, level + 1u, depth + 1u) && indent(w, level + 1u) &&
         fprintf(w->out, "v%" PRIu32 " = v%" PRIu32 " - 1n;\n", st->counter, st->counter) > 0 && indent(w, level) &&
         put(w, "}\n");
}

static int emit_stmt(Writer *w, const IrStmt *st, unsigned level, unsigned depth) {
  if (depth > ESM_DEPTH_MAX) return deep(w);
  switch (st->kind) {
    case IR_STMT_SET:
      return indent(w, level) && fprintf(w->out, "v%" PRIu32 " = ", st->local) > 0 &&
             emit_expr(w, st->expr, depth + 1u) && put(w, ";\n");
    case IR_STMT_ALLOC:
      return emit_alloc(w, st, level, depth);
    case IR_STMT_IF:
      return indent(w, level) && put(w, "if (") && emit_expr(w, st->expr, depth + 1u) && put(w, " !== 0n) {\n") &&
             emit_block(w, &st->body, level + 1u, depth + 1u) && indent(w, level) && put(w, "} else {\n") &&
             emit_block(w, &st->otherwise, level + 1u, depth + 1u) && indent(w, level) && put(w, "}\n");
    case IR_STMT_SWITCH:
      return emit_switch(w, st, level, depth);
    case IR_STMT_REPEAT:
      return emit_loop(w, st, 0, level, depth);
    case IR_STMT_WHILE:
      return emit_loop(w, st, 1, level, depth);
    case IR_STMT_RETURN:
      return indent(w, level) && put(w, w->pair ? "return [0n, " : "return ") &&
             emit_expr(w, st->expr, depth + 1u) && put(w, w->pair ? "];\n" : ";\n");
  }
  return 0;
}

static int emit_block(Writer *w, const IrBlock *b, unsigned level, unsigned depth) {
  size_t i;
  int ok = depth <= ESM_DEPTH_MAX || deep(w);
  for (i = 0; i < b->count && ok; i++) ok = emit_stmt(w, b->items[i], level, depth + 1u);
  return ok;
}

static int helper_def(Writer *w, IrOp op, const char *text) {
  return (w->uses & (1u << (unsigned)op)) == 0 || put(w, text);
}

static int emit_prelude(Writer *w, uint64_t words) {
  unsigned u = w->uses;
  return put(w, "/* Generated by langc --esm (S7). BigInt words, total. */\n") &&
         ((u & USE_PARAM) == 0 ||
          put(w, "\nfunction nl_word(x) {\n"
                 "  if (typeof x === \"bigint\") return BigInt.asUintN(64, x);\n"
                 "  if (typeof x === \"number\" && Number.isSafeInteger(x)) return BigInt.asUintN(64, BigInt(x));\n"
                 "  return 0n;\n"
                 "}\n")) &&
         ((u & (USE_ALLOC | USE_LOAD)) == 0 ||
          fprintf(w->out, "\nconst nl_heap = new BigUint64Array(%" PRIu64 ");\n", words) > 0) &&
         ((u & USE_ALLOC) == 0 ||
          put(w, "const nl_cap = BigInt(nl_heap.length);\n"
                 "let nl_top = 0n;\nlet nl_a = 0n;\n\n"
                 "function nl_alloc(n) {\n  const a = nl_top;\n  nl_top = nl_top + n;\n  return a;\n}\n\n"
                 "function nl_store(a, k, v) {\n"
                 "  const i = a + k;\n"
                 "  if (0n <= i && i < nl_cap) {\n"
                 "    nl_heap[Number(i)] = v;\n"
                 "  }\n"
                 "}\n")) &&
         ((u & USE_LOAD) == 0 ||
          put(w, "\nfunction nl_load(a, k) {\n  return nl_heap[Number(a + k)] ?? 0n;\n}\n")) &&
         helper_def(w, IR_OP_ADD,
                    "\nfunction nl_add(a, b) {\n  return BigInt.asUintN(64, a + b);\n}\n") &&
         helper_def(w, IR_OP_SUB,
                    "\nfunction nl_sub(a, b) {\n  return a >= b ? a - b : 0n;\n}\n") &&
         helper_def(w, IR_OP_MUL,
                    "\nfunction nl_mul(a, b) {\n  return BigInt.asUintN(64, a * b);\n}\n") &&
         helper_def(w, IR_OP_EQ,
                    "\nfunction nl_eq(a, b) {\n  return a === b ? 1n : 0n;\n}\n") &&
         helper_def(w, IR_OP_LE,
                    "\nfunction nl_le(a, b) {\n  return a <= b ? 1n : 0n;\n}\n") &&
         helper_def(w, IR_OP_ADD_CARRY,
                    "\nfunction nl_carry(a, b) {\n  return BigInt.asUintN(64, a + b) < a ? 1n : 0n;\n}\n") &&
         helper_def(w, IR_OP_DIV,
                    "\nfunction nl_div(x, d) {\n  return d === 0n ? x : x / d;\n}\n") &&
         helper_def(w, IR_OP_MOD,
                    "\nfunction nl_mod(x, d) {\n  return d === 0n ? 0n : x % d;\n}\n");
}

static int is_js_reserved(const char *s) {
  static const char *const RESERVED[] = {
      "BigInt",      "BigUint64Array", "Error",      "Function", "JSON",      "Number",   "arguments",
      "await",       "break",          "case",       "catch",    "class",     "const",    "continue",
      "debugger",    "default",        "delete",     "do",       "else",      "enum",     "eval",
      "export",      "extends",        "false",      "finally",  "for",       "function", "if",
      "implements",  "import",         "in",         "instanceof", "interface", "let",    "new",
      "null",        "package",        "private",    "protected", "public",   "return",   "static",
      "super",       "switch",         "this",       "throw",    "true",      "try",      "typeof",
      "var",         "void",           "while",      "with",     "yield",
  };
  size_t i;
  for (i = 0; i < sizeof RESERVED / sizeof RESERVED[0]; i++) {
    if (strcmp(s, RESERVED[i]) == 0) return 1;
  }
  return 0;
}

static int is_js_ident(const char *s) {
  const char *p = s;
  if (s == NULL || s[0] == '\0') return 0;
  if (s[0] == 'n' && s[1] == 'l' && s[2] == '_') return 0;
  if (!((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z') || s[0] == '_')) return 0;
  for (p = s + 1; *p != '\0'; p++) {
    if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_')) return 0;
  }
  return !is_js_reserved(s);
}

static int put_js_string(Writer *w, const char *name) {
  int ok = put(w, "\"");
  for (; *name != '\0' && ok; name++) {
    unsigned c = (unsigned char)*name;
    ok = (c >= 0x20u && c < 0x7Fu && c != '"' && c != '\\') ? fputc((int)c, w->out) != EOF
                                                             : fprintf(w->out, "\\u%04x", c) > 0;
  }
  return ok && put(w, "\"");
}

/* 1 when the entry has a Flag parameter: it returns [status, value] (Q-S7-1 (a)). */
static int entry_pair(const IrFunc *fn) {
  size_t k;
  int pair = 0;
  for (k = 0; k < fn->param_count; k++) pair = pair || fn->params[k] != IR_SCALAR_NAT;
  return pair;
}

static int emit_entry(Writer *w, const IrFunc *fn, size_t index) {
  uint32_t k;
  int direct = is_js_ident(fn->name);
  int ok = direct ? fprintf(w->out, "\nexport function %s(", fn->name) > 0
                  : fprintf(w->out, "\nfunction nl_e%" PRIu64 "(", (uint64_t)index) > 0;
  w->pair = entry_pair(fn);
  for (k = 0; k < fn->param_count && ok; k++) ok = fprintf(w->out, "%sa%" PRIu32, k == 0 ? "" : ", ", k) > 0;
  ok = ok && put(w, ") {\n");
  for (k = 0; k < fn->param_count && ok; k++)
    ok = fprintf(w->out, "  let v%" PRIu32 " = nl_word(a%" PRIu32 ");\n", k, k) > 0;
  for (k = (uint32_t)fn->param_count; k < fn->local_count && ok; k++)
    ok = fprintf(w->out, "  let v%" PRIu32 " = 0n;\n", k) > 0;
  ok = ok && ((w->uses & USE_ALLOC) == 0 || put(w, "  nl_top = 0n;\n"));
  for (k = 0; k < fn->param_count && ok; k++) {
    ok = fn->params[k] == IR_SCALAR_NAT ||
         fprintf(w->out, "  if (1n < v%" PRIu32 ") {\n    return [1n, 0n];\n  }\n", k) > 0;
  }
  ok = ok && emit_block(w, &fn->body, 1u, 0) &&
       put(w, w->pair ? "  return [0n, 0n];\n}\n" : "  return 0n;\n}\n");
  if (ok && !direct) {
    ok = fprintf(w->out, "export { nl_e%" PRIu64 " as ", (uint64_t)index) > 0 && put_js_string(w, fn->name) &&
         put(w, " };\n");
  }
  return ok;
}

int esm_write(const IrProgram *prog, FILE *out, FILE *err) {
  Writer w = {out, err, 0, 0};
  uint64_t words = 1;
  size_t i;
  int ok;
  for (i = 0; i < prog->func_count; i++) {
    w.uses |= block_uses(&prog->funcs[i].body, 0);
    if (prog->funcs[i].param_count > 0) w.uses |= USE_PARAM;
    words = prog->funcs[i].heap_words > words ? prog->funcs[i].heap_words : words;
  }
  ok = emit_prelude(&w, words);
  for (i = 0; i < prog->func_count && ok; i++) ok = emit_entry(&w, &prog->funcs[i], i);
  if (!ok && ferror(out)) fputs("langc: IO: -: cannot write the ES module\n", err);
  return ok;
}
