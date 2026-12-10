/* The export printer (S3 U3). See export.h. Tags: tree.c (encoding 1). */
#define _POSIX_C_SOURCE 200809L
#include "db/export.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "db/store.h"
#include "db/tree.h"

#define EX_HASH_BYTES 32u

enum {
  EX_NONE = 0x00, EX_VAR = 0x01, EX_DEF = 0x02, EX_ITEM = 0x03, EX_NAT = 0x04,
  EX_UNIV = 0x05, EX_LAM = 0x06, EX_PI = 0x07, EX_SIGMA = 0x08, EX_APP = 0x09,
  EX_OP = 0x0a, EX_PLAM = 0x0b, EX_PAPP = 0x0c, EX_PATHP = 0x0d, EX_IZERO = 0x0e,
  EX_IONE = 0x0f, EX_INEG = 0x10, EX_IMEET = 0x11, EX_IJOIN = 0x12
};

enum {
  EX_OP_FAMILY = 1, EX_OP_CTOR = 2, EX_OP_PROJ = 3, EX_OP_FOLD = 4,
  EX_OP_CARRIER = 5, EX_OP_PLAIN = 6, EX_OP_ELIM = 7
};

/* The print levels, loosest first (survey Q4). */
enum { EX_LV_TERM, EX_LV_JOIN, EX_LV_MEET, EX_LV_PAPP, EX_LV_APP, EX_LV_ATOM };

typedef struct ExNode ExNode;
struct ExNode {
  unsigned tag;
  unsigned sub;
  unsigned carrier;
  uint64_t num; /* VAR index, NAT, UNIV level, PROJ field */
  const unsigned char *hash; /* DEF: 32 bytes in the arena */
  const char *name; /* ITEM, OP */
  const ExNode *a;
  const ExNode *b;
  const ExNode **args;
  uint32_t argc;
};

typedef struct {
  Arena *arena;
  const unsigned char *bytes;
  size_t len;
  size_t pos;
  unsigned depth;
  int failed;
  int oom;
} ExReader;

typedef struct {
  char *text;
  size_t len;
  size_t cap;
  int failed;
} ExBuf;

typedef struct {
  const char *name;
  const unsigned char *hash;
} ExName;

typedef struct {
  const unsigned char *hash;
  const ExNode *term;
  const ExNode *type;
  int emitted;
} ExDef;

typedef struct {
  const Machine *m;
  CheckMode mode;
  Arena *arena;
  const ExName *names;
  uint32_t name_count;
  const unsigned char *keep;
  uint32_t keep_count;
  ExBuf *out;
  const char **binders;
  uint32_t depth;
  uint32_t binder_cap;
  const ExNode *root_term;
  const ExNode *root_type;
  const char *shape; /* the refused shape */
  int in_type;
  int oom;
} ExPrinter;

/* Keywords, reserved names, time words (check.c:424) and interval builtins. */
static const char *const EX_WORDS[] = {
  "def", "rec", "fun", "family", "axiom", "Type", "Sigma", "and", "cofamily",
  "Bool", "Text", "Prop", "SProp", "now", "block", "timestamp", "time",
  "clock", "epoch", "I", "i0", "i1", "Path", "PathP"
};

/* Guest PLAIN ops whose Core args match their surface args (special-cased ops
   like hcomp, Glue, glue, unglue, Nat are handled in ex_op_print). */
static const char *const EX_PLAIN_OK[] = {
  "Sum", "Unit", "Prod", "Option", "I", "unit", "either", "inl", "inr", "pair",
  "first", "second", "some", "none", "option", "len", "witness", "payload",
  "pack", "transp", "Real", "realZero", "realFromSize", "realNeg", "realLe",
  "realSquash", "Vec", "vecZero", "vecFill", "vecAxis", "vecAt", "vecSquash",
  "sim", "embedNorm", "top_k", "apply", "codeOn", "codeOff", "rewriteEntries",
  "realBits", "vecBits"
};

/* Kit-only PLAIN ops whose Core args match their surface args. */
static const char *const EX_KIT_PLAIN_OK[] = {
  "Nat", "Flag", "List", "Fin", "finAdd", "finNeg", "flagYes", "flagNo",
  "nil", "cons", "unfold", "natAdd", "natMul", "AddFits", "MulFits", "fits",
  "addFits", "mulFits", "natSub", "natEq", "natLe", "flagIf", "realOf",
  "natDiv", "natMod", "NonZero", "nonZero", "nonZeroValue"
};

/* ---- decoder ---- */

static unsigned ex_byte(ExReader *r) {
  if (r->failed || r->pos >= r->len) {
    r->failed = 1;
    return 0;
  }
  return r->bytes[r->pos++];
}

static uint64_t ex_leb(ExReader *r) {
  uint64_t value = 0;
  unsigned shift = 0;
  unsigned b = 0x80u;
  while ((b & 0x80u) != 0 && !r->failed && shift < 64u) {
    b = ex_byte(r);
    if (r->failed) return 0;
    if (shift == 63u && b > 1u) {
      r->failed = 1;
      return 0;
    }
    value |= (uint64_t)(b & 0x7fu) << shift;
    if ((b & 0x80u) == 0u) {
      if (shift > 0u && b == 0u) {
        r->failed = 1;
        return 0;
      }
      return value;
    }
    if (shift >= 63u) {
      r->failed = 1;
      return 0;
    }
    shift += 7u;
  }
  r->failed = 1;
  return 0;
}

static uint64_t ex_be64(ExReader *r) {
  uint64_t value = 0;
  unsigned i;
  for (i = 0; i < 8u; i++) value = (value << 8) | ex_byte(r);
  return value;
}

static int ex_room(ExReader *r, uint64_t n) {
  r->failed |= n > (uint64_t)(r->len - r->pos);
  return !r->failed;
}

static const char *ex_text_field(ExReader *r) {
  uint64_t n = ex_leb(r);
  const char *text = NULL;
  if (!ex_room(r, n)) return NULL;
  if (n > 0u && memchr(r->bytes + r->pos, 0, (size_t)n) != NULL) {
    r->failed = 1;
    return NULL;
  }
  text = arena_strndup(r->arena, (const char *)r->bytes + r->pos, (size_t)n);
  r->pos += (size_t)n;
  if (text == NULL) {
    r->oom = 1;
    r->failed = 1;
  }
  return text;
}

static const unsigned char *ex_hash_field(ExReader *r) {
  const unsigned char *h = r->bytes + r->pos;
  if (!ex_room(r, EX_HASH_BYTES)) return NULL;
  r->pos += EX_HASH_BYTES;
  return h;
}

static const ExNode *ex_node(ExReader *r, int allow_none);

/* LEB argc, then the args. Each arg takes at least one byte. */
static void ex_args(ExReader *r, ExNode *n) {
  uint64_t count = ex_leb(r);
  uint32_t i;
  if (!ex_room(r, count) || count > (uint64_t)UINT32_MAX) {
    r->failed = 1;
    return;
  }
  n->argc = (uint32_t)count;
  n->args = count == 0 ? NULL : arena_alloc(r->arena, sizeof *n->args * (size_t)count);
  if (count != 0 && n->args == NULL) {
    r->oom = 1;
    r->failed = 1;
    return;
  }
  for (i = 0; i < n->argc && !r->failed; i++) n->args[i] = ex_node(r, 1);
}

static void ex_ends(ExReader *r, ExNode *n) {
  uint64_t count = ex_leb(r);
  if (r->failed || count != 2u || !ex_room(r, 2u)) {
    r->failed = 1;
    return;
  }
  n->argc = 2u;
  n->args = arena_alloc(r->arena, sizeof *n->args * 2u);
  if (n->args == NULL) {
    r->oom = 1;
    r->failed = 1;
    return;
  }
  n->args[0] = ex_node(r, 0);
  n->args[1] = ex_node(r, 0);
}

static void ex_op(ExReader *r, ExNode *n) {
  n->sub = ex_byte(r);
  switch (n->sub) {
    case EX_OP_FAMILY:
    case EX_OP_CTOR:
    case EX_OP_FOLD:
    case EX_OP_PLAIN:
    case EX_OP_ELIM:
      n->name = ex_text_field(r);
      break;
    case EX_OP_PROJ:
      n->name = ex_text_field(r);
      n->num = ex_leb(r);
      break;
    case EX_OP_CARRIER:
      n->name = ex_text_field(r);
      n->carrier = ex_byte(r);
      if (n->carrier < 1u || n->carrier > 3u) r->failed = 1;
      break;
    default:
      r->failed = 1;
      return;
  }
  ex_args(r, n);
}

static void ex_fields(ExReader *r, ExNode *n) {
  switch (n->tag) {
    case EX_VAR: n->num = ex_leb(r); return;
    case EX_DEF: n->hash = ex_hash_field(r); return;
    case EX_ITEM: n->name = ex_text_field(r); return;
    case EX_NAT:
    case EX_UNIV: n->num = ex_be64(r); return;
    case EX_LAM:
      n->a = ex_node(r, 1);
      n->b = ex_node(r, 0);
      return;
    case EX_PLAM:
      if (r->depth >= TREE_MAX_DEPTH || ex_byte(r) != EX_NONE) {
        r->failed = 1;
        return;
      }
      n->a = NULL;
      n->b = ex_node(r, 0);
      return;
    case EX_PI:
    case EX_SIGMA:
    case EX_APP:
    case EX_IMEET:
    case EX_IJOIN:
      n->a = ex_node(r, 0);
      n->b = ex_node(r, 0);
      return;
    case EX_INEG: n->a = ex_node(r, 0); return;
    case EX_OP: ex_op(r, n); return;
    case EX_PAPP:
      n->a = ex_node(r, 0);
      n->b = ex_node(r, 0);
      ex_ends(r, n);
      return;
    case EX_PATHP:
      if (r->depth >= TREE_MAX_DEPTH || ex_byte(r) != EX_NONE) {
        r->failed = 1;
        return;
      }
      n->a = NULL;
      n->b = ex_node(r, 0);
      ex_ends(r, n);
      return;
    case EX_IZERO:
    case EX_IONE: return;
    default: r->failed = 1; return;
  }
}

/* NULL for the absent tag (only when allow_none); NULL with r->failed set on a bad tree. */
static const ExNode *ex_node(ExReader *r, int allow_none) {
  unsigned tag;
  ExNode *n = NULL;
  if (r->failed || r->depth >= TREE_MAX_DEPTH) {
    r->failed = 1;
    return NULL;
  }
  tag = ex_byte(r);
  if (r->failed) return NULL;
  if (tag == EX_NONE) {
    if (!allow_none) r->failed = 1;
    return NULL;
  }
  n = arena_alloc(r->arena, sizeof *n);
  if (n == NULL) {
    r->oom = 1;
    r->failed = 1;
    return NULL;
  }
  memset(n, 0, sizeof *n);
  n->tag = tag;
  r->depth++;
  ex_fields(r, n);
  r->depth--;
  return r->failed ? NULL : n;
}

static const ExNode *ex_decode(Arena *arena, const void *blob, int size, int *rc_out) {
  ExReader r;
  unsigned char *copy;
  const ExNode *root = NULL;
  if (blob == NULL || size <= 0) {
    if (rc_out != NULL) *rc_out = SQLITE_CORRUPT;
    return NULL;
  }
  copy = arena_alloc(arena, (size_t)size);
  if (copy == NULL) {
    if (rc_out != NULL) *rc_out = SQLITE_NOMEM;
    return NULL;
  }
  memcpy(copy, blob, (size_t)size);
  memset(&r, 0, sizeof r);
  r.arena = arena;
  r.bytes = copy;
  r.len = (size_t)size;
  root = ex_node(&r, 0);
  if (!r.failed && r.pos == r.len && root != NULL) {
    if (rc_out != NULL) *rc_out = SQLITE_OK;
    return root;
  }
  if (rc_out != NULL) *rc_out = r.oom ? SQLITE_NOMEM : SQLITE_CORRUPT;
  return NULL;
}

/* ---- output buffer ---- */

static int ex_grow(ExBuf *b, size_t want) {
  size_t cap = b->cap == 0 ? 256u : b->cap;
  char *grown = NULL;
  if (want <= b->cap) return 1;
  while (cap < want) {
    if (cap > SIZE_MAX / 2u) {
      b->failed = 1;
      return 0;
    }
    cap *= 2u;
  }
  grown = realloc(b->text, cap);
  b->failed |= grown == NULL;
  b->text = grown == NULL ? b->text : grown;
  b->cap = grown == NULL ? b->cap : cap;
  return grown != NULL;
}

static void ex_put(ExBuf *b, const char *s) {
  size_t n = strlen(s);
  if (b->failed) return;
  if (n > SIZE_MAX - b->len - 1u || !ex_grow(b, b->len + n + 1u)) {
    b->failed = 1;
    return;
  }
  memcpy(b->text + b->len, s, n + 1u);
  b->len += n;
}

/* ---- names ---- */

static int ex_same(const char *a, const char *b) {
  return a != NULL && b != NULL && strcmp(a, b) == 0;
}

static int ex_in_tree(const ExNode *n, const char *name) {
  uint32_t i;
  int hit = 0;
  if (n == NULL) return 0;
  hit = ex_same(n->name, name) || ex_in_tree(n->a, name) || ex_in_tree(n->b, name);
  for (i = 0; i < n->argc && !hit; i++) hit = ex_in_tree(n->args[i], name);
  return hit;
}

static int ex_ctor_has(const CtorInfo *c, const char *name) {
  uint32_t j;
  int hit = ex_same(c->name, name);
  for (j = 0; j < c->field_count && !hit; j++) hit = ex_same(c->fields[j].name, name);
  return hit;
}

static int ex_machine_has(const Machine *m, const char *name) {
  uint32_t i;
  int hit = 0;
  for (i = 0; i < m->def_count && !hit; i++) hit = ex_same(m->defs[i].name, name);
  for (i = 0; i < m->family_count && !hit; i++) hit = ex_same(m->families[i].name, name);
  for (i = 0; i < m->ctor_count && !hit; i++) hit = ex_ctor_has(&m->ctors[i], name);
  return hit;
}

static int ex_program_has(const Machine *m, const char *name) {
  uint32_t i;
  for (i = 0; i < m->def_count; i++) {
    if (m->defs[i].origin == ORIGIN_PROGRAM && ex_same(m->defs[i].name, name)) return 1;
  }
  return 0;
}

static int ex_kept(const unsigned char *keep, uint32_t keep_count, const unsigned char *hash) {
  uint32_t i;
  int hit = keep == NULL;
  for (i = 0; i < keep_count && !hit; i++)
    hit = memcmp(keep + (size_t)i * EX_HASH_BYTES, hash, EX_HASH_BYTES) == 0;
  return hit;
}

/* Locals resolve first (check.c:2704): a binder name must not hide a name
   that the def uses, an active enclosing binder, or a word of the lexer/checker. */
static int ex_taken(const ExPrinter *p, const char *name) {
  size_t i;
  int hit = 0;
  for (i = 0; i < sizeof EX_WORDS / sizeof EX_WORDS[0] && !hit; i++) hit = ex_same(EX_WORDS[i], name);
  for (i = 0; i < p->name_count && !hit; i++) hit = ex_same(p->names[i].name, name);
  for (i = 0; i < p->depth && !hit; i++) hit = ex_same(p->binders[i], name);
  return hit || ex_machine_has(p->m, name) || ex_in_tree(p->root_term, name) || ex_in_tree(p->root_type, name);
}

static const char *ex_fresh(ExPrinter *p) {
  static const char letters[] = "xyzw";
  char text[64];
  size_t i;
  uint32_t k;
  const char *copy = NULL;
  for (i = 0; i < 4u; i++) {
    snprintf(text, sizeof text, "%c%u", letters[i], (unsigned)p->depth);
    if (!ex_taken(p, text)) {
      copy = arena_strndup(p->arena, text, strlen(text));
      if (copy == NULL) p->oom = 1;
      return copy;
    }
  }
  for (k = 0; ; k++) {
    snprintf(text, sizeof text, "v%u_%u", (unsigned)p->depth, (unsigned)k);
    if (!ex_taken(p, text)) {
      copy = arena_strndup(p->arena, text, strlen(text));
      if (copy == NULL) p->oom = 1;
      return copy;
    }
  }
}

static const char *ex_name_of(const ExPrinter *p, const unsigned char *hash) {
  uint32_t i;
  if (p->keep != NULL) {
    for (i = 0; i < p->name_count; i++) {
      if (memcmp(p->names[i].hash, hash, EX_HASH_BYTES) == 0
          && ex_program_has(p->m, p->names[i].name))
        return p->names[i].name;
    }
    if (!ex_kept(p->keep, p->keep_count, hash)) return NULL;
    for (i = 0; i < p->name_count; i++) {
      if (memcmp(p->names[i].hash, hash, EX_HASH_BYTES) == 0) return p->names[i].name;
    }
    return NULL;
  }
  for (i = 0; i < p->name_count; i++) {
    if (memcmp(p->names[i].hash, hash, EX_HASH_BYTES) == 0) return p->names[i].name;
  }
  return NULL;
}

static int ex_plain_ok(CheckMode mode, const char *name) {
  size_t i;
  for (i = 0; i < sizeof EX_PLAIN_OK / sizeof EX_PLAIN_OK[0]; i++) {
    if (ex_same(EX_PLAIN_OK[i], name)) return 1;
  }
  if (mode == CHECK_KIT) {
    for (i = 0; i < sizeof EX_KIT_PLAIN_OK / sizeof EX_KIT_PLAIN_OK[0]; i++) {
      if (ex_same(EX_KIT_PLAIN_OK[i], name)) return 1;
    }
  }
  return 0;
}

/* Checks shallowly (not descending into nested EX_PATHP) whether N contains
   EX_OP_PLAIN "Nat". */
static int ex_shallow_has_nat(const ExNode *n) {
  uint32_t i;
  if (n == NULL || n->tag == EX_PATHP) return 0;
  if (n->tag == EX_OP && n->sub == EX_OP_PLAIN && ex_same(n->name, "Nat")) return 1;
  if (ex_shallow_has_nat(n->a) || ex_shallow_has_nat(n->b)) return 1;
  for (i = 0; i < n->argc; i++) {
    if (ex_shallow_has_nat(n->args[i])) return 1;
  }
  return 0;
}

/* Checks shallowly (not descending into nested EX_PATHP) whether N contains
   any EX_DEF or EX_ITEM whose unfolding by rule_path would change hashes or
   drop refs. */
static int ex_shallow_has_ref(const ExNode *n) {
  uint32_t i;
  if (n == NULL || n->tag == EX_PATHP) return 0;
  if (n->tag == EX_DEF || n->tag == EX_ITEM) return 1;
  if (ex_shallow_has_ref(n->a) || ex_shallow_has_ref(n->b)) return 1;
  for (i = 0; i < n->argc; i++) {
    if (ex_shallow_has_ref(n->args[i])) return 1;
  }
  return 0;
}

/* ---- printer ---- */

static int ex_refuse(ExPrinter *p, const char *shape) {
  p->shape = p->shape == NULL ? shape : p->shape;
  return 0;
}

static int ex_refuse_op(ExPrinter *p, const char *what, const char *name) {
  char text[128];
  const char *copy;
  snprintf(text, sizeof text, "%s %s", what, name == NULL ? "?" : name);
  copy = arena_strndup(p->arena, text, strlen(text));
  if (copy == NULL) {
    p->oom = 1;
    return ex_refuse(p, "no memory");
  }
  return ex_refuse(p, copy);
}

static int ex_text(ExPrinter *p, const char *s) {
  ex_put(p->out, s);
  if (p->out->failed) {
    p->oom = 1;
    return 0;
  }
  return 1;
}

static int ex_push(ExPrinter *p, const char *name) {
  if (name == NULL || p->depth >= p->binder_cap) return ex_refuse(p, "no fresh binder name");
  p->binders[p->depth++] = name;
  return 1;
}

static int ex_pop(ExPrinter *p, int ok) {
  p->depth -= ok && p->depth > 0 ? 1u : 0u;
  return ok;
}

static int ex_uses(const ExNode *n, uint64_t k) {
  uint32_t i;
  int hit = 0;
  if (n == NULL) return 0;
  switch (n->tag) {
    case EX_VAR: return n->num == k;
    case EX_LAM:
    case EX_PI:
    case EX_SIGMA:
    case EX_PLAM:
    case EX_PATHP:
      hit = ex_uses(n->a, k) || ex_uses(n->b, k + 1u);
      break;
    default:
      hit = ex_uses(n->a, k) || ex_uses(n->b, k);
      break;
  }
  for (i = 0; i < n->argc && !hit; i++) hit = ex_uses(n->args[i], k);
  return hit;
}

static int ex_level(const ExNode *n) {
  switch (n->tag) {
    case EX_LAM:
    case EX_PLAM:
    case EX_PI: return EX_LV_TERM;
    case EX_IJOIN: return EX_LV_JOIN;
    case EX_IMEET: return EX_LV_MEET;
    case EX_PAPP: return EX_LV_PAPP;
    case EX_APP:
    case EX_UNIV:
    case EX_SIGMA:
    case EX_PATHP: return EX_LV_APP;
    case EX_OP: return n->argc == 0 ? EX_LV_ATOM : EX_LV_APP;
    default: return EX_LV_ATOM;
  }
}

static int ex_print(ExPrinter *p, const ExNode *n, int need, int checked);

/* A head must infer: a bare fun with no binder type does not (check.c:3023),
   and a domain-family fold cannot appear at an EX_APP head because parser
   parentheses erase and rule_fold requires exact arity on family folds.
   EX_PLAM always prints `fun (i : I) => ...` and infers cleanly. */
static int ex_head(ExPrinter *p, const ExNode *n, int need) {
  if (n != NULL && n->tag == EX_LAM && n->a == NULL)
    return ex_refuse(p, "fun with no binder type at a head");
  if (n != NULL && n->tag == EX_OP && n->sub == EX_OP_FOLD
      && !ex_same(n->name, "Nat") && !ex_same(n->name, "List"))
    return ex_refuse(p, "family fold at a head");
  return ex_print(p, n, need, 0);
}

/* `(NAME : A)` where A is checked by check_type (infer mode: hint = NULL). */
static int ex_binder(ExPrinter *p, const char *name, const ExNode *a) {
  return ex_text(p, "(") && ex_text(p, name) && ex_text(p, " : ") && ex_print(p, a, EX_LV_TERM, 0) && ex_text(p, ")");
}

static int ex_lam(ExPrinter *p, const ExNode *n, int checked) {
  const char *name;
  int ok;
  if (n->a == NULL && !checked)
    return ex_refuse(p, "fun with no binder type in infer position");
  name = ex_fresh(p);
  if (name == NULL) return ex_refuse(p, "no memory");
  ok = ex_text(p, "fun ");
  ok = ok && (n->a == NULL ? ex_text(p, name) : ex_binder(p, name, n->a));
  ok = ok && ex_text(p, " => ") && ex_push(p, name);
  return ex_pop(p, ok && ex_print(p, n->b, EX_LV_TERM, checked));
}

static int ex_plam(ExPrinter *p, const ExNode *n, int checked) {
  const char *name;
  int ok;
  if (n->a != NULL) return ex_refuse(p, "Path lambda with a binder type");
  if (checked && n->b != NULL && n->b->tag == EX_OP && n->b->sub == EX_OP_PLAIN
      && (ex_same(n->b->name, "realVal") || ex_same(n->b->name, "vecVal")))
    return ex_text(p, "refl");
  name = ex_fresh(p);
  if (name == NULL) return ex_refuse(p, "no memory");
  ok = ex_text(p, "fun (") && ex_text(p, name) && ex_text(p, " : I) => ") && ex_push(p, name);
  return ex_pop(p, ok && ex_print(p, n->b, EX_LV_TERM, checked));
}

static int ex_pi(ExPrinter *p, const ExNode *n) {
  const char *name = ex_fresh(p);
  int ok;
  if (name == NULL) return ex_refuse(p, "no memory");
  ok = ex_uses(n->b, 0) ? ex_binder(p, name, n->a) : ex_print(p, n->a, EX_LV_JOIN, 0);
  ok = ok && ex_text(p, " -> ") && ex_push(p, name);
  return ex_pop(p, ok && ex_print(p, n->b, EX_LV_TERM, 0));
}

static int ex_sigma(ExPrinter *p, const ExNode *n) {
  const char *name = ex_fresh(p);
  int ok;
  if (name == NULL) return ex_refuse(p, "no memory");
  ok = ex_text(p, "Sigma ") && ex_binder(p, name, n->a) && ex_text(p, " ") && ex_push(p, name);
  return ex_pop(p, ok && ex_print(p, n->b, EX_LV_ATOM, 0));
}

/* PATHP: a absent, b the line under the binder, args the two ends. When in
   guest mode and the constant line shallowly contains OP_NAT (produced by
   rule_path on OpPos) with no shallow EX_DEF/EX_ITEM that rule_path would
   unfold, print `Path` so rule_path re-quotes OpPos back to OP_NAT with the
   exact same hash. Otherwise print `PathP (fun i => ...)`. */
static int ex_pathp(ExPrinter *p, const ExNode *n) {
  const char *name;
  int ok = n->a == NULL && n->argc == 2u ? 1 : ex_refuse(p, "PathP with a binder type");
  if (!ok) return 0;
  if (p->mode == CHECK_GUEST && !ex_uses(n->b, 0)
      && ex_shallow_has_nat(n->b) && !ex_shallow_has_ref(n->b)) {
    int saved_in_type = p->in_type;
    p->in_type = 1;
    ok = ex_text(p, "Path ") && ex_push(p, "");
    ok = ex_pop(p, ok && ex_print(p, n->b, EX_LV_ATOM, 0));
    p->in_type = saved_in_type;
    return ok && ex_text(p, " ") && ex_print(p, n->args[0], EX_LV_ATOM, 1)
        && ex_text(p, " ") && ex_print(p, n->args[1], EX_LV_ATOM, 1);
  }
  name = ex_fresh(p);
  if (name == NULL) return ex_refuse(p, "no memory");
  ok = ex_text(p, "PathP (fun ") && ex_text(p, name) && ex_text(p, " => ") && ex_push(p, name);
  ok = ex_pop(p, ok && ex_print(p, n->b, EX_LV_TERM, 0)) && ex_text(p, ") ");
  return ok && ex_print(p, n->args[0], EX_LV_ATOM, 1) && ex_text(p, " ") && ex_print(p, n->args[1], EX_LV_ATOM, 1);
}

static const FamilyInfo *ex_family_named(const Machine *m, const char *name) {
  uint32_t i;
  for (i = 0; i < m->family_count; i++) {
    if (ex_same(m->families[i].name, name)) return &m->families[i];
  }
  return NULL;
}

static const CtorInfo *ex_ctor_named(const Machine *m, const char *name) {
  uint32_t i;
  for (i = 0; i < m->ctor_count; i++) {
    if (ex_same(m->ctors[i].name, name)) return &m->ctors[i];
  }
  return NULL;
}

static const CtorInfo *ex_ctor_with_field(const Machine *m, const char *field) {
  uint32_t i;
  uint32_t j;
  for (i = 0; i < m->ctor_count; i++) {
    for (j = 0; j < m->ctors[i].field_count; j++) {
      if (ex_same(m->ctors[i].fields[j].name, field)) return &m->ctors[i];
    }
  }
  return NULL;
}

/* PROJ: the field name; find_known takes the first ctor with that field
   name (check.c:2597-2607), so a shared name refuses. */
static int ex_proj_word(ExPrinter *p, const ExNode *n) {
  const CtorInfo *c = ex_ctor_named(p->m, n->name);
  const char *field = c != NULL && n->num < c->field_count ? c->fields[n->num].name : NULL;
  int ok = field != NULL && ex_ctor_with_field(p->m, field) == c;
  return ok ? ex_text(p, field) : ex_refuse_op(p, "projection of", n->name);
}

/* Prints an OP_SYSTEM node as `(fun (i : I) => [ k -> t, ... ])` (hcomp) or
   `(fun (_ : I) => [ k -> t, ... ])` (Glue and glue). Keys print in the outer
   context; each branch body prints under the single shared tube binder. */
static int ex_system(ExPrinter *p, const ExNode *sys, int glue) {
  const char *name;
  uint32_t k;
  int ok;
  if (sys == NULL || sys->tag != EX_OP || sys->sub != EX_OP_PLAIN
      || !ex_same(sys->name, "system") || (sys->argc % 2u) != 0u)
    return ex_refuse(p, "bad system");
  name = glue ? "_" : ex_fresh(p);
  if (name == NULL) return ex_refuse(p, "no memory");
  ok = ex_text(p, "(fun (") && ex_text(p, name) && ex_text(p, " : I) => [");
  for (k = 0; ok && k < sys->argc; k += 2u) {
    const ExNode *br = sys->args[k + 1u];
    if (br == NULL || br->tag != EX_PLAM || br->a != NULL)
      return ex_refuse(p, "bad system branch");
    ok = ex_text(p, k == 0u ? " " : ", ")
        && ex_print(p, sys->args[k], EX_LV_TERM, 1)
        && ex_text(p, " -> ")
        && ex_push(p, name);
    ok = ex_pop(p, ok && ex_print(p, br->b, EX_LV_TERM, 1));
  }
  return ok && ex_text(p, " ])");
}

/* Prints a transp line argument: check_line allows a lambda over I whose body
   is checked via check_type (infer mode: checked = 0). */
static int ex_transp_line(ExPrinter *p, const ExNode *n) {
  if (n == NULL) return ex_refuse(p, "absent child");
  if (n->tag == EX_PLAM) {
    const char *name;
    int ok;
    if (n->a != NULL) return ex_refuse(p, "Path lambda with a binder type");
    name = ex_fresh(p);
    if (name == NULL) return ex_refuse(p, "no memory");
    ok = ex_text(p, "(fun (") && ex_text(p, name) && ex_text(p, " : I) => ") && ex_push(p, name);
    return ex_pop(p, ok && ex_print(p, n->b, EX_LV_TERM, 0)) && ex_text(p, ")");
  }
  if (n->tag == EX_LAM) {
    const char *name = ex_fresh(p);
    int ok;
    if (name == NULL) return ex_refuse(p, "no memory");
    ok = ex_text(p, "(fun ") && (n->a == NULL ? ex_text(p, name) : ex_binder(p, name, n->a))
        && ex_text(p, " => ") && ex_push(p, name);
    return ex_pop(p, ok && ex_print(p, n->b, EX_LV_TERM, 0)) && ex_text(p, ")");
  }
  return ex_print(p, n, EX_LV_ATOM, 0);
}

/* Prints an elim bare motive with BARE_LEFT bare binders, then check_type
   (checked = 0) on the motive body. */
static int ex_elim_motive_inner(ExPrinter *p, const ExNode *n, uint32_t bare_left) {
  if (n == NULL) return ex_refuse(p, "absent child");
  if (bare_left > 0u && n->tag == EX_LAM) {
    const char *name = ex_fresh(p);
    int ok;
    if (name == NULL) return ex_refuse(p, "no memory");
    ok = ex_text(p, "fun ") && (n->a == NULL ? ex_text(p, name) : ex_binder(p, name, n->a))
        && ex_text(p, " => ") && ex_push(p, name);
    return ex_pop(p, ok && ex_elim_motive_inner(p, n->b, bare_left - 1u));
  }
  return ex_print(p, n, EX_LV_TERM, 0);
}

static int ex_fold_print(ExPrinter *p, const ExNode *n, int checked) {
  if (ex_same(n->name, "Nat") || (p->mode == CHECK_KIT && ex_same(n->name, "List"))) {
    if (n->argc != 3u) return ex_refuse_op(p, "fold of", n->name);
    return ex_text(p, "fold ")
        && ex_print(p, n->args[0], EX_LV_ATOM, 1) && ex_text(p, " ")
        && ex_print(p, n->args[1], EX_LV_ATOM, checked) && ex_text(p, " ")
        && ex_print(p, n->args[2], EX_LV_ATOM, 0);
  }
  if (ex_same(n->name, "List"))
    return ex_refuse_op(p, "fold of", n->name);
  {
    const FamilyInfo *f = ex_family_named(p->m, n->name);
    uint32_t i;
    int ok;
    if (f == NULL) return ex_refuse_op(p, "fold of family", n->name);
    if (f->block_count <= 1u) {
      const CtorInfo *c0;
      if (n->argc != f->ctor_count + 2u || f->ctor_count == 0u)
        return ex_refuse_op(p, "fold of family", n->name);
      c0 = &p->m->ctors[f->first_ctor];
      if (!checked && (c0->field_count > 0u || c0->interval_count > 0u))
        return ex_refuse_op(p, "fold without type hint on", n->name);
      ok = ex_text(p, "fold");
      for (i = 0; ok && i < f->ctor_count; i++) {
        int c_checked = i == 0u ? checked : 1;
        ok = ex_text(p, " ") && ex_print(p, n->args[i], EX_LV_ATOM, c_checked);
      }
      return ok && ex_text(p, " ") && ex_print(p, n->args[f->ctor_count + 1u], EX_LV_ATOM, 0);
    } else {
      uint32_t b = f->block_count;
      uint32_t total;
      if (n->argc < b + 2u) return ex_refuse_op(p, "fold of family", n->name);
      total = n->argc - b - 2u;
      ok = ex_text(p, "fold");
      for (i = 0; ok && i < b; i++)
        ok = ex_text(p, " ") && ex_print(p, n->args[total + i], EX_LV_ATOM, 0);
      for (i = 0; ok && i < total; i++)
        ok = ex_text(p, " ") && ex_print(p, n->args[i], EX_LV_ATOM, 1);
      return ok && ex_text(p, " ") && ex_print(p, n->args[total + b + 1u], EX_LV_ATOM, 0);
    }
  }
}

static int ex_plain_check_only(const char *name) {
  return ex_same(name, "inl") || ex_same(name, "inr") || ex_same(name, "none")
      || ex_same(name, "nil") || ex_same(name, "pack") || ex_same(name, "unfold")
      || ex_same(name, "fits");
}

static int ex_plain_arg_checked(const char *name, uint32_t i, int checked) {
  if (ex_same(name, "Sum") || ex_same(name, "Prod") || ex_same(name, "Option")
      || ex_same(name, "List") || ex_same(name, "NonZero"))
    return 0;
  if (ex_same(name, "first") || ex_same(name, "second")
      || ex_same(name, "witness") || ex_same(name, "payload"))
    return 0;
  if (ex_same(name, "unfold"))
    return i == 2u ? 0 : 1;
  if (ex_same(name, "either") || ex_same(name, "option")) {
    if (i == 0u) return checked;
    if (i == 1u) return 1;
    return 0;
  }
  if (ex_same(name, "flagIf"))
    return i == 1u ? checked : 1;
  if (ex_same(name, "cons"))
    return i == 0u ? checked : 1;
  if (ex_same(name, "nonZero") || ex_same(name, "nonZeroValue"))
    return checked;
  if (ex_same(name, "pair") || ex_same(name, "some"))
    return checked;
  return 1;
}

static int ex_print_size_lit(ExPrinter *p, uint64_t n) {
  uint64_t i;
  if (n == 0u) return ex_text(p, "sz0");
  if (n > 64u) return 0;
  for (i = 0; i < n; i++)
    if (!ex_text(p, "(szS ")) return 0;
  if (!ex_text(p, "sz0")) return 0;
  for (i = 0; i < n; i++)
    if (!ex_text(p, ")")) return 0;
  return 1;
}

static int ex_print_real_lit(ExPrinter *p, int64_t val) {
  char num[48];
  uint64_t mag;
  if (val == 0) return ex_text(p, "realZero");
  if (val == INT64_MIN || (p->mode != CHECK_KIT && (val > 64 || val < -64))) {
    snprintf(num, sizeof num, "realBits %llu", (unsigned long long)(uint64_t)val);
    return ex_text(p, num);
  }
  mag = val > 0 ? (uint64_t)val : 0u - (uint64_t)val;
  if (p->mode == CHECK_KIT) {
    if (val > 0) {
      snprintf(num, sizeof num, "realOf %llu", (unsigned long long)mag);
      return ex_text(p, num);
    }
    snprintf(num, sizeof num, "realNeg (realOf %llu)", (unsigned long long)mag);
    return ex_text(p, num);
  }
  if (val > 0)
    return ex_text(p, "realFromSize ") && ex_print_size_lit(p, mag);
  return ex_text(p, "realNeg (realFromSize ") && ex_print_size_lit(p, mag) && ex_text(p, ")");
}

static int ex_op_print(ExPrinter *p, const ExNode *n, int checked) {
  uint32_t i;
  int ok;
  if (n->name == NULL || strchr(n->name, '.') != NULL)
    return ex_refuse_op(p, "op name", n->name);
  switch (n->sub) {
    case EX_OP_FAMILY:
    case EX_OP_CTOR:
      if (n->sub == EX_OP_CTOR && p->mode != CHECK_KIT && ex_same(n->name, "addrStep")
          && n->argc == 2u && n->args[0] != NULL && n->args[0]->tag == EX_NAT && n->args[0]->num <= 64u) {
        return ex_text(p, "addrStep (sizeToNat ") && ex_print_size_lit(p, n->args[0]->num)
            && ex_text(p, ") ") && ex_print(p, n->args[1], EX_LV_ATOM, 1);
      }
      ok = ex_text(p, n->name);
      for (i = 0; ok && i < n->argc; i++)
        ok = ex_text(p, " ") && ex_print(p, n->args[i], EX_LV_ATOM, 1);
      return ok;
    case EX_OP_PROJ:
      ok = ex_proj_word(p, n);
      for (i = 0; ok && i < n->argc; i++)
        ok = ex_text(p, " ") && ex_print(p, n->args[i], EX_LV_ATOM, 0);
      return ok;
    case EX_OP_ELIM:
      if (n->argc < 3u) return ex_refuse_op(p, "elim of", n->name);
      {
        int is_builtin = ex_same(n->name, "Unit") || ex_same(n->name, "Sum");
        const FamilyInfo *f = is_builtin ? NULL : ex_family_named(p->m, n->name);
        int bare_motive = n->args[0] != NULL && n->args[0]->tag == EX_LAM && n->args[0]->a == NULL;
        uint32_t bare_binders = is_builtin ? 1u : (f != NULL ? f->index_count + 1u : 0u);
        if (!is_builtin && f == NULL) return ex_refuse_op(p, "elim of", n->name);
        ok = ex_text(p, "elim ");
        if (bare_motive) {
          ok = ok && ex_text(p, "(") && ex_elim_motive_inner(p, n->args[0], bare_binders) && ex_text(p, ")");
        } else {
          ok = ok && ex_print(p, n->args[0], EX_LV_ATOM, 0);
        }
        for (i = 1u; ok && i + 1u < n->argc; i++)
          ok = ex_text(p, " ") && ex_print(p, n->args[i], EX_LV_ATOM, 1);
        ok = ok && ex_text(p, " ")
            && ex_print(p, n->args[n->argc - 1u], EX_LV_ATOM, (is_builtin && !bare_motive) ? 1 : 0);
        return ok;
      }
    case EX_OP_FOLD:
      return ex_fold_print(p, n, checked);
    case EX_OP_CARRIER:
      if (p->mode != CHECK_KIT && n->carrier == 2u)
        return ex_refuse_op(p, "carrier op", n->name);
      if (ex_same(n->name, "pure") && n->argc == 1u) {
        if (!checked) return ex_refuse_op(p, "op without type hint", n->name);
        return ex_text(p, "pure ") && ex_print(p, n->args[0], EX_LV_ATOM, 1);
      }
      if (ex_same(n->name, "map") && n->argc == 2u)
        return ex_text(p, "map ")
            && ex_print(p, n->args[0], EX_LV_ATOM, checked) && ex_text(p, " ")
            && ex_print(p, n->args[1], EX_LV_ATOM, 0);
      if (ex_same(n->name, "bind") && n->argc == 2u)
        return ex_text(p, "bind ")
            && ex_print(p, n->args[0], EX_LV_ATOM, 0) && ex_text(p, " ")
            && ex_print(p, n->args[1], EX_LV_ATOM, checked);
      if (ex_same(n->name, "filter") && n->argc == 2u)
        return ex_text(p, "filter ")
            && ex_print(p, n->args[0], EX_LV_ATOM, 1) && ex_text(p, " ")
            && ex_print(p, n->args[1], EX_LV_ATOM, 0);
      return ex_refuse_op(p, "carrier op", n->name);
    case EX_OP_PLAIN:
      if (ex_same(n->name, "Nat") && n->argc == 0u) {
        if (p->mode == CHECK_KIT) return ex_text(p, "Nat");
        if (!p->in_type) return ex_refuse(p, "guest Nat in term body");
        return ex_text(p, "OpPos");
      }
      if (ex_same(n->name, "transp") && n->argc == 3u)
        return ex_text(p, "transp ")
            && ex_transp_line(p, n->args[0]) && ex_text(p, " ")
            && ex_print(p, n->args[1], EX_LV_ATOM, 1) && ex_text(p, " ")
            && ex_print(p, n->args[2], EX_LV_ATOM, 1);
      if (ex_same(n->name, "hcomp") && n->argc == 4u)
        return ex_text(p, "hcomp ")
            && ex_print(p, n->args[0], EX_LV_ATOM, 0) && ex_text(p, " ")
            && ex_print(p, n->args[1], EX_LV_ATOM, 1) && ex_text(p, " ")
            && ex_system(p, n->args[2], 0) && ex_text(p, " ")
            && ex_print(p, n->args[3], EX_LV_ATOM, 1);
      if (ex_same(n->name, "Glue") && n->argc == 3u)
        return ex_text(p, "Glue ")
            && ex_print(p, n->args[0], EX_LV_ATOM, 1) && ex_text(p, " ")
            && ex_print(p, n->args[1], EX_LV_ATOM, 1) && ex_text(p, " ")
            && ex_system(p, n->args[2], 1);
      if (ex_same(n->name, "glue") && n->argc == 3u) {
        if (!checked) return ex_refuse_op(p, "op without type hint", n->name);
        return ex_text(p, "glue ")
            && ex_system(p, n->args[1], 1) && ex_text(p, " ")
            && ex_print(p, n->args[2], EX_LV_ATOM, 1);
      }
      if (ex_same(n->name, "unglue") && n->argc == 4u)
        return ex_text(p, "unglue ") && ex_print(p, n->args[3], EX_LV_ATOM, 0);
      if (ex_same(n->name, "realVal") && n->argc == 1u && n->args[0] != NULL && n->args[0]->tag == EX_NAT)
        return ex_print_real_lit(p, (int64_t)n->args[0]->num);
      if (ex_same(n->name, "vecVal") && n->argc == 192u) {
        uint32_t w;
        int16_t first = 0;
        int uniform = 1;
        for (w = 0; w < 192u; w++) {
          uint64_t packed;
          uint32_t k;
          if (n->args[w] == NULL || n->args[w]->tag != EX_NAT)
            return ex_refuse_op(p, "vecVal", n->name);
          packed = n->args[w]->num;
          for (k = 0; k < 4u; k++) {
            uint16_t u = (uint16_t)((packed >> (k * 16u)) & 0xffffu);
            int32_t s = u >= 32768u ? (int32_t)u - 65536 : (int32_t)u;
            int16_t c = (int16_t)s;
            if (w == 0u && k == 0u) first = c;
            else if (c != first) uniform = 0;
          }
        }
        if (!uniform) {
          char word[17];
          if (!ex_text(p, "vecBits v")) return 0;
          for (w = 0; w < 192u; w++) {
            snprintf(word, sizeof word, "%016llx", (unsigned long long)n->args[w]->num);
            if (!ex_text(p, word)) return 0;
          }
          return 1;
        }
        if (first == 0) return ex_text(p, "vecZero");
        return ex_text(p, "vecFill (") && ex_print_real_lit(p, (int64_t)first) && ex_text(p, ")");
      }
      if (!ex_plain_ok(p->mode, n->name))
        return ex_refuse_op(p, "op", n->name);
      if (!checked && ex_plain_check_only(n->name))
        return ex_refuse_op(p, "op without type hint", n->name);
      ok = ex_text(p, n->name);
      for (i = 0; ok && i < n->argc; i++)
        ok = ex_text(p, " ") && ex_print(p, n->args[i], EX_LV_ATOM, ex_plain_arg_checked(n->name, i, checked));
      return ok;
    default:
      return ex_refuse(p, "unknown op kind");
  }
}

static int ex_var(ExPrinter *p, uint64_t index) {
  if (index >= p->depth) return ex_refuse(p, "open variable");
  return ex_text(p, p->binders[p->depth - 1u - (uint32_t)index]);
}

static int ex_def_ref(ExPrinter *p, const unsigned char *hash) {
  const char *name = ex_name_of(p, hash);
  return name == NULL ? ex_refuse(p, "ref to a def with no name") : ex_text(p, name);
}

static int ex_nat(ExPrinter *p, uint64_t val) {
  char text[32];
  if (p->mode != CHECK_KIT) return ex_refuse(p, "Nat literal");
  snprintf(text, sizeof text, "%llu", (unsigned long long)val);
  return ex_text(p, text);
}

static int ex_univ(ExPrinter *p, uint64_t level) {
  char text[32];
  snprintf(text, sizeof text, "Type %llu", (unsigned long long)level);
  return ex_text(p, text);
}

static int ex_shape(ExPrinter *p, const ExNode *n, int checked) {
  switch (n->tag) {
    case EX_VAR: return ex_var(p, n->num);
    case EX_DEF: return ex_def_ref(p, n->hash);
    case EX_ITEM: return ex_text(p, n->name);
    case EX_NAT: return ex_nat(p, n->num);
    case EX_UNIV: return ex_univ(p, n->num);
    case EX_LAM: return ex_lam(p, n, checked);
    case EX_PLAM: return ex_plam(p, n, checked);
    case EX_PI: return ex_pi(p, n);
    case EX_SIGMA: return ex_sigma(p, n);
    case EX_APP: return ex_head(p, n->a, EX_LV_APP) && ex_text(p, " ") && ex_print(p, n->b, EX_LV_ATOM, 1);
    case EX_OP: return ex_op_print(p, n, checked);
    case EX_PAPP: return ex_head(p, n->a, EX_LV_PAPP) && ex_text(p, " @ ") && ex_print(p, n->b, EX_LV_APP, 1);
    case EX_PATHP: return ex_pathp(p, n);
    case EX_IZERO: return ex_text(p, "i0");
    case EX_IONE: return ex_text(p, "i1");
    case EX_INEG: return ex_text(p, "~") && ex_print(p, n->a, EX_LV_ATOM, 1);
    case EX_IMEET: return ex_print(p, n->a, EX_LV_MEET, 1) && ex_text(p, " /\\ ") && ex_print(p, n->b, EX_LV_PAPP, 1);
    case EX_IJOIN: return ex_print(p, n->a, EX_LV_JOIN, 1) && ex_text(p, " \\/ ") && ex_print(p, n->b, EX_LV_MEET, 1);
    default: return ex_refuse(p, "unknown tag");
  }
}

static int ex_print(ExPrinter *p, const ExNode *n, int need, int checked) {
  int wrap = 0;
  int ok = 0;
  if (n == NULL) return ex_refuse(p, "absent child");
  wrap = ex_level(n) < need;
  if (wrap && !ex_text(p, "(")) return 0;
  ok = ex_shape(p, n, checked);
  if (wrap && ok && !ex_text(p, ")")) return 0;
  return ok;
}

static uint32_t ex_count(const ExNode *n) {
  uint32_t i;
  uint32_t total = 0;
  if (n == NULL) return 0;
  total = 1u + ex_count(n->a) + ex_count(n->b);
  for (i = 0; i < n->argc; i++) total += ex_count(n->args[i]);
  return total;
}

static int ex_def_line(ExPrinter *p, const ExDef *d, const char *name) {
  int ok;
  p->depth = 0;
  p->root_term = d->term;
  p->root_type = d->type;
  p->binder_cap = ex_count(d->term) + ex_count(d->type) + 1u;
  p->binders = arena_alloc(p->arena, sizeof *p->binders * (size_t)p->binder_cap);
  if (p->binders == NULL) {
    p->oom = 1;
    return ex_refuse(p, "no memory");
  }
  ok = ex_text(p, "def ") && ex_text(p, name) && ex_text(p, " : ");
  p->in_type = 1;
  ok = ok && ex_print(p, d->type, EX_LV_TERM, 0);
  p->in_type = 0;
  return ok && ex_text(p, " := ") && ex_print(p, d->term, EX_LV_TERM, 1) && ex_text(p, "\n");
}


/* ---- db rows and the multi-namespace driver ---- */

static int ex_fault(FILE *out, const char *verb, const unsigned char *hash, const char *name,
                    const char *constraint, StoreFaultKind kind) {
  store_fault_line(out, verb != NULL ? verb : "export", hash, name, constraint, kind);
  return 1;
}

static int ex_db_fault(FILE *out, const char *verb, int sqlite_code,
                       const unsigned char *hash, const char *name) {
  return ex_fault(out, verb, hash, name, db_fault_text(db_fault(sqlite_code)), STORE_KIND_DB);
}

static int ex_valid_ns(const char *ns) {
  const char *p;
  if (ns == NULL || ns[0] == '\0') return 0;
  if (strcmp(ns, ".") == 0 || strcmp(ns, "..") == 0) return 0;
  for (p = ns; *p != '\0'; p++) {
    if (*p == '/' || *p == '\\') return 0;
  }
  return 1;
}

static int ex_count_namespaces(sqlite3 *db, uint32_t *count, int *rc_out) {
  sqlite3_stmt *st = NULL;
  int rc = sqlite3_prepare_v2(db, "SELECT count(DISTINCT namespace) FROM names", -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  *count = rc == SQLITE_ROW ? (uint32_t)sqlite3_column_int64(st, 0) : 0u;
  sqlite3_finalize(st);
  if (rc_out != NULL) *rc_out = rc == SQLITE_ROW ? SQLITE_OK : rc;
  return rc == SQLITE_ROW;
}

static int ex_load_namespaces(sqlite3 *db, Arena *arena, const char **namespaces,
                              uint32_t count, int *rc_out) {
  sqlite3_stmt *st = NULL;
  uint32_t i = 0;
  int rc = sqlite3_prepare_v2(db, "SELECT DISTINCT namespace FROM names ORDER BY namespace", -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  while (rc == SQLITE_ROW && i < count) {
    const unsigned char *text = sqlite3_column_text(st, 0);
    int text_len = sqlite3_column_bytes(st, 0);
    if (text == NULL) {
      int err = sqlite3_errcode(db);
      sqlite3_finalize(st);
      if (rc_out != NULL) *rc_out = err == SQLITE_NOMEM ? SQLITE_NOMEM : SQLITE_CORRUPT;
      return 0;
    }
    namespaces[i] = arena_strndup(arena, (const char *)text, (size_t)text_len);
    if (namespaces[i] == NULL) {
      sqlite3_finalize(st);
      if (rc_out != NULL) *rc_out = SQLITE_NOMEM;
      return 0;
    }
    i++;
    rc = sqlite3_step(st);
  }
  sqlite3_finalize(st);
  if (rc_out != NULL) *rc_out = (rc == SQLITE_DONE && i == count) ? SQLITE_OK : (rc == SQLITE_DONE ? SQLITE_CORRUPT : rc);
  return rc == SQLITE_DONE && i == count;
}

static int ex_count_names(sqlite3 *db, const char *ns, uint32_t *count, int *rc_out) {
  sqlite3_stmt *st = NULL;
  const char *sql = ns != NULL
      ? "SELECT count(*) FROM names WHERE namespace = ?1"
      : "SELECT count(*) FROM names";
  int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
  if (rc == SQLITE_OK && ns != NULL)
    rc = sqlite3_bind_text(st, 1, ns, -1, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  *count = rc == SQLITE_ROW ? (uint32_t)sqlite3_column_int64(st, 0) : 0u;
  sqlite3_finalize(st);
  if (rc_out != NULL) *rc_out = rc == SQLITE_ROW ? SQLITE_OK : rc;
  return rc == SQLITE_ROW;
}

static int ex_name_row(sqlite3 *db, sqlite3_stmt *st, Arena *arena, ExName *out, int *rc_out) {
  const unsigned char *text = sqlite3_column_text(st, 0);
  int text_len;
  const void *hash;
  int hash_len;
  unsigned char *copy;
  if (text == NULL) {
    int err = sqlite3_errcode(db);
    if (rc_out != NULL) *rc_out = err == SQLITE_NOMEM ? SQLITE_NOMEM : SQLITE_CORRUPT;
    return 0;
  }
  text_len = sqlite3_column_bytes(st, 0);
  hash = sqlite3_column_blob(st, 1);
  if (hash == NULL) {
    int err = sqlite3_errcode(db);
    if (rc_out != NULL) *rc_out = err == SQLITE_NOMEM ? SQLITE_NOMEM : SQLITE_CORRUPT;
    return 0;
  }
  hash_len = sqlite3_column_bytes(st, 1);
  if (hash_len != (int)EX_HASH_BYTES) {
    if (rc_out != NULL) *rc_out = SQLITE_CORRUPT;
    return 0;
  }
  copy = arena_alloc(arena, EX_HASH_BYTES);
  out->name = arena_strndup(arena, (const char *)text, (size_t)text_len);
  out->hash = copy;
  if (copy == NULL || out->name == NULL) {
    if (rc_out != NULL) *rc_out = SQLITE_NOMEM;
    return 0;
  }
  memcpy(copy, hash, EX_HASH_BYTES);
  if (rc_out != NULL) *rc_out = SQLITE_OK;
  return 1;
}

static int ex_load_names(sqlite3 *db, Arena *arena, const char *ns, ExName *names,
                         uint32_t count, int *rc_out) {
  sqlite3_stmt *st = NULL;
  const char *sql = ns != NULL
      ? "SELECT name, hash FROM names WHERE namespace = ?1 ORDER BY name"
      : "SELECT name, hash FROM names ORDER BY namespace, name";
  uint32_t i = 0;
  int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
  if (rc == SQLITE_OK && ns != NULL)
    rc = sqlite3_bind_text(st, 1, ns, -1, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  while (rc == SQLITE_ROW && i < count) {
    int row_rc = SQLITE_OK;
    if (!ex_name_row(db, st, arena, &names[i], &row_rc)) {
      sqlite3_finalize(st);
      if (rc_out != NULL) *rc_out = row_rc;
      return 0;
    }
    i++;
    rc = sqlite3_step(st);
  }
  sqlite3_finalize(st);
  if (rc_out != NULL) *rc_out = (rc == SQLITE_DONE && i == count) ? SQLITE_OK : (rc == SQLITE_DONE ? SQLITE_CORRUPT : rc);
  return rc == SQLITE_DONE && i == count;
}

static const ExNode *ex_tree_row(sqlite3 *db, Arena *arena, const unsigned char *hash,
                                 const char *kind, unsigned char type_hash[EX_HASH_BYTES],
                                 int *rc_out) {
  sqlite3_stmt *st = NULL;
  const ExNode *tree = NULL;
  const void *blob;
  int blob_len;
  const char *sql = strcmp(kind, "type") == 0
      ? "SELECT tree, type_hash FROM defs WHERE hash = ?1 AND kind = 'type'"
      : "SELECT tree, type_hash FROM defs WHERE hash = ?1 AND kind IN ('term','equiv')";
  int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, hash, (int)EX_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  if (rc != SQLITE_ROW) {
    sqlite3_finalize(st);
    if (rc_out != NULL) *rc_out = rc == SQLITE_DONE ? SQLITE_CORRUPT : rc;
    return NULL;
  }
  if (type_hash != NULL) {
    const void *th = sqlite3_column_blob(st, 1);
    int th_len;
    if (th == NULL) {
      int err = sqlite3_errcode(db);
      sqlite3_finalize(st);
      if (rc_out != NULL) *rc_out = err == SQLITE_NOMEM ? SQLITE_NOMEM : SQLITE_CORRUPT;
      return NULL;
    }
    th_len = sqlite3_column_bytes(st, 1);
    if (th_len != (int)EX_HASH_BYTES) {
      sqlite3_finalize(st);
      if (rc_out != NULL) *rc_out = SQLITE_CORRUPT;
      return NULL;
    }
    memcpy(type_hash, th, EX_HASH_BYTES);
  }
  blob = sqlite3_column_blob(st, 0);
  if (blob == NULL) {
    int err = sqlite3_errcode(db);
    sqlite3_finalize(st);
    if (rc_out != NULL) *rc_out = err == SQLITE_NOMEM ? SQLITE_NOMEM : SQLITE_CORRUPT;
    return NULL;
  }
  blob_len = sqlite3_column_bytes(st, 0);
  tree = ex_decode(arena, blob, blob_len, &rc);
  sqlite3_finalize(st);
  if (rc_out != NULL) *rc_out = tree != NULL ? SQLITE_OK : rc;
  return tree;
}

static uint32_t ex_collect(const ExName *names, uint32_t count, ExDef *defs) {
  uint32_t i;
  uint32_t j;
  uint32_t n = 0;
  for (i = 0; i < count; i++) {
    int seen = 0;
    for (j = 0; j < n && !seen; j++)
      seen = memcmp(defs[j].hash, names[i].hash, EX_HASH_BYTES) == 0;
    defs[n].hash = names[i].hash;
    defs[n].term = NULL;
    defs[n].type = NULL;
    defs[n].emitted = 0;
    n += seen ? 0u : 1u;
  }
  return n;
}

static uint32_t ex_filter(ExDef *defs, uint32_t count, const unsigned char *keep, uint32_t keep_count) {
  uint32_t i;
  uint32_t n = 0;
  for (i = 0; i < count; i++) {
    defs[n] = defs[i];
    n += ex_kept(keep, keep_count, defs[i].hash) ? 1u : 0u;
  }
  return n;
}

static const char *ex_first_name(const ExName *names, uint32_t count, const unsigned char *hash) {
  uint32_t i;
  for (i = 0; i < count; i++) {
    if (memcmp(names[i].hash, hash, EX_HASH_BYTES) == 0) return names[i].name;
  }
  return "";
}

static int ex_load_def(sqlite3 *db, Arena *arena, ExDef *d, const char *verb, const char *name, FILE *out) {
  unsigned char type_hash[EX_HASH_BYTES];
  int sql_rc = SQLITE_OK;
  d->term = ex_tree_row(db, arena, d->hash, "term", type_hash, &sql_rc);
  if (d->term == NULL) return ex_db_fault(out, verb, sql_rc, d->hash, name);
  d->type = ex_tree_row(db, arena, type_hash, "type", NULL, &sql_rc);
  if (d->type == NULL) return ex_db_fault(out, verb, sql_rc, d->hash, name);
  return 0;
}

static int ex_ready(const ExNode *n, const ExDef *defs, uint32_t count) {
  uint32_t i;
  int ready = 1;
  if (n == NULL) return 1;
  for (i = 0; n->tag == EX_DEF && i < count && ready; i++)
    ready = defs[i].emitted || memcmp(defs[i].hash, n->hash, EX_HASH_BYTES) != 0;
  ready = ready && ex_ready(n->a, defs, count) && ex_ready(n->b, defs, count);
  for (i = 0; i < n->argc && ready; i++) ready = ex_ready(n->args[i], defs, count);
  return ready;
}

static uint32_t ex_next(const ExDef *defs, uint32_t count) {
  uint32_t j;
  for (j = 0; j < count; j++) {
    if (!defs[j].emitted && ex_ready(defs[j].term, defs, count)) return j;
  }
  return count;
}

static int ex_emit_name(ExPrinter *p, const ExDef *d, const char *verb, const char *name, FILE *out) {
  char constraint[192];
  p->shape = NULL;
  p->oom = 0;
  if (ex_def_line(p, d, name)) return 0;
  if (p->oom || p->out->failed || (p->shape != NULL && strcmp(p->shape, "no memory") == 0))
    return 2;
  snprintf(constraint, sizeof constraint, "no surface form: %s", p->shape == NULL ? "?" : p->shape);
  return ex_fault(out, verb, d->hash, name, constraint, STORE_KIND_DEFINITION);
}

static int ex_emit_next(ExPrinter *p, ExDef *defs, uint32_t count, const char *verb, FILE *out) {
  uint32_t j = ex_next(defs, count);
  uint32_t i;
  int rc = 0;
  if (j == count) return ex_fault(out, verb, NULL, "", "dependency cycle", STORE_KIND_DEFINITION);
  for (i = 0; i < p->name_count && rc == 0; i++) {
    if (memcmp(p->names[i].hash, defs[j].hash, EX_HASH_BYTES) != 0) continue;
    if (p->keep != NULL && ex_program_has(p->m, p->names[i].name)) continue;
    rc = ex_emit_name(p, &defs[j], verb, p->names[i].name, out);
  }
  defs[j].emitted = 1;
  return rc;
}

static int ex_write_file(sqlite3 *db, const char *dir, const char *ns,
                         const ExBuf *text, FILE *out) {
  char path[4096];
  const char *db_path = sqlite3_db_filename(db, "main");
  struct stat source, dest;
  int have_source = db_path != NULL && db_path[0] != '\0';
  int len;
  if (dir == NULL || dir[0] == '\0')
    return ex_fault(out, "export", NULL, ns, "empty export dir", STORE_KIND_DEFINITION);
  len = snprintf(path, sizeof path, "%s/%s.lang", dir, ns);
  if (len < 0 || len >= (int)sizeof path)
    return ex_fault(out, "export", NULL, ns, "path too long", STORE_KIND_DB);
  if (have_source && stat(db_path, &source) != 0)
    return ex_fault(out, "export", NULL, ns, "cannot stat database", STORE_KIND_DB);
  {
    int fd = open(path, O_WRONLY | O_CREAT, 0666);
    FILE *file;
    int ok;
    if (fd < 0) return ex_fault(out, "export", NULL, ns, "cannot write output file", STORE_KIND_DB);
    if (fstat(fd, &dest) != 0) {
      close(fd);
      return ex_fault(out, "export", NULL, ns, "cannot stat output file", STORE_KIND_DB);
    }
    if (have_source && source.st_dev == dest.st_dev && source.st_ino == dest.st_ino) {
      close(fd);
      return ex_fault(out, "export", NULL, ns, "output is the database", STORE_KIND_DEFINITION);
    }
    file = fdopen(fd, "wb");
    if (file == NULL) {
      close(fd);
      return ex_fault(out, "export", NULL, ns, "cannot open output stream", STORE_KIND_DB);
    }
    ok = ftruncate(fd, 0) == 0
        && fwrite(text->text == NULL ? "" : text->text, 1, text->len, file) == text->len;
    ok = fclose(file) == 0 && ok;
    if (!ok) return ex_fault(out, "export", NULL, ns, "write failed", STORE_KIND_DB);
  }
  return 0;
}

static int ex_run(sqlite3 *db, const Machine *m, CheckMode mode, Arena *arena, const char *ns,
                  const unsigned char *keep, uint32_t keep_count, const char *verb,
                  ExBuf *text, uint32_t *count, uint32_t *def_count, FILE *out) {
  uint32_t i;
  ExName *names = NULL;
  ExDef *defs = NULL;
  ExPrinter p;
  int rc = 0;
  int sql_rc = SQLITE_OK;
  *count = 0;
  *def_count = 0;
  if (!ex_count_names(db, ns, count, &sql_rc))
    return ex_db_fault(out, verb, sql_rc, NULL, ns == NULL ? "" : ns);
  names = arena_alloc(arena, sizeof *names * ((size_t)*count + 1u));
  defs = arena_alloc(arena, sizeof *defs * ((size_t)*count + 1u));
  if (names == NULL || defs == NULL) return 2;
  if (!ex_load_names(db, arena, ns, names, *count, &sql_rc))
    return ex_db_fault(out, verb, sql_rc, NULL, ns == NULL ? "" : ns);
  *def_count = ex_filter(defs, ex_collect(names, *count, defs), keep, keep_count);
  for (i = 0; i < *def_count && rc == 0; i++)
    rc = ex_load_def(db, arena, &defs[i], verb, ex_first_name(names, *count, defs[i].hash), out);
  memset(&p, 0, sizeof p);
  p.m = m;
  p.mode = mode;
  p.arena = arena;
  p.names = names;
  p.name_count = *count;
  p.keep = keep;
  p.keep_count = keep_count;
  p.out = text;
  for (i = 0; i < *def_count && rc == 0; i++)
    rc = ex_emit_next(&p, defs, *def_count, verb, out);
  return rc == 0 && (text->failed || p.oom) ? 2 : rc;
}

int export_program(sqlite3 *db, const Machine *m, CheckMode mode, Arena *arena,
                   const char *dir, FILE *out) {
  uint32_t ns_count = 0;
  uint32_t total_names = 0;
  uint32_t total_defs = 0;
  const char **namespaces = NULL;
  ExBuf *bufs = NULL;
  uint32_t i;
  int rc = 0;
  int sql_rc = SQLITE_OK;
  if (dir == NULL || dir[0] == '\0')
    return ex_fault(out, "export", NULL, "", "empty export dir", STORE_KIND_DEFINITION);
  sql_rc = sqlite3_exec(db, "BEGIN", NULL, NULL, NULL);
  if (sql_rc != SQLITE_OK) return ex_db_fault(out, "export", sql_rc, NULL, "");
  if (!ex_count_namespaces(db, &ns_count, &sql_rc)) {
    sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    return ex_db_fault(out, "export", sql_rc, NULL, "");
  }
  namespaces = arena_alloc(arena, sizeof *namespaces * ((size_t)ns_count + 1u));
  bufs = calloc((size_t)ns_count + 1u, sizeof *bufs);
  if (namespaces == NULL || bufs == NULL) {
    free(bufs);
    sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    return ex_db_fault(out, "export", SQLITE_NOMEM, NULL, "");
  }
  if (!ex_load_namespaces(db, arena, namespaces, ns_count, &sql_rc)) {
    free(bufs);
    sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    return ex_db_fault(out, "export", sql_rc, NULL, "");
  }
  for (i = 0; i < ns_count && rc == 0; i++) {
    uint32_t n = 0;
    uint32_t d = 0;
    if (!ex_valid_ns(namespaces[i])) {
      rc = ex_fault(out, "export", NULL, namespaces[i], "bad namespace", STORE_KIND_DEFINITION);
      break;
    }
    rc = ex_run(db, m, mode, arena, namespaces[i], NULL, 0, "export", &bufs[i], &n, &d, out);
    if (rc == 2) rc = ex_db_fault(out, "export", SQLITE_NOMEM, NULL, namespaces[i]);
    total_names += n;
    total_defs += d;
  }
  sql_rc = sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
  if (sql_rc != SQLITE_OK && rc == 0) rc = ex_db_fault(out, "export", sql_rc, NULL, "");
  for (i = 0; i < ns_count && rc == 0; i++)
    rc = ex_write_file(db, dir, namespaces[i], &bufs[i], out);
  for (i = 0; i < ns_count; i++)
    free(bufs[i].text);
  free(bufs);
  if (rc == 0)
    fprintf(out, "{\"namespaces\":%u,\"names\":%u,\"defs\":%u}\n",
            (unsigned)ns_count, (unsigned)total_names, (unsigned)total_defs);
  return rc;
}

int export_text(sqlite3 *db, const Machine *m, CheckMode mode, Arena *arena,
                const char *ns, const unsigned char *keep, uint32_t keep_count,
                const char *verb, char **text, size_t *len, FILE *out) {
  uint32_t count = 0;
  uint32_t def_count = 0;
  ExBuf buf = {NULL, 0, 0, 0};
  int rc = ex_run(db, m, mode, arena, ns, keep, keep_count, verb, &buf, &count, &def_count, out);
  *text = rc == 0 ? buf.text : NULL;
  *len = rc == 0 ? buf.len : 0u;
  if (rc != 0) free(buf.text);
  return rc;
}

int export_type_text(sqlite3 *db, const Machine *m, CheckMode mode, Arena *arena,
                     const unsigned char type_hash[32],
                     const char **text, const char **shape, DbFault *fault_out) {
  uint32_t count = 0;
  ExName *names = NULL;
  const ExNode *type = NULL;
  ExBuf buf = {NULL, 0, 0, 0};
  ExPrinter p;
  char *copy = NULL;
  int in_tx = 0;
  int sql_rc = SQLITE_OK;
  *text = NULL;
  *shape = NULL;
  if (fault_out != NULL) *fault_out = DB_FAULT_OK;
  if (sqlite3_get_autocommit(db) != 0) {
    sql_rc = sqlite3_exec(db, "BEGIN", NULL, NULL, NULL);
    if (sql_rc != SQLITE_OK) {
      if (fault_out != NULL) *fault_out = db_fault(sql_rc);
      return 2;
    }
    in_tx = 1;
  }
  if (!ex_count_names(db, NULL, &count, &sql_rc)) {
    if (in_tx) sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    if (fault_out != NULL) *fault_out = db_fault(sql_rc);
    return 2;
  }
  names = arena_alloc(arena, sizeof *names * ((size_t)count + 1u));
  if (names == NULL) {
    if (in_tx) sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    if (fault_out != NULL) *fault_out = DB_FAULT_FULL;
    return 2;
  }
  if (!ex_load_names(db, arena, NULL, names, count, &sql_rc)) {
    if (in_tx) sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    if (fault_out != NULL) *fault_out = db_fault(sql_rc);
    return 2;
  }
  type = ex_tree_row(db, arena, type_hash, "type", NULL, &sql_rc);
  if (in_tx) sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
  if (type == NULL) {
    if (fault_out != NULL) *fault_out = db_fault(sql_rc);
    return 2;
  }
  memset(&p, 0, sizeof p);
  p.m = m;
  p.mode = mode;
  p.arena = arena;
  p.names = names;
  p.name_count = count;
  p.out = &buf;
  p.root_type = type;
  p.binder_cap = ex_count(type) + 1u;
  p.binders = arena_alloc(arena, sizeof *p.binders * (size_t)p.binder_cap);
  if (p.binders == NULL) {
    if (fault_out != NULL) *fault_out = DB_FAULT_FULL;
    return 2;
  }
  p.in_type = 1;
  if (!ex_print(&p, type, EX_LV_TERM, 0)) {
    int oom = p.oom || buf.failed || (p.shape != NULL && strcmp(p.shape, "no memory") == 0);
    free(buf.text);
    if (oom) {
      if (fault_out != NULL) *fault_out = DB_FAULT_FULL;
      return 2;
    }
    *shape = p.shape != NULL ? p.shape : "no surface form";
    return 1;
  }
  if (buf.failed || p.oom) {
    free(buf.text);
    if (fault_out != NULL) *fault_out = DB_FAULT_FULL;
    return 2;
  }
  copy = arena_strndup(arena, buf.text != NULL ? buf.text : "", buf.len);
  free(buf.text);
  if (copy == NULL) {
    if (fault_out != NULL) *fault_out = DB_FAULT_FULL;
    return 2;
  }
  *text = copy;
  return 0;
}

int export_def_canonical(const Machine *m, CheckMode mode, Arena *arena,
                         const unsigned char *hashes, const unsigned char *known,
                         uint32_t def_index,
                         const unsigned char *term_bytes, size_t term_len,
                         const unsigned char *type_bytes, size_t type_len,
                         const char **text, size_t *len) {
  ExName *names;
  uint32_t name_count = 0u;
  uint32_t i;
  ExDef def;
  ExBuf buf = {NULL, 0, 0, 0};
  ExPrinter p;
  int rc = SQLITE_OK;
  char *copy;
  if (text != NULL) *text = NULL;
  if (len != NULL) *len = 0u;
  if (m == NULL || arena == NULL || hashes == NULL || known == NULL
      || def_index >= m->def_count || term_bytes == NULL || type_bytes == NULL)
    return 0;
  names = arena_alloc(arena, sizeof *names * ((size_t)m->def_count + 1u));
  if (names == NULL) return 0;
  for (i = 0u; i < def_index; i++) {
    if (m->defs[i].origin == ORIGIN_PROGRAM && known[i] != 0u) {
      names[name_count].name = m->defs[i].name;
      names[name_count].hash = hashes + (size_t)i * EX_HASH_BYTES;
      name_count++;
    }
  }
  memset(&def, 0, sizeof def);
  def.hash = hashes + (size_t)def_index * EX_HASH_BYTES;
  def.term = ex_decode(arena, term_bytes, (int)term_len, &rc);
  if (def.term == NULL) return 0;
  def.type = ex_decode(arena, type_bytes, (int)type_len, &rc);
  if (def.type == NULL) return 0;
  memset(&p, 0, sizeof p);
  p.m = m;
  p.mode = mode;
  p.arena = arena;
  p.names = names;
  p.name_count = name_count;
  p.out = &buf;
  if (!ex_def_line(&p, &def, "_") || buf.failed || p.oom) {
    free(buf.text);
    return 0;
  }
  copy = arena_strndup(arena, buf.text != NULL ? buf.text : "", buf.len);
  free(buf.text);
  if (copy == NULL) return 0;
  if (text != NULL) *text = copy;
  if (len != NULL) *len = buf.len;
  return 1;
}
