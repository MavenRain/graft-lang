/* The canonical bytes of a checked core tree (S3). See db/tree.h. The tag
 * values are fixed here, not the CoreKind or Op ordinals, so that a new
 * enum member does not change a hash. Ported from notary-lang e852583 with
 * tree_map_refs from trustee-lang. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "db/tree.h"

typedef enum {
  TREE_TAG_NONE = 0x00,
  TREE_TAG_VAR = 0x01,
  TREE_TAG_DEF = 0x02,
  TREE_TAG_ITEM = 0x03,
  TREE_TAG_NAT = 0x04,
  TREE_TAG_UNIV = 0x05,
  TREE_TAG_LAM = 0x06,
  TREE_TAG_PI = 0x07,
  TREE_TAG_SIGMA = 0x08,
  TREE_TAG_APP = 0x09,
  TREE_TAG_OP = 0x0a,
  TREE_TAG_PLAM = 0x0b,
  TREE_TAG_PAPP = 0x0c,
  TREE_TAG_PATHP = 0x0d,
  TREE_TAG_IZERO = 0x0e,
  TREE_TAG_IONE = 0x0f,
  TREE_TAG_INEG = 0x10,
  TREE_TAG_IMEET = 0x11,
  TREE_TAG_IJOIN = 0x12
} TreeTag;

/* The sub-tag of an OP node: how the op names its item. */
typedef enum {
  TREE_OP_FAMILY = 0x01,  /* the family name */
  TREE_OP_CTOR = 0x02,    /* the constructor name */
  TREE_OP_PROJ = 0x03,    /* the constructor name + LEB128 field number */
  TREE_OP_FOLD = 0x04,    /* the target name: family name, "Nat", or "List" */
  TREE_OP_CARRIER = 0x05, /* the op name + the carrier byte */
  TREE_OP_PLAIN = 0x06,   /* the op name */
  TREE_OP_ELIM = 0x07     /* the target name: "Unit", "Sum", or family name */
} TreeOpKind;

void tree_buf_init(TreeBuf *buf) {
  buf->bytes = NULL;
  buf->len = 0;
  buf->cap = 0;
  buf->failed = 0;
}

void tree_buf_free(TreeBuf *buf) {
  free(buf->bytes);
  tree_buf_init(buf);
}

/* Gives 1 when BUF has room for N more bytes. */
static int tree_grow(TreeBuf *buf, size_t n) {
  size_t cap = buf->cap == 0 ? 256u : buf->cap;
  unsigned char *grown;
  while (cap - buf->len < n) {
    if (cap > SIZE_MAX / 2u) return 0;
    cap *= 2u;
  }
  grown = realloc(buf->bytes, cap);
  if (grown == NULL) return 0;
  buf->bytes = grown;
  buf->cap = cap;
  return 1;
}

static void tree_put(TreeBuf *buf, const void *src, size_t n) {
  if (buf->failed || n == 0) return;
  if (n > buf->cap - buf->len && !tree_grow(buf, n)) {
    buf->failed = 1;
    return;
  }
  memcpy(buf->bytes + buf->len, src, n);
  buf->len += n;
}

static void tree_byte(TreeBuf *buf, unsigned value) {
  unsigned char b = (unsigned char)value;
  tree_put(buf, &b, 1);
}

static void tree_leb(TreeBuf *buf, uint64_t value) {
  unsigned char b[10];
  size_t n = 0;
  do {
    b[n] = (unsigned char)(value & 0x7fu);
    value >>= 7;
    if (value != 0) b[n] |= 0x80u;
    n++;
  } while (value != 0);
  tree_put(buf, b, n);
}

static void tree_be64(TreeBuf *buf, uint64_t value) {
  unsigned char b[8];
  unsigned i;
  for (i = 0; i < 8u; i++)
    b[i] = (unsigned char)(value >> (56u - 8u * i));
  tree_put(buf, b, 8);
}

/* A name: LEB128 byte count, then the bytes. op_name gives "?" for an
   index outside its table; that fails the buffer. */
static void tree_text(TreeBuf *buf, const char *text) {
  size_t n;
  if (text == NULL || strcmp(text, "?") == 0) {
    buf->failed = 1;
    return;
  }
  n = strlen(text);
  tree_leb(buf, n);
  tree_put(buf, text, n);
}

static void tree_global(TreeBuf *buf, const TreeRefs *refs, uint32_t index) {
  const DefInfo *def;
  if (index >= refs->m->def_count) {
    buf->failed = 1;
    return;
  }
  def = &refs->m->defs[index];
  if (def->origin != ORIGIN_PROGRAM) {
    tree_byte(buf, TREE_TAG_ITEM);
    tree_text(buf, def->name);
    return;
  }
  if (refs->known == NULL || refs->hashes == NULL || !refs->known[index]) {
    buf->failed = 1;
    return;
  }
  tree_byte(buf, TREE_TAG_DEF);
  tree_put(buf, refs->hashes + (size_t)index * TREE_HASH_BYTES, TREE_HASH_BYTES);
  if (refs->used != NULL) refs->used[index] = 1;
}

static TreeOpKind tree_op_kind(Op op) {
  if (op == OP_FAMILY) return TREE_OP_FAMILY;
  if (op == OP_CTOR) return TREE_OP_CTOR;
  if (op == OP_PROJ) return TREE_OP_PROJ;
  if (op == OP_FOLD_FAMILY || op == OP_FOLD_NAT || op == OP_FOLD_LIST) return TREE_OP_FOLD;
  if (op == OP_PURE || op == OP_MAP || op == OP_BIND || op == OP_FILTER) return TREE_OP_CARRIER;
  if (op == OP_ELIM) return TREE_OP_ELIM;
  return TREE_OP_PLAIN;
}

/* The carrier byte of pure, map, bind and filter (Core.inst). */
static void tree_carrier(TreeBuf *buf, uint32_t inst) {
  if (inst > (uint32_t)CARRIER_SUM) {
    buf->failed = 1;
    return;
  }
  switch ((Carrier)inst) {
    case CARRIER_OPTION: tree_byte(buf, 0x01); return;
    case CARRIER_LIST: tree_byte(buf, 0x02); return;
    case CARRIER_SUM: tree_byte(buf, 0x03); return;
  }
  buf->failed = 1;
}

static void tree_encode_node(TreeBuf *buf, const TreeRefs *refs, const Core *c,
                             int allow_none, unsigned depth);

static void tree_args(TreeBuf *buf, const TreeRefs *refs, const Core *const *args,
                      uint32_t argc, unsigned depth) {
  uint32_t i;
  tree_leb(buf, argc);
  if (argc != 0 && args == NULL) {
    buf->failed = 1;
    return;
  }
  for (i = 0; i < argc; i++)
    tree_encode_node(buf, refs, args[i], 1, depth);
}

static void tree_ends(TreeBuf *buf, const TreeRefs *refs, const Core *const *args,
                      uint32_t argc, unsigned depth) {
  if (argc != 2u || args == NULL || args[0] == NULL || args[1] == NULL) {
    buf->failed = 1;
    return;
  }
  tree_leb(buf, 2u);
  tree_encode_node(buf, refs, args[0], 0, depth);
  tree_encode_node(buf, refs, args[1], 0, depth);
}

static void tree_op(TreeBuf *buf, const TreeRefs *refs, const Core *c, unsigned depth) {
  TreeOpKind kind = tree_op_kind(c->op);
  tree_byte(buf, TREE_TAG_OP);
  tree_byte(buf, (unsigned)kind);
  switch (kind) {
    case TREE_OP_FAMILY:
    case TREE_OP_CTOR:
      tree_text(buf, op_name(refs->m, c->op, c->inst, 0));
      break;
    case TREE_OP_PROJ:
      tree_text(buf, op_name(refs->m, OP_CTOR, c->inst, 0));
      tree_leb(buf, c->field);
      break;
    case TREE_OP_FOLD:
      if (c->op == OP_FOLD_NAT) tree_text(buf, "Nat");
      else if (c->op == OP_FOLD_LIST) tree_text(buf, "List");
      else tree_text(buf, op_name(refs->m, OP_FAMILY, c->inst, 0));
      break;
    case TREE_OP_CARRIER:
      tree_text(buf, op_name(refs->m, c->op, 0, 0));
      tree_carrier(buf, c->inst);
      break;
    case TREE_OP_PLAIN:
      tree_text(buf, op_name(refs->m, c->op, 0, 0));
      break;
    case TREE_OP_ELIM:
      if (c->argc != c->inst + 2u) {
        buf->failed = 1;
        return;
      }
      if (c->field == 0u) {
        if (c->inst == 1u) tree_text(buf, "Unit");
        else if (c->inst == 2u) tree_text(buf, "Sum");
        else {
          buf->failed = 1;
          return;
        }
      } else {
        uint32_t fi = c->field - 1u;
        if (fi >= refs->m->family_count || c->inst != refs->m->families[fi].ctor_count) {
          buf->failed = 1;
          return;
        }
        tree_text(buf, op_name(refs->m, OP_FAMILY, fi, 0));
      }
      break;
  }
  tree_args(buf, refs, c->args, c->argc, depth);
}

/* TAG, then the children a and b with explicit nullability. */
static void tree_pair(TreeBuf *buf, const TreeRefs *refs, unsigned tag, const Core *c,
                      int allow_a_none, unsigned depth) {
  tree_byte(buf, tag);
  tree_encode_node(buf, refs, c->a, allow_a_none, depth);
  tree_encode_node(buf, refs, c->b, 0, depth);
}

static void tree_encode_node(TreeBuf *buf, const TreeRefs *refs, const Core *c,
                             int allow_none, unsigned depth) {
  if (buf->failed) return;
  if (depth >= TREE_MAX_DEPTH) {
    buf->failed = 1;
    return;
  }
  if (c == NULL) {
    if (!allow_none) {
      buf->failed = 1;
      return;
    }
    tree_byte(buf, TREE_TAG_NONE);
    return;
  }
  switch (c->kind) {
    case CORE_VAR:
      tree_byte(buf, TREE_TAG_VAR);
      tree_leb(buf, c->index);
      return;
    case CORE_GLOBAL: tree_global(buf, refs, c->index); return;
    case CORE_NAT:
      tree_byte(buf, TREE_TAG_NAT);
      tree_be64(buf, c->nat);
      return;
    case CORE_UNIV:
      tree_byte(buf, TREE_TAG_UNIV);
      tree_be64(buf, c->nat);
      return;
    case CORE_LAM: tree_pair(buf, refs, TREE_TAG_LAM, c, 1, depth + 1u); return;
    case CORE_PI: tree_pair(buf, refs, TREE_TAG_PI, c, 0, depth + 1u); return;
    case CORE_SIGMA: tree_pair(buf, refs, TREE_TAG_SIGMA, c, 0, depth + 1u); return;
    case CORE_APP: tree_pair(buf, refs, TREE_TAG_APP, c, 0, depth + 1u); return;
    case CORE_OP: tree_op(buf, refs, c, depth + 1u); return;
    case CORE_PLAM:
      if (c->a != NULL || depth + 1u >= TREE_MAX_DEPTH) {
        buf->failed = 1;
        return;
      }
      tree_byte(buf, TREE_TAG_PLAM);
      tree_byte(buf, TREE_TAG_NONE);
      tree_encode_node(buf, refs, c->b, 0, depth + 1u);
      return;
    case CORE_PAPP:
      tree_pair(buf, refs, TREE_TAG_PAPP, c, 0, depth + 1u);
      tree_ends(buf, refs, c->args, c->argc, depth + 1u);
      return;
    case CORE_PATHP:
      if (c->a != NULL || depth + 1u >= TREE_MAX_DEPTH) {
        buf->failed = 1;
        return;
      }
      tree_byte(buf, TREE_TAG_PATHP);
      tree_byte(buf, TREE_TAG_NONE);
      tree_encode_node(buf, refs, c->b, 0, depth + 1u);
      tree_ends(buf, refs, c->args, c->argc, depth + 1u);
      return;
    case CORE_IZERO: tree_byte(buf, TREE_TAG_IZERO); return;
    case CORE_IONE: tree_byte(buf, TREE_TAG_IONE); return;
    case CORE_INEG:
      tree_byte(buf, TREE_TAG_INEG);
      tree_encode_node(buf, refs, c->a, 0, depth + 1u);
      return;
    case CORE_IMEET: tree_pair(buf, refs, TREE_TAG_IMEET, c, 0, depth + 1u); return;
    case CORE_IJOIN: tree_pair(buf, refs, TREE_TAG_IJOIN, c, 0, depth + 1u); return;
  }
  buf->failed = 1;
}

void tree_encode(TreeBuf *buf, const TreeRefs *refs, const Core *c) {
  tree_encode_node(buf, refs, c, 0, 0u);
}

typedef struct {
  const unsigned char *bytes;
  size_t len;
  size_t pos;
  size_t flushed;
  unsigned depth;
  TreeBuf *out;
  const unsigned char *olds;
  const unsigned char *news;
  size_t pairs;
  size_t hits;
} TreeMap;

static int tm_byte(TreeMap *tm, unsigned char *out) {
  if (tm->pos >= tm->len) return 0;
  *out = tm->bytes[tm->pos++];
  return 1;
}

static int tm_skip(TreeMap *tm, size_t n) {
  if (n > tm->len - tm->pos) return 0;
  tm->pos += n;
  return 1;
}

static int tm_leb(TreeMap *tm, uint64_t *out) {
  uint64_t v = 0;
  unsigned shift = 0;
  unsigned char b = 0;
  while (tm_byte(tm, &b)) {
    if (shift == 63u && b > 1u) return 0;
    v |= (uint64_t)(b & 0x7fu) << shift;
    if ((b & 0x80u) == 0u) {
      if (shift > 0u && b == 0u) return 0;
      *out = v;
      return 1;
    }
    if (shift >= 63u) return 0;
    shift += 7u;
  }
  return 0;
}

static int tm_text(TreeMap *tm) {
  uint64_t n = 0;
  if (!tm_leb(tm, &n)) return 0;
  if (n > (uint64_t)(tm->len - tm->pos)) return 0;
  if (n > 0u && memchr(tm->bytes + tm->pos, 0, (size_t)n) != NULL) return 0;
  tm->pos += (size_t)n;
  return 1;
}

static int tm_node(TreeMap *tm, int allow_none);

static int tm_args(TreeMap *tm) {
  uint64_t count = 0;
  uint32_t i;
  if (!tm_leb(tm, &count)) return 0;
  if (count > (uint64_t)(tm->len - tm->pos) || count > (uint64_t)UINT32_MAX) return 0;
  for (i = 0; i < (uint32_t)count; i++) {
    if (!tm_node(tm, 1)) return 0;
  }
  return 1;
}

static int tm_ends(TreeMap *tm) {
  uint64_t count = 0;
  if (!tm_leb(tm, &count) || count != 2u) return 0;
  return tm_node(tm, 0) && tm_node(tm, 0);
}

static int tm_op(TreeMap *tm) {
  unsigned char sb = 0;
  unsigned char byte = 0;
  uint64_t num = 0;
  TreeOpKind kind;
  if (!tm_byte(tm, &sb)) return 0;
  if (sb < (unsigned char)TREE_OP_FAMILY || sb > (unsigned char)TREE_OP_ELIM) return 0;
  kind = (TreeOpKind)sb;
  switch (kind) {
    case TREE_OP_FAMILY:
    case TREE_OP_CTOR:
    case TREE_OP_FOLD:
    case TREE_OP_PLAIN:
    case TREE_OP_ELIM:
      if (!tm_text(tm)) return 0;
      return tm_args(tm);
    case TREE_OP_PROJ:
      if (!tm_text(tm) || !tm_leb(tm, &num)) return 0;
      return tm_args(tm);
    case TREE_OP_CARRIER:
      if (!tm_text(tm) || !tm_byte(tm, &byte)) return 0;
      if (byte < 0x01u || byte > 0x03u) return 0;
      return tm_args(tm);
  }
  return 0;
}

static int tm_def(TreeMap *tm) {
  size_t ref_pos;
  size_t k;
  if (TREE_HASH_BYTES > tm->len - tm->pos) return 0;
  ref_pos = tm->pos;
  tm->pos += TREE_HASH_BYTES;
  for (k = 0; k < tm->pairs; k++) {
    if (memcmp(tm->bytes + ref_pos, tm->olds + k * TREE_HASH_BYTES, TREE_HASH_BYTES) == 0) {
      tm->hits++;
      if (tm->out != NULL) {
        tree_put(tm->out, tm->bytes + tm->flushed, ref_pos - tm->flushed);
        tree_put(tm->out, tm->news + k * TREE_HASH_BYTES, TREE_HASH_BYTES);
        tm->flushed = ref_pos + TREE_HASH_BYTES;
        if (tm->out->failed) return 0;
      }
      break;
    }
  }
  return 1;
}

static int tm_node(TreeMap *tm, int allow_none) {
  unsigned char b = 0;
  unsigned char sub = 0;
  uint64_t num = 0;
  TreeTag tag;
  int ok = 0;
  if (tm->depth >= TREE_MAX_DEPTH) return 0;
  if (!tm_byte(tm, &b)) return 0;
  if (b > (unsigned char)TREE_TAG_IJOIN) return 0;
  tag = (TreeTag)b;
  if (tag == TREE_TAG_NONE) return allow_none ? 1 : 0;
  tm->depth++;
  switch (tag) {
    case TREE_TAG_NONE:
      ok = 0;
      break;
    case TREE_TAG_VAR:
      ok = tm_leb(tm, &num);
      break;
    case TREE_TAG_DEF:
      ok = tm_def(tm);
      break;
    case TREE_TAG_ITEM:
      ok = tm_text(tm);
      break;
    case TREE_TAG_NAT:
    case TREE_TAG_UNIV:
      ok = tm_skip(tm, 8u);
      break;
    case TREE_TAG_LAM:
      ok = tm_node(tm, 1) && tm_node(tm, 0);
      break;
    case TREE_TAG_PLAM:
      ok = tm->depth < TREE_MAX_DEPTH && tm_byte(tm, &sub) && sub == (unsigned char)TREE_TAG_NONE && tm_node(tm, 0);
      break;
    case TREE_TAG_PI:
    case TREE_TAG_SIGMA:
    case TREE_TAG_APP:
    case TREE_TAG_IMEET:
    case TREE_TAG_IJOIN:
      ok = tm_node(tm, 0) && tm_node(tm, 0);
      break;
    case TREE_TAG_INEG:
      ok = tm_node(tm, 0);
      break;
    case TREE_TAG_PAPP:
      ok = tm_node(tm, 0) && tm_node(tm, 0) && tm_ends(tm);
      break;
    case TREE_TAG_PATHP:
      ok = tm->depth < TREE_MAX_DEPTH && tm_byte(tm, &sub) && sub == (unsigned char)TREE_TAG_NONE && tm_node(tm, 0) && tm_ends(tm);
      break;
    case TREE_TAG_OP:
      ok = tm_op(tm);
      break;
    case TREE_TAG_IZERO:
    case TREE_TAG_IONE:
      ok = 1;
      break;
  }
  tm->depth--;
  return ok;
}

int tree_map_refs(TreeBuf *out, const unsigned char *bytes, size_t len,
                  const unsigned char *olds, const unsigned char *news,
                  size_t pairs, size_t *hits) {
  TreeMap tm;
  size_t start_len = out != NULL ? out->len : 0u;
  if (hits != NULL) *hits = 0u;
  if (out != NULL && out->failed) return 0;
  if (bytes == NULL || len == 0u) goto fail;
  if (pairs != 0u && (olds == NULL || (out != NULL && news == NULL))) goto fail;
  memset(&tm, 0, sizeof tm);
  tm.bytes = bytes;
  tm.len = len;
  tm.out = out;
  tm.olds = olds;
  tm.news = news;
  tm.pairs = pairs;
  if (!tm_node(&tm, 0) || tm.pos != tm.len) goto fail;
  if (out != NULL) {
    tree_put(out, bytes + tm.flushed, len - tm.flushed);
    if (out->failed) goto fail;
  }
  if (hits != NULL) *hits = tm.hits;
  return 1;
fail:
  if (out != NULL) {
    out->len = start_len;
    out->failed = 1;
  }
  if (hits != NULL) *hits = 0u;
  return 0;
}

typedef struct {
  TreeMap tm;
  const unsigned char *mutated;
  size_t mutated_count;
  int (*type_ok)(void *ctx, const unsigned char hash[TREE_HASH_BYTES]);
  int (*alias_ok)(void *ctx, const unsigned char hash[TREE_HASH_BYTES]);
  void *ctx;
} TreeScan;

static int ts_text_eq(const unsigned char *bytes, size_t n, const char *word) {
  return strlen(word) == n && memcmp(bytes, word, n) == 0;
}

static int ts_is_mutated(const TreeScan *s, const unsigned char *hash) {
  size_t k;
  for (k = 0; k < s->mutated_count; k++) {
    if (memcmp(s->mutated + k * TREE_HASH_BYTES, hash, TREE_HASH_BYTES) == 0) return 1;
  }
  return 0;
}

static int ts_type(TreeScan *s, int allow_unchanged_def) {
  unsigned char b = 0;
  TreeTag tag;
  if (s->tm.depth >= TREE_MAX_DEPTH || !tm_byte(&s->tm, &b)) return -1;
  if (b > (unsigned char)TREE_TAG_IJOIN) return -1;
  tag = (TreeTag)b;
  if (tag == TREE_TAG_NONE) return -1;
  if (tag == TREE_TAG_PI) {
    int r;
    s->tm.depth++;
    r = ts_type(s, allow_unchanged_def);
    if (r == 1) r = ts_type(s, allow_unchanged_def);
    s->tm.depth--;
    return r;
  }
  if (tag == TREE_TAG_DEF) {
    const unsigned char *h;
    if (!allow_unchanged_def) return 0;
    if (TREE_HASH_BYTES > s->tm.len - s->tm.pos) return -1;
    h = s->tm.bytes + s->tm.pos;
    s->tm.pos += TREE_HASH_BYTES;
    if (ts_is_mutated(s, h)) return 0;
    return s->alias_ok != NULL ? s->alias_ok(s->ctx, h) : 0;
  }
  if (tag == TREE_TAG_OP) {
    unsigned char sb = 0;
    uint64_t n = 0;
    uint64_t argc = 0;
    uint64_t want = 0;
    const unsigned char *name;
    uint32_t i;
    int r = 1;
    if (!tm_byte(&s->tm, &sb)) return -1;
    if (sb != (unsigned char)TREE_OP_PLAIN) return 0;
    if (!tm_leb(&s->tm, &n) || n > (uint64_t)(s->tm.len - s->tm.pos)) return -1;
    name = s->tm.bytes + s->tm.pos;
    s->tm.pos += (size_t)n;
    if (!tm_leb(&s->tm, &argc)) return -1;
    if (ts_text_eq(name, (size_t)n, "Unit") || ts_text_eq(name, (size_t)n, "Nat")) want = 0u;
    else if (ts_text_eq(name, (size_t)n, "Option") || ts_text_eq(name, (size_t)n, "List")) want = 1u;
    else if (ts_text_eq(name, (size_t)n, "Sum") || ts_text_eq(name, (size_t)n, "Prod")) want = 2u;
    else return 0;
    if (argc != want) return 0;
    s->tm.depth++;
    for (i = 0; i < (uint32_t)argc && r == 1; i++)
      r = ts_type(s, allow_unchanged_def);
    s->tm.depth--;
    return r;
  }
  return 0;
}

static int ts_plain_term_ok(const unsigned char *name, size_t n) {
  static const char *const OK[] = {
    "unit", "inl", "inr", "either", "pair", "first", "second",
    "some", "none", "option", "nil", "cons"
  };
  size_t i;
  for (i = 0; i < sizeof OK / sizeof OK[0]; i++) {
    if (ts_text_eq(name, n, OK[i])) return 1;
  }
  return 0;
}

static int ts_term(TreeScan *s) {
  unsigned char b = 0;
  uint64_t num = 0;
  TreeTag tag;
  int r;
  if (s->tm.depth >= TREE_MAX_DEPTH || !tm_byte(&s->tm, &b)) return -1;
  if (b > (unsigned char)TREE_TAG_IJOIN) return -1;
  tag = (TreeTag)b;
  if (tag == TREE_TAG_NONE) return -1;
  if (tag == TREE_TAG_VAR) return tm_leb(&s->tm, &num) ? 1 : -1;
  if (tag == TREE_TAG_NAT) return tm_skip(&s->tm, 8u) ? 1 : -1;
  if (tag == TREE_TAG_DEF) {
    const unsigned char *h;
    if (TREE_HASH_BYTES > s->tm.len - s->tm.pos) return -1;
    h = s->tm.bytes + s->tm.pos;
    s->tm.pos += TREE_HASH_BYTES;
    return s->type_ok != NULL ? s->type_ok(s->ctx, h) : 0;
  }
  if (tag == TREE_TAG_APP) {
    s->tm.depth++;
    r = ts_term(s);
    if (r == 1) r = ts_term(s);
    s->tm.depth--;
    return r;
  }
  if (tag == TREE_TAG_LAM) {
    s->tm.depth++;
    if (s->tm.pos >= s->tm.len) {
      s->tm.depth--;
      return -1;
    }
    if (s->tm.bytes[s->tm.pos] == (unsigned char)TREE_TAG_NONE) {
      s->tm.pos++;
      r = 1;
    } else {
      r = ts_type(s, 1);
    }
    if (r == 1) r = ts_term(s);
    s->tm.depth--;
    return r;
  }
  if (tag == TREE_TAG_OP) {
    unsigned char sb = 0;
    uint64_t n = 0;
    uint64_t argc = 0;
    const unsigned char *name;
    uint32_t i;
    if (!tm_byte(&s->tm, &sb)) return -1;
    if (sb != (unsigned char)TREE_OP_PLAIN) return 0;
    if (!tm_leb(&s->tm, &n) || n > (uint64_t)(s->tm.len - s->tm.pos)) return -1;
    name = s->tm.bytes + s->tm.pos;
    s->tm.pos += (size_t)n;
    if (!ts_plain_term_ok(name, (size_t)n)) return 0;
    if (!tm_leb(&s->tm, &argc) || argc > (uint64_t)UINT32_MAX) return -1;
    s->tm.depth++;
    r = 1;
    for (i = 0; i < (uint32_t)argc && r == 1; i++)
      r = ts_term(s);
    s->tm.depth--;
    return r;
  }
  return 0;
}

int tree_is_simple_type(const unsigned char *bytes, size_t len) {
  TreeScan s;
  int r;
  if (!tree_map_refs(NULL, bytes, len, NULL, NULL, 0u, NULL)) return -1;
  memset(&s, 0, sizeof s);
  s.tm.bytes = bytes;
  s.tm.len = len;
  r = ts_type(&s, 0);
  if (r == 1 && s.tm.pos != s.tm.len) return -1;
  return r;
}

int tree_is_simple_type_alias(const unsigned char *bytes, size_t len,
                              const unsigned char *mutated, size_t mutated_count,
                              int (*alias_ok)(void *ctx, const unsigned char hash[TREE_HASH_BYTES]),
                              void *ctx) {
  TreeScan s;
  int r;
  if (mutated_count != 0u && mutated == NULL) return -1;
  if (!tree_map_refs(NULL, bytes, len, NULL, NULL, 0u, NULL)) return -1;
  memset(&s, 0, sizeof s);
  s.tm.bytes = bytes;
  s.tm.len = len;
  s.mutated = mutated;
  s.mutated_count = mutated_count;
  s.alias_ok = alias_ok;
  s.ctx = ctx;
  r = ts_type(&s, 1);
  if (r == 1 && s.tm.pos != s.tm.len) return -1;
  return r;
}

int tree_is_simple_term(const unsigned char *bytes, size_t len,
                        const unsigned char *mutated, size_t mutated_count,
                        int (*type_ok)(void *ctx, const unsigned char hash[TREE_HASH_BYTES]),
                        int (*alias_ok)(void *ctx, const unsigned char hash[TREE_HASH_BYTES]),
                        void *ctx) {
  TreeScan s;
  int r;
  if (mutated_count != 0u && mutated == NULL) return -1;
  if (!tree_map_refs(NULL, bytes, len, NULL, NULL, 0u, NULL)) return -1;
  memset(&s, 0, sizeof s);
  s.tm.bytes = bytes;
  s.tm.len = len;
  s.mutated = mutated;
  s.mutated_count = mutated_count;
  s.type_ok = type_ok;
  s.alias_ok = alias_ok;
  s.ctx = ctx;
  r = ts_term(&s);
  if (r == 1 && s.tm.pos != s.tm.len) return -1;
  return r;
}
