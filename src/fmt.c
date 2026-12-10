/* Canonical surface syntax printer (S10 U1, Q-S10-1 (a)). See src/fmt.h.
   Pure C99, TinyCC clean, exhaustive enum switches, iterative on left spines. */
#include "fmt.h"

#include <stdlib.h>
#include <string.h>

#include "front/lexer.h"
#include "front/parser.h"

#define FMT_BUF_INIT_CAP 256u
#define FMT_SPINE_STACK 64u

typedef enum {
  FMT_L0_TERM = 0,
  FMT_L1_JOIN = 1,
  FMT_L2_MEET = 2,
  FMT_L3_PAPP = 3,
  FMT_L4_APP = 4,
  FMT_L5_ATOM = 5
} FmtLevel;

void fmt_buf_init(FmtBuf *b, Arena *arena) {
  b->arena = arena;
  b->data = NULL;
  b->len = 0u;
  b->cap = 0u;
  b->failed = 0;
}

static int fmt_buf_grow(FmtBuf *b, size_t need) {
  size_t new_cap;
  char *next;
  if (b->failed) return 0;
  if (b->arena == NULL) {
    b->failed = 1;
    return 0;
  }
  if (need <= b->cap) return 1;
  new_cap = b->cap == 0u ? FMT_BUF_INIT_CAP : b->cap;
  while (new_cap < need) {
    if (new_cap > SIZE_MAX / 2u) {
      new_cap = need;
      break;
    }
    new_cap *= 2u;
  }
  next = arena_alloc(b->arena, new_cap);
  if (next == NULL) {
    b->failed = 1;
    return 0;
  }
  if (b->len > 0u && b->data != NULL) {
    memcpy(next, b->data, b->len);
  }
  next[b->len] = '\0';
  b->data = next;
  b->cap = new_cap;
  return 1;
}

void fmt_buf_put(FmtBuf *b, const char *text, size_t len) {
  if (b->failed || len == 0u) return;
  if (text == NULL) {
    b->failed = 1;
    return;
  }
  if (len > SIZE_MAX - b->len - 1u) {
    b->failed = 1;
    return;
  }
  if (!fmt_buf_grow(b, b->len + len + 1u)) return;
  memcpy(b->data + b->len, text, len);
  b->len += len;
  b->data[b->len] = '\0';
}

void fmt_buf_puts(FmtBuf *b, const char *text) {
  if (text != NULL) fmt_buf_put(b, text, strlen(text));
}

void fmt_buf_u64(FmtBuf *b, uint64_t value) {
  char digits[24];
  size_t n = 0u;
  if (value == 0u) {
    fmt_buf_put(b, "0", 1u);
    return;
  }
  while (value > 0u) {
    digits[n++] = (char)('0' + (value % 10u));
    value /= 10u;
  }
  while (n > 0u) {
    n--;
    fmt_buf_put(b, &digits[n], 1u);
  }
}

static int str_equal(const char *a, const char *b) {
  if (a == b) return 1;
  if (a == NULL || b == NULL) return 0;
  return strcmp(a, b) == 0;
}

int fmt_term_equal(const Term *a, const Term *b) {
  for (;;) {
    if (a == b) return 1;
    if (a == NULL || b == NULL) return 0;
    if (a->kind != b->kind) return 0;
    switch (a->kind) {
      case TERM_VAR:
        return str_equal(a->name, b->name);
      case TERM_NAT:
      case TERM_UNIV:
        return a->nat == b->nat;
      case TERM_INEG:
        a = a->left;
        b = b->left;
        continue;
      case TERM_APP:
      case TERM_PAPP:
      case TERM_IMEET:
      case TERM_IJOIN:
        if (!fmt_term_equal(a->right, b->right)) return 0;
        a = a->left;
        b = b->left;
        continue;
      case TERM_LAM:
      case TERM_PI:
      case TERM_SIGMA:
        if (!str_equal(a->name, b->name)) return 0;
        if (!fmt_term_equal(a->left, b->left)) return 0;
        a = a->right;
        b = b->right;
        continue;
      case TERM_SYSTEM:
      case TERM_BRANCH:
        if (!fmt_term_equal(a->left, b->left)) return 0;
        a = a->right;
        b = b->right;
        continue;
    }
  }
}

static int field_equal(const Field *a, const Field *b) {
  return str_equal(a->name, b->name)
      && fmt_term_equal(a->type, b->type);
}

static int fields_equal(const Field *a, size_t ac, const Field *b, size_t bc) {
  size_t i;
  if (ac != bc) return 0;
  for (i = 0u; i < ac; i++) {
    if (!field_equal(&a[i], &b[i])) return 0;
  }
  return 1;
}

static int ctor_equal(const Ctor *a, const Ctor *b) {
  return str_equal(a->name, b->name)
      && fields_equal(a->fields, a->field_count, b->fields, b->field_count)
      && fmt_term_equal(a->result, b->result)
      && fmt_term_equal(a->boundary, b->boundary);
}

static int decl_equal(const Decl *a, const Decl *b) {
  size_t i;
  if (a->kind != b->kind || a->origin != b->origin) return 0;
  if (a->is_rec != b->is_rec) return 0;
  if (a->block_first != b->block_first || a->block_count != b->block_count) return 0;
  if (!str_equal(a->name, b->name)) return 0;
  if (!fmt_term_equal(a->type, b->type)) return 0;
  if (!fmt_term_equal(a->body, b->body)) return 0;
  if (!fields_equal(a->params, a->param_count, b->params, b->param_count)) return 0;
  if (!fmt_term_equal(a->index, b->index)) return 0;
  if (a->ctor_count != b->ctor_count) return 0;
  for (i = 0u; i < a->ctor_count; i++) {
    if (!ctor_equal(&a->ctors[i], &b->ctors[i])) return 0;
  }
  return 1;
}

int fmt_decls_equal(const DeclList *a, const DeclList *b) {
  size_t i;
  if (a == b) return 1;
  if (a == NULL || b == NULL) return 0;
  if (a->count != b->count) return 0;
  for (i = 0u; i < a->count; i++) {
    if (!decl_equal(&a->items[i], &b->items[i])) return 0;
  }
  return 1;
}

static FmtLevel term_level(TermKind kind) {
  switch (kind) {
    case TERM_LAM:
    case TERM_PI:
    case TERM_BRANCH:
      return FMT_L0_TERM;
    case TERM_IJOIN:
      return FMT_L1_JOIN;
    case TERM_IMEET:
      return FMT_L2_MEET;
    case TERM_PAPP:
      return FMT_L3_PAPP;
    case TERM_APP:
      return FMT_L4_APP;
    case TERM_VAR:
    case TERM_NAT:
    case TERM_UNIV:
    case TERM_SIGMA:
    case TERM_INEG:
    case TERM_SYSTEM:
      return FMT_L5_ATOM;
  }
  return FMT_L0_TERM;
}

static const char *chain_sep(TermKind kind) {
  switch (kind) {
    case TERM_APP:
      return " ";
    case TERM_PAPP:
      return " @ ";
    case TERM_IMEET:
      return " /\\ ";
    case TERM_IJOIN:
      return " \\/ ";
    case TERM_VAR:
    case TERM_NAT:
    case TERM_LAM:
    case TERM_PI:
    case TERM_SIGMA:
    case TERM_UNIV:
    case TERM_INEG:
    case TERM_SYSTEM:
    case TERM_BRANCH:
      return " ";
  }
  return " ";
}

static void fmt_term(FmtBuf *out, const Term *t, FmtLevel min_level);

static void fmt_system(FmtBuf *out, const Term *sys) {
  const Term *cur = sys;
  int first = 1;
  if (out->failed) return;
  if (cur == NULL || cur->kind != TERM_SYSTEM || cur->left == NULL) {
    fmt_buf_puts(out, "[ ]");
    return;
  }
  fmt_buf_puts(out, "[ ");
  while (cur != NULL && cur->kind == TERM_SYSTEM && cur->left != NULL) {
    const Term *br = cur->left;
    if (!first) fmt_buf_puts(out, ", ");
    first = 0;
    fmt_term(out, br->left, FMT_L1_JOIN);
    fmt_buf_puts(out, " -> ");
    fmt_term(out, br->right, FMT_L0_TERM);
    cur = cur->right;
  }
  fmt_buf_puts(out, " ]");
}

static void fmt_left_spine(FmtBuf *out, const Term *t, TermKind kind, FmtLevel lvl) {
  const Term *small[FMT_SPINE_STACK];
  const Term **rhs = small;
  const Term *cur = t;
  const char *sep = chain_sep(kind);
  FmtLevel rhs_level = (FmtLevel)((int)lvl + 1);
  size_t n = 0u;
  size_t k;
  size_t i;

  while (cur != NULL && cur->kind == kind) {
    n++;
    cur = cur->left;
  }
  if (n > FMT_SPINE_STACK) {
    if (n > SIZE_MAX / sizeof *rhs) {
      out->failed = 1;
      return;
    }
    rhs = malloc(n * sizeof *rhs);
    if (rhs == NULL) {
      out->failed = 1;
      return;
    }
  }
  k = n;
  for (const Term *p = t; k > 0u; p = p->left) {
    rhs[--k] = p->right;
  }
  fmt_term(out, cur, lvl);
  for (i = 0u; i < n && !out->failed; i++) {
    fmt_buf_puts(out, sep);
    fmt_term(out, rhs[i], rhs_level);
  }
  if (rhs != small) free(rhs);
}

static void fmt_lam(FmtBuf *out, const Term *t) {
  const Term *cur = t;
  fmt_buf_puts(out, "fun");
  while (cur != NULL && cur->kind == TERM_LAM && !out->failed) {
    if (cur->left == NULL) {
      fmt_buf_put(out, " ", 1u);
      fmt_buf_puts(out, cur->name);
      cur = cur->right;
    } else {
      const Term *ty = cur->left;
      fmt_buf_puts(out, " (");
      fmt_buf_puts(out, cur->name);
      cur = cur->right;
      while (cur != NULL && cur->kind == TERM_LAM && cur->left != NULL && fmt_term_equal(cur->left, ty)) {
        fmt_buf_put(out, " ", 1u);
        fmt_buf_puts(out, cur->name);
        cur = cur->right;
      }
      fmt_buf_puts(out, " : ");
      fmt_term(out, ty, FMT_L0_TERM);
      fmt_buf_put(out, ")", 1u);
    }
  }
  fmt_buf_puts(out, " => ");
  if (cur != NULL && cur->kind == TERM_SYSTEM) {
    fmt_system(out, cur);
  } else {
    fmt_term(out, cur, FMT_L0_TERM);
  }
}

static void fmt_pi(FmtBuf *out, const Term *t) {
  const Term *cur = t;
  while (cur != NULL && cur->kind == TERM_PI && !out->failed) {
    if (cur->name == NULL) {
      fmt_term(out, cur->left, FMT_L1_JOIN);
      fmt_buf_puts(out, " -> ");
      cur = cur->right;
    } else {
      const Term *ty = cur->left;
      fmt_buf_put(out, "(", 1u);
      fmt_buf_puts(out, cur->name);
      cur = cur->right;
      while (cur != NULL && cur->kind == TERM_PI && cur->name != NULL && fmt_term_equal(cur->left, ty)) {
        fmt_buf_put(out, " ", 1u);
        fmt_buf_puts(out, cur->name);
        cur = cur->right;
      }
      fmt_buf_puts(out, " : ");
      fmt_term(out, ty, FMT_L0_TERM);
      fmt_buf_puts(out, ") -> ");
    }
  }
  fmt_term(out, cur, FMT_L0_TERM);
}

static void fmt_sigma(FmtBuf *out, const Term *t, FmtLevel min_level) {
  const Term *cur = t;
  int infix = 0;
  if (min_level == FMT_L0_TERM) {
    const Term *body = t->right;
    while (body != NULL && body->kind == TERM_SIGMA) body = body->right;
    /* Star syntax accepts a full term after the binders without parentheses. */
    infix = body != NULL && term_level(body->kind) < FMT_L5_ATOM;
  }
  while (cur != NULL && cur->kind == TERM_SIGMA && !out->failed) {
    const Term *ty = cur->left;
    fmt_buf_puts(out, infix ? "(" : "Sigma (");
    fmt_buf_puts(out, cur->name);
    cur = cur->right;
    while (cur != NULL && cur->kind == TERM_SIGMA && fmt_term_equal(cur->left, ty)) {
      fmt_buf_put(out, " ", 1u);
      fmt_buf_puts(out, cur->name);
      cur = cur->right;
    }
    fmt_buf_puts(out, " : ");
    fmt_term(out, ty, FMT_L0_TERM);
    fmt_buf_puts(out, infix ? ") * " : ") ");
  }
  fmt_term(out, cur, infix ? FMT_L0_TERM : FMT_L5_ATOM);
}

static void fmt_term(FmtBuf *out, const Term *t, FmtLevel min_level) {
  FmtLevel lvl;
  int parens;
  if (out->failed || t == NULL) return;
  lvl = term_level(t->kind);
  parens = (int)lvl < (int)min_level;
  if (parens) fmt_buf_put(out, "(", 1u);
  switch (t->kind) {
    case TERM_VAR:
      fmt_buf_puts(out, t->name);
      break;
    case TERM_NAT:
      fmt_buf_u64(out, t->nat);
      break;
    case TERM_UNIV:
      fmt_buf_puts(out, "Type ");
      fmt_buf_u64(out, t->nat);
      break;
    case TERM_INEG:
      fmt_buf_put(out, "~", 1u);
      fmt_term(out, t->left, FMT_L5_ATOM);
      break;
    case TERM_APP:
    case TERM_PAPP:
    case TERM_IMEET:
    case TERM_IJOIN:
      fmt_left_spine(out, t, t->kind, lvl);
      break;
    case TERM_LAM:
      fmt_lam(out, t);
      break;
    case TERM_PI:
      fmt_pi(out, t);
      break;
    case TERM_SIGMA:
      fmt_sigma(out, t, min_level);
      break;
    case TERM_SYSTEM:
      fmt_system(out, t);
      break;
    case TERM_BRANCH:
      fmt_term(out, t->left, FMT_L1_JOIN);
      fmt_buf_puts(out, " -> ");
      fmt_term(out, t->right, FMT_L0_TERM);
      break;
  }
  if (parens) fmt_buf_put(out, ")", 1u);
}

static void fmt_fields(FmtBuf *out, const Field *fields, size_t count) {
  size_t i = 0u;
  while (i < count && !out->failed) {
    size_t j = i + 1u;
    while (j < count && fmt_term_equal(fields[j].type, fields[i].type)) {
      j++;
    }
    fmt_buf_puts(out, " (");
    fmt_buf_puts(out, fields[i].name);
    for (size_t k = i + 1u; k < j; k++) {
      fmt_buf_put(out, " ", 1u);
      fmt_buf_puts(out, fields[k].name);
    }
    fmt_buf_puts(out, " : ");
    fmt_term(out, fields[i].type, FMT_L0_TERM);
    fmt_buf_put(out, ")", 1u);
    i = j;
  }
}

static void fmt_family(FmtBuf *out, const Decl *d, int is_and) {
  size_t i;
  if (is_and) {
    fmt_buf_puts(out, "and ");
  } else if (d->kind == DECL_COFAMILY) {
    fmt_buf_puts(out, "cofamily ");
  } else {
    fmt_buf_puts(out, "family ");
  }
  fmt_buf_puts(out, d->name);
  fmt_fields(out, d->params, d->param_count);
  if (d->index != NULL) {
    fmt_buf_puts(out, " : ");
    fmt_term(out, d->index, FMT_L0_TERM);
  }
  fmt_buf_puts(out, " :=\n");
  for (i = 0u; i < d->ctor_count && !out->failed; i++) {
    const Ctor *c = &d->ctors[i];
    fmt_buf_puts(out, i == 0u ? "  " : "  | ");
    fmt_buf_puts(out, c->name);
    fmt_fields(out, c->fields, c->field_count);
    if (c->result != NULL) {
      fmt_buf_puts(out, " : ");
      fmt_term(out, c->result, FMT_L0_TERM);
    }
    if (c->boundary != NULL) {
      fmt_buf_put(out, " ", 1u);
      fmt_system(out, c->boundary);
    }
    fmt_buf_put(out, "\n", 1u);
  }
}

static void fmt_decl(FmtBuf *out, const Decl *d, size_t index) {
  int is_and = d->block_first < index;
  if (index > 0u && !is_and) {
    fmt_buf_put(out, "\n", 1u);
  }
  switch (d->kind) {
    case DECL_DEF:
      fmt_buf_puts(out, "def ");
      if (d->is_rec) fmt_buf_puts(out, "rec ");
      fmt_buf_puts(out, d->name);
      fmt_buf_puts(out, " : ");
      fmt_term(out, d->type, FMT_L0_TERM);
      fmt_buf_puts(out, " :=\n  ");
      fmt_term(out, d->body, FMT_L0_TERM);
      fmt_buf_put(out, "\n", 1u);
      break;
    case DECL_AXIOM:
      fmt_buf_puts(out, "axiom ");
      fmt_buf_puts(out, d->name);
      fmt_buf_puts(out, " : ");
      fmt_term(out, d->type, FMT_L0_TERM);
      fmt_buf_put(out, "\n", 1u);
      break;
    case DECL_FAMILY:
    case DECL_COFAMILY:
      fmt_family(out, d, is_and);
      break;
  }
}

int fmt_decls(const DeclList *list, FmtBuf *out, Diag *diag) {
  size_t i;
  if (list == NULL || out == NULL) {
    return diag_fail(diag, "INTERNAL", NULL, "null formatter argument");
  }
  for (i = 0u; i < list->count && !out->failed; i++) {
    fmt_decl(out, &list->items[i], i);
  }
  if (out->failed) {
    return diag_fail(diag, "OOM", NULL, "out of memory");
  }
  return 1;
}

int fmt_source(Arena *arena, const char *source, const char *text, size_t len, FmtBuf *out, Diag *diag) {
  Arena scratch;
  Arena rt_scratch;
  TokenList toks;
  DeclList decls;
  TokenList rt_toks;
  DeclList rt_decls;
  Diag rt_diag;
  const char *rt_text;
  size_t rt_len;
  int ok;
  if (arena == NULL || out == NULL) {
    return diag_fail(diag, "INTERNAL", NULL, "null formatter argument");
  }
  memset(&toks, 0, sizeof toks);
  memset(&decls, 0, sizeof decls);
  fmt_buf_init(out, arena);
  arena_init(&scratch, arena->limit_bytes);
  if (!lex_source(&scratch, source, text, len, &toks, diag)
      || !parse_source(&scratch, source, ORIGIN_PROGRAM, &toks, &decls, diag)
      || !fmt_decls(&decls, out, diag)) {
    arena_release(&scratch);
    return 0;
  }
  memset(&rt_toks, 0, sizeof rt_toks);
  memset(&rt_decls, 0, sizeof rt_decls);
  diag_init(&rt_diag);
  rt_text = out->data != NULL ? out->data : "";
  rt_len = out->len;
  arena_init(&rt_scratch, arena->limit_bytes);
  ok = lex_source(&rt_scratch, source, rt_text, rt_len, &rt_toks, &rt_diag)
    && parse_source(&rt_scratch, source, ORIGIN_PROGRAM, &rt_toks, &rt_decls, &rt_diag);
  if (!ok) {
    int is_oom = rt_diag.code != NULL && strcmp(rt_diag.code, "OOM") == 0;
    arena_release(&rt_scratch);
    arena_release(&scratch);
    if (is_oom) return diag_fail(diag, "OOM", NULL, "out of memory");
    return diag_fail(diag, "FMT_INTERNAL", NULL, "formatted output failed AST round-trip");
  }
  ok = fmt_decls_equal(&decls, &rt_decls);
  arena_release(&rt_scratch);
  arena_release(&scratch);
  if (!ok) {
    return diag_fail(diag, "FMT_INTERNAL", NULL, "formatted output changed the syntax tree");
  }
  return 1;
}
