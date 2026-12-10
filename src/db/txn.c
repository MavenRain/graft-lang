/* JSON transaction target (--txn) and atomic applier (apply-txn) for S7
 * (R1 / E-2, M4, Q-S7-3 (a), Q-S7-4 (a)). Strictly total, integer-only. */
#include "db/txn.h"

#include <stdlib.h>
#include <string.h>

#include "db/export.h"
#include "front/front.h"
#include "front/lexer.h"
#include "front/parser.h"

/* ---- Small growable byte buffer (integer-only, bounded) ---- */

typedef struct {
  unsigned char *data;
  size_t len;
  size_t cap;
  size_t limit;
} TxnBuf;

static void txn_buf_init(TxnBuf *b, size_t limit) {
  b->data = NULL;
  b->len = 0u;
  b->cap = 0u;
  b->limit = limit;
}

static void txn_buf_free(TxnBuf *b) {
  free(b->data);
  b->data = NULL;
  b->len = 0u;
  b->cap = 0u;
}

static int txn_buf_append(TxnBuf *b, const void *src, size_t n) {
  size_t need;
  if (n == 0u) return 1;
  if (n > b->limit || b->len > b->limit - n) return 0;
  need = b->len + n;
  if (need + 1u > b->cap) {
    size_t ncap = b->cap == 0u ? 128u : b->cap;
    unsigned char *grown;
    while (ncap < need + 1u) {
      if (ncap > (b->limit + 1u) / 2u) {
        ncap = b->limit + 1u;
        break;
      }
      ncap *= 2u;
    }
    grown = realloc(b->data, ncap);
    if (grown == NULL) return 0;
    b->data = grown;
    b->cap = ncap;
  }
  memcpy(b->data + b->len, src, n);
  b->len = need;
  b->data[b->len] = '\0';
  return 1;
}

static int txn_buf_append_byte(TxnBuf *b, unsigned char ch) {
  return txn_buf_append(b, &ch, 1u);
}

/* ---- Deterministic JSON writer using store_json* ---- */

static int txn_put_hex(FILE *out, const unsigned char hash[TREE_HASH_BYTES]) {
  unsigned i;
  if (fputc('"', out) == EOF) return 0;
  for (i = 0u; i < TREE_HASH_BYTES; i++) {
    if (fprintf(out, "%02x", hash[i]) < 0) return 0;
  }
  return fputc('"', out) != EOF;
}

int txn_write_summary(const StoreTxnSummary *summary, FILE *out) {
  uint32_t i;
  if (summary == NULL || out == NULL || summary->ns == NULL
      || summary->checker_hash == NULL || summary->base_root == NULL
      || summary->post_root == NULL)
    return 0;
  fputs("{\"schema\":", out);
  store_json(out, TXN_SCHEMA);
  fputs(",\"checker_hash\":", out);
  if (!txn_put_hex(out, summary->checker_hash)) return 0;
  fputs(",\"namespace\":", out);
  store_json(out, summary->ns);
  fputs(",\"base_root\":", out);
  if (!txn_put_hex(out, summary->base_root)) return 0;
  fputs(",\"targets\":[", out);
  for (i = 0u; i < summary->target_count; i++) {
    if (i > 0u) fputc(',', out);
    fputs("{\"name\":", out);
    store_json(out, summary->targets[i].name);
    fputs(",\"hash\":", out);
    if (!txn_put_hex(out, summary->targets[i].hash)) return 0;
    fputc('}', out);
  }
  fputs("],\"defs\":[", out);
  for (i = 0u; i < summary->def_count; i++) {
    if (i > 0u) fputc(',', out);
    fputs("{\"name\":", out);
    store_json(out, summary->defs[i].name);
    fputs(",\"text\":", out);
    store_json_bytes(out, summary->defs[i].text, summary->defs[i].text_len);
    fputc('}', out);
  }
  fputs("],\"new_hashes\":[", out);
  for (i = 0u; i < summary->new_hash_count; i++) {
    if (i > 0u) fputc(',', out);
    if (!txn_put_hex(out, summary->new_hashes + (size_t)i * TREE_HASH_BYTES)) return 0;
  }
  fputs("],\"repoints\":[", out);
  for (i = 0u; i < summary->repoint_count; i++) {
    if (i > 0u) fputc(',', out);
    fputs("{\"name\":", out);
    store_json(out, summary->repoints[i].name);
    fputs(",\"old\":", out);
    if (!txn_put_hex(out, summary->repoints[i].old_hash)) return 0;
    fputs(",\"new\":", out);
    if (!txn_put_hex(out, summary->repoints[i].new_hash)) return 0;
    fputc('}', out);
  }
  fputs("],\"post_root\":", out);
  if (!txn_put_hex(out, summary->post_root)) return 0;
  fprintf(out,
          ",\"counts\":{\"defs\":%u,\"types\":%u,\"refs\":%u,\"names\":%u,"
          "\"repointed\":%u,\"rehashed\":%u,\"rechecked\":%u,\"laws\":%u}",
          summary->defs_count, summary->types_count, summary->refs_count,
          summary->names_count, summary->repointed_count, summary->rehashed_count,
          summary->rechecked_count, summary->laws_count);
  fprintf(out, ",\"laws\":{\"l2_checks\":%u,\"law_cost\":%u,\"verdict\":\"ok\"}}\n",
          summary->law_cost, summary->law_cost);
  return !ferror(out);
}

int txn_emit_file_hook(void *ctx, const StoreTxnSummary *summary,
                       StoreFaultKind *fault_kind,
                       char *fault_name, size_t fault_name_cap,
                       char *fault_constraint, size_t fault_constraint_cap) {
  const TxnEmitTarget *target = ctx;
  const char *out_path = target != NULL ? target->out_path : NULL;
  FILE *f;
  int ok;
  if (fault_name != NULL && fault_name_cap > 0u) fault_name[0] = '\0';
  if (summary == NULL || summary->repoint_count == 0u) {
    if (fault_kind != NULL) *fault_kind = STORE_KIND_TXN;
    if (fault_constraint != NULL && fault_constraint_cap > 0u)
      snprintf(fault_constraint, fault_constraint_cap, "empty transaction");
    return 0;
  }
  if (out_path == NULL || out_path[0] == '\0') {
    if (fault_kind != NULL) *fault_kind = STORE_KIND_TXN;
    if (fault_constraint != NULL && fault_constraint_cap > 0u)
      snprintf(fault_constraint, fault_constraint_cap, "malformed");
    return 0;
  }
  f = fopen(out_path, "wb");
  if (f == NULL) {
    if (fault_kind != NULL) *fault_kind = STORE_KIND_DB;
    if (fault_constraint != NULL && fault_constraint_cap > 0u)
      snprintf(fault_constraint, fault_constraint_cap, "Full");
    return 0;
  }
  ok = txn_write_summary(summary, f);
  if (fclose(f) != 0) ok = 0;
  if (!ok) {
    remove(out_path);
    if (fault_kind != NULL) *fault_kind = STORE_KIND_DB;
    if (fault_constraint != NULL && fault_constraint_cap > 0u)
      snprintf(fault_constraint, fault_constraint_cap, "Full");
    return 0;
  }
  return 1;
}

/* ---- Total integer-only JSON reader (modeled on AJsonCur) ---- */

typedef struct {
  const unsigned char *s;
  size_t len;
  size_t pos;
  uint32_t depth;
} TJsonCur;

void txn_doc_free(TxnDoc *doc) {
  uint32_t i;
  if (doc == NULL) return;
  free(doc->ns);
  for (i = 0u; i < doc->target_count; i++) free(doc->targets[i].name);
  free(doc->targets);
  for (i = 0u; i < doc->def_count; i++) {
    free(doc->defs[i].name);
    free(doc->defs[i].text);
  }
  free(doc->defs);
  free(doc->new_hashes);
  for (i = 0u; i < doc->repoint_count; i++) free(doc->repoints[i].name);
  free(doc->repoints);
  memset(doc, 0, sizeof *doc);
}

static void tj_skip_ws(TJsonCur *c) {
  while (c->pos < c->len) {
    unsigned char ch = c->s[c->pos];
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') c->pos++;
    else break;
  }
}

static TxnParseStatus tj_need(TJsonCur *c, unsigned char want) {
  tj_skip_ws(c);
  if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
  if (c->s[c->pos] != want) return TXN_PARSE_MALFORMED;
  c->pos++;
  return TXN_PARSE_OK;
}

static int tj_hex_any(unsigned char ch) {
  if (ch >= '0' && ch <= '9') return (int)(ch - '0');
  if (ch >= 'a' && ch <= 'f') return 10 + (int)(ch - 'a');
  if (ch >= 'A' && ch <= 'F') return 10 + (int)(ch - 'A');
  return -1;
}

static int tj_hex_lower(unsigned char ch) {
  if (ch >= '0' && ch <= '9') return (int)(ch - '0');
  if (ch >= 'a' && ch <= 'f') return 10 + (int)(ch - 'a');
  return -1;
}

static TxnParseStatus tj_read_hex4(TJsonCur *c, uint32_t *out) {
  uint32_t v = 0u;
  uint32_t i;
  for (i = 0u; i < 4u; i++) {
    int d;
    if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
    d = tj_hex_any(c->s[c->pos++]);
    if (d < 0) return TXN_PARSE_MALFORMED;
    v = (v << 4u) | (uint32_t)d;
  }
  *out = v;
  return TXN_PARSE_OK;
}

static TxnParseStatus tj_emit_utf8(TxnBuf *out, uint32_t cp) {
  unsigned char buf[4];
  if (cp == 0u) return TXN_PARSE_MALFORMED;
  if (cp <= 0x7fu) {
    buf[0] = (unsigned char)cp;
    return txn_buf_append(out, buf, 1u) ? TXN_PARSE_OK : TXN_PARSE_NOMEM;
  }
  if (cp <= 0x7ffu) {
    buf[0] = (unsigned char)(0xc0u | (cp >> 6u));
    buf[1] = (unsigned char)(0x80u | (cp & 0x3fu));
    return txn_buf_append(out, buf, 2u) ? TXN_PARSE_OK : TXN_PARSE_NOMEM;
  }
  if (cp <= 0xffffu) {
    buf[0] = (unsigned char)(0xe0u | (cp >> 12u));
    buf[1] = (unsigned char)(0x80u | ((cp >> 6u) & 0x3fu));
    buf[2] = (unsigned char)(0x80u | (cp & 0x3fu));
    return txn_buf_append(out, buf, 3u) ? TXN_PARSE_OK : TXN_PARSE_NOMEM;
  }
  if (cp <= 0x10ffffu) {
    buf[0] = (unsigned char)(0xf0u | (cp >> 18u));
    buf[1] = (unsigned char)(0x80u | ((cp >> 12u) & 0x3fu));
    buf[2] = (unsigned char)(0x80u | ((cp >> 6u) & 0x3fu));
    buf[3] = (unsigned char)(0x80u | (cp & 0x3fu));
    return txn_buf_append(out, buf, 4u) ? TXN_PARSE_OK : TXN_PARSE_NOMEM;
  }
  return TXN_PARSE_MALFORMED;
}

/* Parses one JSON string. When OUT != NULL, appends decoded UTF-8 bytes
 * (rejecting NUL codepoints). */
static TxnParseStatus tj_parse_string_buf(TJsonCur *c, TxnBuf *out) {
  tj_skip_ws(c);
  if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
  if (c->s[c->pos] != '"') return TXN_PARSE_MALFORMED;
  c->pos++;
  while (c->pos < c->len) {
    unsigned char ch = c->s[c->pos++];
    if (ch == '"') return TXN_PARSE_OK;
    if (ch < 0x20u) return TXN_PARSE_MALFORMED;
    if (ch == '\\') {
      if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
      ch = c->s[c->pos++];
      switch (ch) {
        case '"':
        case '\\':
        case '/':
          if (out != NULL && !txn_buf_append_byte(out, ch)) return TXN_PARSE_NOMEM;
          break;
        case 'b':
          if (out != NULL && !txn_buf_append_byte(out, '\b')) return TXN_PARSE_NOMEM;
          break;
        case 'f':
          if (out != NULL && !txn_buf_append_byte(out, '\f')) return TXN_PARSE_NOMEM;
          break;
        case 'n':
          if (out != NULL && !txn_buf_append_byte(out, '\n')) return TXN_PARSE_NOMEM;
          break;
        case 'r':
          if (out != NULL && !txn_buf_append_byte(out, '\r')) return TXN_PARSE_NOMEM;
          break;
        case 't':
          if (out != NULL && !txn_buf_append_byte(out, '\t')) return TXN_PARSE_NOMEM;
          break;
        case 'u': {
          uint32_t u1 = 0u;
          TxnParseStatus st = tj_read_hex4(c, &u1);
          if (st != TXN_PARSE_OK) return st;
          if (u1 >= 0xd800u && u1 <= 0xdbffu) {
            uint32_t u2 = 0u;
            uint32_t cp;
            if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
            if (c->s[c->pos] != '\\') return TXN_PARSE_MALFORMED;
            c->pos++;
            if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
            if (c->s[c->pos] != 'u') return TXN_PARSE_MALFORMED;
            c->pos++;
            st = tj_read_hex4(c, &u2);
            if (st != TXN_PARSE_OK) return st;
            if (u2 < 0xdc00u || u2 > 0xdfffu) return TXN_PARSE_MALFORMED;
            cp = 0x10000u + (((u1 - 0xd800u) << 10u) | (u2 - 0xdc00u));
            if (out != NULL) {
              st = tj_emit_utf8(out, cp);
              if (st != TXN_PARSE_OK) return st;
            }
          } else if (u1 >= 0xdc00u && u1 <= 0xdfffu) {
            return TXN_PARSE_MALFORMED;
          } else if (out != NULL) {
            st = tj_emit_utf8(out, u1);
            if (st != TXN_PARSE_OK) return st;
          } else if (u1 == 0u) {
            return TXN_PARSE_MALFORMED;
          }
          break;
        }
        default:
          return TXN_PARSE_MALFORMED;
      }
    } else if (out != NULL) {
      if (!txn_buf_append_byte(out, ch)) return TXN_PARSE_NOMEM;
    }
  }
  return TXN_PARSE_TRUNCATED;
}

static TxnParseStatus tj_parse_cstr(TJsonCur *c, int allow_empty,
                                    char **out_str, size_t *out_len) {
  TxnBuf b;
  TxnParseStatus st;
  char *res;
  *out_str = NULL;
  if (out_len != NULL) *out_len = 0u;
  txn_buf_init(&b, TXN_MAX_BYTES);
  st = tj_parse_string_buf(c, &b);
  if (st != TXN_PARSE_OK) {
    txn_buf_free(&b);
    return st;
  }
  if (!allow_empty && b.len == 0u) {
    txn_buf_free(&b);
    return TXN_PARSE_MALFORMED;
  }
  if (b.data == NULL) {
    res = malloc(1u);
    if (res == NULL) return TXN_PARSE_NOMEM;
    res[0] = '\0';
  } else {
    res = (char *)b.data;
  }
  *out_str = res;
  if (out_len != NULL) *out_len = b.len;
  return TXN_PARSE_OK;
}

static TxnParseStatus tj_expect_key(TJsonCur *c, const char *key) {
  TxnBuf b;
  TxnParseStatus st;
  size_t klen = strlen(key);
  txn_buf_init(&b, 128u);
  st = tj_parse_string_buf(c, &b);
  if (st != TXN_PARSE_OK) {
    txn_buf_free(&b);
    return st == TXN_PARSE_NOMEM ? TXN_PARSE_MALFORMED : st;
  }
  if (b.len != klen || (klen > 0u && memcmp(b.data, key, klen) != 0)) {
    txn_buf_free(&b);
    return TXN_PARSE_MALFORMED;
  }
  txn_buf_free(&b);
  return tj_need(c, ':');
}

static TxnParseStatus tj_parse_hex32(TJsonCur *c, unsigned char out[TREE_HASH_BYTES]) {
  TxnBuf b;
  TxnParseStatus st;
  unsigned i;
  txn_buf_init(&b, 128u);
  st = tj_parse_string_buf(c, &b);
  if (st != TXN_PARSE_OK) {
    txn_buf_free(&b);
    return st == TXN_PARSE_NOMEM ? TXN_PARSE_MALFORMED : st;
  }
  if (b.len != TREE_HASH_BYTES * 2u) {
    txn_buf_free(&b);
    return TXN_PARSE_MALFORMED;
  }
  for (i = 0u; i < TREE_HASH_BYTES; i++) {
    int hi = tj_hex_lower(b.data[2u * i]);
    int lo = tj_hex_lower(b.data[2u * i + 1u]);
    if (hi < 0 || lo < 0) {
      txn_buf_free(&b);
      return TXN_PARSE_MALFORMED;
    }
    out[i] = (unsigned char)((hi << 4) | lo);
  }
  txn_buf_free(&b);
  return TXN_PARSE_OK;
}

static TxnParseStatus tj_parse_u32(TJsonCur *c, uint32_t *out) {
  uint32_t v = 0u;
  size_t digits = 0u;
  tj_skip_ws(c);
  if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
  if (c->s[c->pos] < '0' || c->s[c->pos] > '9') return TXN_PARSE_MALFORMED;
  if (c->s[c->pos] == '0') {
    c->pos++;
    if (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9')
      return TXN_PARSE_MALFORMED;
    if (c->pos < c->len && (c->s[c->pos] == '.' || c->s[c->pos] == 'e' || c->s[c->pos] == 'E'))
      return TXN_PARSE_MALFORMED;
    *out = 0u;
    return TXN_PARSE_OK;
  }
  while (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9') {
    uint32_t d = (uint32_t)(c->s[c->pos++] - '0');
    if (v > (UINT32_MAX - d) / 10u) return TXN_PARSE_MALFORMED;
    v = v * 10u + d;
    digits++;
  }
  if (digits == 0u) return TXN_PARSE_MALFORMED;
  if (c->pos < c->len && (c->s[c->pos] == '.' || c->s[c->pos] == 'e' || c->s[c->pos] == 'E'))
    return TXN_PARSE_MALFORMED;
  *out = v;
  return TXN_PARSE_OK;
}

/* Strictly validates and skips one JSON value (used when schema differs so
 * truncated or syntactically malformed JSON still takes precedence). */
static TxnParseStatus tj_skip_value(TJsonCur *c) {
  unsigned char ch;
  tj_skip_ws(c);
  if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
  ch = c->s[c->pos];
  if (ch == '"') return tj_parse_string_buf(c, NULL);
  if (ch == '{') {
    if (c->depth >= TXN_MAX_DEPTH) return TXN_PARSE_MALFORMED;
    c->depth++;
    c->pos++;
    tj_skip_ws(c);
    if (c->pos >= c->len) {
      c->depth--;
      return TXN_PARSE_TRUNCATED;
    }
    if (c->s[c->pos] == '}') {
      c->pos++;
      c->depth--;
      return TXN_PARSE_OK;
    }
    for (;;) {
      TxnParseStatus st = tj_parse_string_buf(c, NULL);
      if (st != TXN_PARSE_OK) {
        c->depth--;
        return st;
      }
      st = tj_need(c, ':');
      if (st != TXN_PARSE_OK) {
        c->depth--;
        return st;
      }
      st = tj_skip_value(c);
      if (st != TXN_PARSE_OK) {
        c->depth--;
        return st;
      }
      tj_skip_ws(c);
      if (c->pos >= c->len) {
        c->depth--;
        return TXN_PARSE_TRUNCATED;
      }
      if (c->s[c->pos] == '}') {
        c->pos++;
        c->depth--;
        return TXN_PARSE_OK;
      }
      if (c->s[c->pos] != ',') {
        c->depth--;
        return TXN_PARSE_MALFORMED;
      }
      c->pos++;
    }
  }
  if (ch == '[') {
    if (c->depth >= TXN_MAX_DEPTH) return TXN_PARSE_MALFORMED;
    c->depth++;
    c->pos++;
    tj_skip_ws(c);
    if (c->pos >= c->len) {
      c->depth--;
      return TXN_PARSE_TRUNCATED;
    }
    if (c->s[c->pos] == ']') {
      c->pos++;
      c->depth--;
      return TXN_PARSE_OK;
    }
    for (;;) {
      TxnParseStatus st = tj_skip_value(c);
      if (st != TXN_PARSE_OK) {
        c->depth--;
        return st;
      }
      tj_skip_ws(c);
      if (c->pos >= c->len) {
        c->depth--;
        return TXN_PARSE_TRUNCATED;
      }
      if (c->s[c->pos] == ']') {
        c->pos++;
        c->depth--;
        return TXN_PARSE_OK;
      }
      if (c->s[c->pos] != ',') {
        c->depth--;
        return TXN_PARSE_MALFORMED;
      }
      c->pos++;
    }
  }
  if (ch == 't') {
    if (c->len - c->pos < 4u) return TXN_PARSE_TRUNCATED;
    if (memcmp(c->s + c->pos, "true", 4u) != 0) return TXN_PARSE_MALFORMED;
    c->pos += 4u;
    return TXN_PARSE_OK;
  }
  if (ch == 'f') {
    if (c->len - c->pos < 5u) return TXN_PARSE_TRUNCATED;
    if (memcmp(c->s + c->pos, "false", 5u) != 0) return TXN_PARSE_MALFORMED;
    c->pos += 5u;
    return TXN_PARSE_OK;
  }
  if (ch == 'n') {
    if (c->len - c->pos < 4u) return TXN_PARSE_TRUNCATED;
    if (memcmp(c->s + c->pos, "null", 4u) != 0) return TXN_PARSE_MALFORMED;
    c->pos += 4u;
    return TXN_PARSE_OK;
  }
  if (ch == '-' || (ch >= '0' && ch <= '9')) {
    if (ch == '-') {
      c->pos++;
      if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
    }
    if (c->s[c->pos] == '0') {
      c->pos++;
    } else if (c->s[c->pos] >= '1' && c->s[c->pos] <= '9') {
      while (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9') c->pos++;
    } else {
      return TXN_PARSE_MALFORMED;
    }
    if (c->pos < c->len && c->s[c->pos] == '.') {
      c->pos++;
      if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
      if (c->s[c->pos] < '0' || c->s[c->pos] > '9') return TXN_PARSE_MALFORMED;
      while (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9') c->pos++;
    }
    if (c->pos < c->len && (c->s[c->pos] == 'e' || c->s[c->pos] == 'E')) {
      c->pos++;
      if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
      if (c->s[c->pos] == '+' || c->s[c->pos] == '-') {
        c->pos++;
        if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
      }
      if (c->s[c->pos] < '0' || c->s[c->pos] > '9') return TXN_PARSE_MALFORMED;
      while (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9') c->pos++;
    }
    return TXN_PARSE_OK;
  }
  return TXN_PARSE_MALFORMED;
}

static TxnParseStatus tj_parse_targets(TJsonCur *c, TxnDoc *doc) {
  TxnParseStatus st = tj_need(c, '[');
  uint32_t cap = 0u;
  if (st != TXN_PARSE_OK) return st;
  tj_skip_ws(c);
  if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
  if (c->s[c->pos] == ']') {
    c->pos++;
    return TXN_PARSE_OK;
  }
  for (;;) {
    TxnTarget item;
    memset(&item, 0, sizeof item);
    if (doc->target_count >= TXN_MAX_ITEMS) return TXN_PARSE_MALFORMED;
    st = tj_need(c, '{');
    if (st == TXN_PARSE_OK) st = tj_expect_key(c, "name");
    if (st == TXN_PARSE_OK) st = tj_parse_cstr(c, 0, &item.name, NULL);
    if (st == TXN_PARSE_OK) st = tj_need(c, ',');
    if (st == TXN_PARSE_OK) st = tj_expect_key(c, "hash");
    if (st == TXN_PARSE_OK) st = tj_parse_hex32(c, item.hash);
    if (st == TXN_PARSE_OK) st = tj_need(c, '}');
    if (st != TXN_PARSE_OK) {
      free(item.name);
      return st;
    }
    if (doc->target_count == cap) {
      uint32_t ncap = cap == 0u ? 8u : cap * 2u;
      TxnTarget *grown = realloc(doc->targets, (size_t)ncap * sizeof *grown);
      if (grown == NULL) {
        free(item.name);
        return TXN_PARSE_NOMEM;
      }
      doc->targets = grown;
      cap = ncap;
    }
    doc->targets[doc->target_count++] = item;
    tj_skip_ws(c);
    if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
    if (c->s[c->pos] == ']') {
      c->pos++;
      return TXN_PARSE_OK;
    }
    if (c->s[c->pos] != ',') return TXN_PARSE_MALFORMED;
    c->pos++;
  }
}

static TxnParseStatus tj_parse_defs(TJsonCur *c, TxnDoc *doc) {
  TxnParseStatus st = tj_need(c, '[');
  uint32_t cap = 0u;
  if (st != TXN_PARSE_OK) return st;
  tj_skip_ws(c);
  if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
  if (c->s[c->pos] == ']') {
    c->pos++;
    return TXN_PARSE_OK;
  }
  for (;;) {
    TxnDef item;
    memset(&item, 0, sizeof item);
    if (doc->def_count >= TXN_MAX_ITEMS) return TXN_PARSE_MALFORMED;
    st = tj_need(c, '{');
    if (st == TXN_PARSE_OK) st = tj_expect_key(c, "name");
    if (st == TXN_PARSE_OK) st = tj_parse_cstr(c, 0, &item.name, NULL);
    if (st == TXN_PARSE_OK) st = tj_need(c, ',');
    if (st == TXN_PARSE_OK) st = tj_expect_key(c, "text");
    if (st == TXN_PARSE_OK) st = tj_parse_cstr(c, 0, &item.text, &item.text_len);
    if (st == TXN_PARSE_OK) st = tj_need(c, '}');
    if (st != TXN_PARSE_OK) {
      free(item.name);
      free(item.text);
      return st;
    }
    if (doc->def_count == cap) {
      uint32_t ncap = cap == 0u ? 8u : cap * 2u;
      TxnDef *grown = realloc(doc->defs, (size_t)ncap * sizeof *grown);
      if (grown == NULL) {
        free(item.name);
        free(item.text);
        return TXN_PARSE_NOMEM;
      }
      doc->defs = grown;
      cap = ncap;
    }
    doc->defs[doc->def_count++] = item;
    tj_skip_ws(c);
    if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
    if (c->s[c->pos] == ']') {
      c->pos++;
      return TXN_PARSE_OK;
    }
    if (c->s[c->pos] != ',') return TXN_PARSE_MALFORMED;
    c->pos++;
  }
}

static TxnParseStatus tj_parse_new_hashes(TJsonCur *c, TxnDoc *doc) {
  TxnParseStatus st = tj_need(c, '[');
  uint32_t cap = 0u;
  if (st != TXN_PARSE_OK) return st;
  tj_skip_ws(c);
  if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
  if (c->s[c->pos] == ']') {
    c->pos++;
    return TXN_PARSE_OK;
  }
  for (;;) {
    unsigned char h[TREE_HASH_BYTES];
    if (doc->new_hash_count >= TXN_MAX_ITEMS) return TXN_PARSE_MALFORMED;
    st = tj_parse_hex32(c, h);
    if (st != TXN_PARSE_OK) return st;
    if (doc->new_hash_count == cap) {
      uint32_t ncap = cap == 0u ? 8u : cap * 2u;
      unsigned char *grown = realloc(doc->new_hashes, (size_t)ncap * TREE_HASH_BYTES);
      if (grown == NULL) return TXN_PARSE_NOMEM;
      doc->new_hashes = grown;
      cap = ncap;
    }
    memcpy(doc->new_hashes + (size_t)doc->new_hash_count * TREE_HASH_BYTES, h, TREE_HASH_BYTES);
    doc->new_hash_count++;
    tj_skip_ws(c);
    if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
    if (c->s[c->pos] == ']') {
      c->pos++;
      return TXN_PARSE_OK;
    }
    if (c->s[c->pos] != ',') return TXN_PARSE_MALFORMED;
    c->pos++;
  }
}

static TxnParseStatus tj_parse_repoints(TJsonCur *c, TxnDoc *doc) {
  TxnParseStatus st = tj_need(c, '[');
  uint32_t cap = 0u;
  if (st != TXN_PARSE_OK) return st;
  tj_skip_ws(c);
  if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
  if (c->s[c->pos] == ']') {
    c->pos++;
    return TXN_PARSE_OK;
  }
  for (;;) {
    TxnRepoint item;
    memset(&item, 0, sizeof item);
    if (doc->repoint_count >= TXN_MAX_ITEMS) return TXN_PARSE_MALFORMED;
    st = tj_need(c, '{');
    if (st == TXN_PARSE_OK) st = tj_expect_key(c, "name");
    if (st == TXN_PARSE_OK) st = tj_parse_cstr(c, 0, &item.name, NULL);
    if (st == TXN_PARSE_OK) st = tj_need(c, ',');
    if (st == TXN_PARSE_OK) st = tj_expect_key(c, "old");
    if (st == TXN_PARSE_OK) st = tj_parse_hex32(c, item.old_hash);
    if (st == TXN_PARSE_OK) st = tj_need(c, ',');
    if (st == TXN_PARSE_OK) st = tj_expect_key(c, "new");
    if (st == TXN_PARSE_OK) st = tj_parse_hex32(c, item.new_hash);
    if (st == TXN_PARSE_OK) st = tj_need(c, '}');
    if (st != TXN_PARSE_OK) {
      free(item.name);
      return st;
    }
    if (doc->repoint_count == cap) {
      uint32_t ncap = cap == 0u ? 8u : cap * 2u;
      TxnRepoint *grown = realloc(doc->repoints, (size_t)ncap * sizeof *grown);
      if (grown == NULL) {
        free(item.name);
        return TXN_PARSE_NOMEM;
      }
      doc->repoints = grown;
      cap = ncap;
    }
    doc->repoints[doc->repoint_count++] = item;
    tj_skip_ws(c);
    if (c->pos >= c->len) return TXN_PARSE_TRUNCATED;
    if (c->s[c->pos] == ']') {
      c->pos++;
      return TXN_PARSE_OK;
    }
    if (c->s[c->pos] != ',') return TXN_PARSE_MALFORMED;
    c->pos++;
  }
}

static TxnParseStatus tj_parse_counts(TJsonCur *c, TxnCounts *counts) {
  uint32_t v = 0u;
  TxnParseStatus st = tj_need(c, '{');
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "defs");
  if (st == TXN_PARSE_OK) { st = tj_parse_u32(c, &v); counts->defs = v; }
  if (st == TXN_PARSE_OK) st = tj_need(c, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "types");
  if (st == TXN_PARSE_OK) { st = tj_parse_u32(c, &v); counts->types = v; }
  if (st == TXN_PARSE_OK) st = tj_need(c, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "refs");
  if (st == TXN_PARSE_OK) { st = tj_parse_u32(c, &v); counts->refs = v; }
  if (st == TXN_PARSE_OK) st = tj_need(c, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "names");
  if (st == TXN_PARSE_OK) { st = tj_parse_u32(c, &v); counts->names = v; }
  if (st == TXN_PARSE_OK) st = tj_need(c, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "repointed");
  if (st == TXN_PARSE_OK) { st = tj_parse_u32(c, &v); counts->repointed = v; }
  if (st == TXN_PARSE_OK) st = tj_need(c, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "rehashed");
  if (st == TXN_PARSE_OK) { st = tj_parse_u32(c, &v); counts->rehashed = v; }
  if (st == TXN_PARSE_OK) st = tj_need(c, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "rechecked");
  if (st == TXN_PARSE_OK) { st = tj_parse_u32(c, &v); counts->rechecked = v; }
  if (st == TXN_PARSE_OK) st = tj_need(c, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "laws");
  if (st == TXN_PARSE_OK) { st = tj_parse_u32(c, &v); counts->laws = v; }
  if (st == TXN_PARSE_OK) st = tj_need(c, '}');
  return st;
}

static TxnParseStatus tj_parse_laws(TJsonCur *c, TxnDoc *doc, int *bad_verdict) {
  char *verdict = NULL;
  TxnParseStatus st = tj_need(c, '{');
  *bad_verdict = 0;
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "l2_checks");
  if (st == TXN_PARSE_OK) st = tj_parse_u32(c, &doc->l2_checks);
  if (st == TXN_PARSE_OK) st = tj_need(c, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "law_cost");
  if (st == TXN_PARSE_OK) st = tj_parse_u32(c, &doc->law_cost);
  if (st == TXN_PARSE_OK) st = tj_need(c, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(c, "verdict");
  if (st == TXN_PARSE_OK) st = tj_parse_cstr(c, 0, &verdict, NULL);
  if (st == TXN_PARSE_OK) st = tj_need(c, '}');
  if (st == TXN_PARSE_OK) {
    if (strcmp(verdict, "ok") != 0) *bad_verdict = 1;
    else if (doc->l2_checks == 0u || doc->law_cost == 0u) st = TXN_PARSE_MALFORMED;
  }
  free(verdict);
  return st;
}

TxnParseStatus txn_doc_parse(const char *bytes, size_t len, TxnDoc *out) {
  TJsonCur cur;
  TxnParseStatus st;
  char *schema = NULL;
  int bad_verdict = 0;
  memset(out, 0, sizeof *out);
  if (bytes == NULL || len == 0u) return TXN_PARSE_TRUNCATED;
  if (len > TXN_MAX_BYTES) return TXN_PARSE_MALFORMED;
  cur.s = (const unsigned char *)bytes;
  cur.len = len;
  cur.pos = 0u;
  cur.depth = 0u;

  st = tj_need(&cur, '{');
  if (st != TXN_PARSE_OK) goto fail;
  st = tj_expect_key(&cur, "schema");
  if (st != TXN_PARSE_OK) goto fail;
  st = tj_parse_cstr(&cur, 1, &schema, NULL);
  if (st != TXN_PARSE_OK) goto fail;
  if (strcmp(schema, TXN_SCHEMA) != 0) {
    free(schema);
    schema = NULL;
    for (;;) {
      tj_skip_ws(&cur);
      if (cur.pos >= cur.len) {
        st = TXN_PARSE_TRUNCATED;
        goto fail;
      }
      if (cur.s[cur.pos] == '}') {
        cur.pos++;
        break;
      }
      if (cur.s[cur.pos] != ',') {
        st = TXN_PARSE_MALFORMED;
        goto fail;
      }
      cur.pos++;
      st = tj_parse_string_buf(&cur, NULL);
      if (st != TXN_PARSE_OK) goto fail;
      st = tj_need(&cur, ':');
      if (st != TXN_PARSE_OK) goto fail;
      st = tj_skip_value(&cur);
      if (st != TXN_PARSE_OK) goto fail;
    }
    tj_skip_ws(&cur);
    st = cur.pos == cur.len ? TXN_PARSE_SCHEMA : TXN_PARSE_MALFORMED;
    goto fail;
  }
  free(schema);
  schema = NULL;

  if (st == TXN_PARSE_OK) st = tj_need(&cur, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(&cur, "checker_hash");
  if (st == TXN_PARSE_OK) st = tj_parse_hex32(&cur, out->checker_hash);
  if (st == TXN_PARSE_OK) st = tj_need(&cur, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(&cur, "namespace");
  if (st == TXN_PARSE_OK) st = tj_parse_cstr(&cur, 0, &out->ns, NULL);
  if (st == TXN_PARSE_OK) st = tj_need(&cur, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(&cur, "base_root");
  if (st == TXN_PARSE_OK) st = tj_parse_hex32(&cur, out->base_root);
  if (st == TXN_PARSE_OK) st = tj_need(&cur, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(&cur, "targets");
  if (st == TXN_PARSE_OK) st = tj_parse_targets(&cur, out);
  if (st == TXN_PARSE_OK) st = tj_need(&cur, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(&cur, "defs");
  if (st == TXN_PARSE_OK) st = tj_parse_defs(&cur, out);
  if (st == TXN_PARSE_OK) st = tj_need(&cur, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(&cur, "new_hashes");
  if (st == TXN_PARSE_OK) st = tj_parse_new_hashes(&cur, out);
  if (st == TXN_PARSE_OK) st = tj_need(&cur, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(&cur, "repoints");
  if (st == TXN_PARSE_OK) st = tj_parse_repoints(&cur, out);
  if (st == TXN_PARSE_OK) st = tj_need(&cur, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(&cur, "post_root");
  if (st == TXN_PARSE_OK) st = tj_parse_hex32(&cur, out->post_root);
  if (st == TXN_PARSE_OK) st = tj_need(&cur, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(&cur, "counts");
  if (st == TXN_PARSE_OK) st = tj_parse_counts(&cur, &out->counts);
  if (st == TXN_PARSE_OK) st = tj_need(&cur, ',');
  if (st == TXN_PARSE_OK) st = tj_expect_key(&cur, "laws");
  if (st == TXN_PARSE_OK) st = tj_parse_laws(&cur, out, &bad_verdict);
  if (st == TXN_PARSE_OK) st = tj_need(&cur, '}');
  if (st != TXN_PARSE_OK) goto fail;
  tj_skip_ws(&cur);
  if (cur.pos != cur.len) {
    st = TXN_PARSE_MALFORMED;
    goto fail;
  }
  if (bad_verdict) {
    st = TXN_PARSE_LAW_VERDICT;
    goto fail;
  }
  return TXN_PARSE_OK;

fail:
  free(schema);
  txn_doc_free(out);
  return st;
}

/* ---- Full re-derive atomic applier (apply-txn) ---- */

typedef struct {
  const char *name;
  const char *def_ptr;
  size_t def_len;
} TxnExportDef;

typedef struct {
  char *name;
  unsigned char hash[TREE_HASH_BYTES];
} TxnNsName;

typedef struct {
  Arena *arena;
  const char *path;
  const char *text;
  size_t len;
  CheckMode mode;
  Machine m2;
  Diag diag;
} TxnRecheckCtx;

static int txn_diag_is_law(const char *code) {
  if (code == NULL) return 0;
  return strcmp(code, "PATH_END") == 0
      || strcmp(code, "PATH_OVER") == 0
      || strcmp(code, "GLUE_EQUIV") == 0;
}

static const char *txn_diag_name(const Diag *diag) {
  if (diag == NULL || strcmp(diag->def, "-") == 0) return "";
  return diag->def;
}

static int txn_hash_in_list(const unsigned char *list, uint32_t count,
                            const unsigned char hash[TREE_HASH_BYTES]) {
  uint32_t i;
  for (i = 0u; i < count; i++) {
    if (memcmp(list + (size_t)i * TREE_HASH_BYTES, hash, TREE_HASH_BYTES) == 0) return 1;
  }
  return 0;
}

static int txn_name_in_targets(const TxnTarget *targets, uint32_t count, const char *name) {
  uint32_t i;
  for (i = 0u; i < count; i++) {
    if (strcmp(targets[i].name, name) == 0) return 1;
  }
  return 0;
}

static const unsigned char *txn_hash_for_target(const TxnTarget *targets, uint32_t count,
                                                const char *name) {
  uint32_t i;
  if (name == NULL || name[0] == '\0') return NULL;
  for (i = 0u; i < count; i++) {
    if (strcmp(targets[i].name, name) == 0) return targets[i].hash;
  }
  return NULL;
}

static int txn_extract_export_defs(Arena *arena, const TokenList *toks,
                                   TxnExportDef **out, uint32_t *count_out) {
  uint32_t count = 0u;
  uint32_t idx = 0u;
  size_t i;
  TxnExportDef *defs;
  *out = NULL;
  *count_out = 0u;
  for (i = 0u; i < toks->count; i++) {
    if (toks->items[i].kind == TOK_KW_DEF) count++;
  }
  if (count == 0u) return 1;
  defs = arena_alloc(arena, (size_t)count * sizeof *defs);
  if (defs == NULL) return 0;
  for (i = 0u; i < toks->count && idx < count; i++) {
    size_t name_i;
    size_t colon_i;
    size_t eq_i;
    size_t end_i;
    const Token *d_first;
    const Token *b_last;
    if (toks->items[i].kind != TOK_KW_DEF) continue;
    d_first = &toks->items[i];
    name_i = i + 1u;
    if (name_i < toks->count && toks->items[name_i].kind == TOK_KW_REC) name_i++;
    colon_i = name_i + 1u;
    if (colon_i + 1u >= toks->count
        || toks->items[name_i].kind != TOK_IDENT
        || toks->items[colon_i].kind != TOK_COLON)
      return 0;
    eq_i = colon_i + 1u;
    while (eq_i < toks->count
           && toks->items[eq_i].kind != TOK_DEFINE
           && toks->items[eq_i].kind != TOK_KW_DEF
           && toks->items[eq_i].kind != TOK_EOF) {
      eq_i++;
    }
    if (eq_i >= toks->count || toks->items[eq_i].kind != TOK_DEFINE || eq_i <= colon_i + 1u)
      return 0;
    end_i = eq_i + 1u;
    while (end_i < toks->count
           && toks->items[end_i].kind != TOK_KW_DEF
           && toks->items[end_i].kind != TOK_KW_AXIOM
           && toks->items[end_i].kind != TOK_KW_FAMILY
           && toks->items[end_i].kind != TOK_KW_COFAMILY
           && toks->items[end_i].kind != TOK_EOF) {
      end_i++;
    }
    if (end_i <= eq_i + 1u) return 0;
    b_last = &toks->items[end_i - 1u];
    defs[idx].name = arena_strndup(arena, toks->items[name_i].text, toks->items[name_i].len);
    if (defs[idx].name == NULL) return 0;
    defs[idx].def_ptr = d_first->text;
    defs[idx].def_len = (size_t)((b_last->text + b_last->len) - d_first->text);
    idx++;
    i = end_i - 1u;
  }
  *out = defs;
  *count_out = idx;
  return 1;
}

static int txn_load_ns_names(sqlite3 *db, const char *ns,
                             TxnNsName **rows_out, uint32_t *count_out) {
  sqlite3_stmt *stmt = NULL;
  TxnNsName *rows = NULL;
  uint32_t count = 0u;
  uint32_t cap = 0u;
  uint32_t i;
  int rc;
  *rows_out = NULL;
  *count_out = 0u;
  rc = sqlite3_prepare_v2(db, "SELECT name, hash FROM names WHERE namespace = ?1 ORDER BY name",
                          -1, &stmt, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_text(stmt, 1, ns, -1, SQLITE_STATIC);
  while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
    const unsigned char *nm = sqlite3_column_text(stmt, 0);
    const void *hb = sqlite3_column_blob(stmt, 1);
    size_t nlen;
    char *copy;
    if (nm == NULL || hb == NULL || sqlite3_column_bytes(stmt, 1) != (int)TREE_HASH_BYTES) {
      rc = SQLITE_CORRUPT;
      break;
    }
    if (count == cap) {
      uint32_t ncap = cap == 0u ? 16u : cap * 2u;
      TxnNsName *grown = realloc(rows, (size_t)ncap * sizeof *grown);
      if (grown == NULL) {
        rc = SQLITE_NOMEM;
        break;
      }
      rows = grown;
      cap = ncap;
    }
    nlen = (size_t)sqlite3_column_bytes(stmt, 0);
    copy = malloc(nlen + 1u);
    if (copy == NULL) {
      rc = SQLITE_NOMEM;
      break;
    }
    memcpy(copy, nm, nlen);
    copy[nlen] = '\0';
    rows[count].name = copy;
    memcpy(rows[count].hash, hb, TREE_HASH_BYTES);
    count++;
    rc = SQLITE_OK;
  }
  sqlite3_finalize(stmt);
  if (rc != SQLITE_DONE) {
    for (i = 0u; i < count; i++) free(rows[i].name);
    free(rows);
    return rc;
  }
  *rows_out = rows;
  *count_out = count;
  return SQLITE_OK;
}

static void txn_free_ns_names(TxnNsName *rows, uint32_t count) {
  uint32_t i;
  for (i = 0u; i < count; i++) free(rows[i].name);
  free(rows);
}

static Machine *txn_recheck(void *ctx, sqlite3 *db, const char *ns, const Machine *m,
                            const unsigned char *keep, uint32_t keep_count,
                            FILE *out, int *printed_flag) {
  TxnRecheckCtx *c = ctx;
  char *printed = NULL;
  size_t printed_len = 0u;
  char *joined;
  size_t joined_len;
  char constraint[128];
  DeclList decls;
  int rc = export_text(db, m, c->mode, c->arena, ns, keep, keep_count, "apply-txn",
                       &printed, &printed_len, out);
  if (rc == 1) {
    if (printed_flag != NULL) *printed_flag = 1;
    return NULL;
  }
  joined = rc == 0 ? arena_alloc(c->arena, c->len + printed_len + 2u) : NULL;
  if (joined == NULL) {
    free(printed);
    store_fault_line(out, "apply-txn", NULL, "", "Full", STORE_KIND_DB);
    if (printed_flag != NULL) *printed_flag = 1;
    return NULL;
  }
  joined_len = c->len + 1u + printed_len;
  memcpy(joined, c->text, c->len);
  joined[c->len] = '\n';
  if (printed_len != 0u) memcpy(joined + c->len + 1u, printed, printed_len);
  joined[joined_len] = '\0';
  free(printed);
  diag_init(&c->diag);
  if (front_load(c->arena, c->path, joined, joined_len, &decls, &c->diag)
      && check_program(c->arena, &decls, &c->m2, &c->diag, c->mode)) {
    return &c->m2;
  }
  {
    const char *fname = txn_diag_name(&c->diag);
    unsigned char fhash[TREE_HASH_BYTES];
    int has_hash = 0;
    StoreFaultKind fkind = txn_diag_is_law(c->diag.code)
        ? STORE_KIND_LAW : STORE_KIND_DEFINITION;
    if (fname[0] != '\0') {
      int found = 0;
      if (store_lookup_name(db, ns, fname, fhash, &found) == SQLITE_OK && found)
        has_hash = 1;
    }
    snprintf(constraint, sizeof constraint, "re-check: %s",
             c->diag.code == NULL ? "?" : c->diag.code);
    store_fault_line(out, "apply-txn", has_hash ? fhash : NULL, fname, constraint, fkind);
  }
  if (printed_flag != NULL) *printed_flag = 1;
  return NULL;
}

static int txn_verify_claims_hook(void *ctx, const StoreTxnSummary *summary,
                                  StoreFaultKind *fault_kind,
                                  char *fault_name, size_t fault_name_cap,
                                  char *fault_constraint, size_t fault_constraint_cap) {
  const TxnDoc *doc = ctx;
  uint32_t i;
  if (fault_name != NULL && fault_name_cap > 0u) fault_name[0] = '\0';
  if (summary == NULL || doc == NULL) {
    if (fault_kind != NULL) *fault_kind = STORE_KIND_TXN;
    if (fault_constraint != NULL && fault_constraint_cap > 0u)
      snprintf(fault_constraint, fault_constraint_cap, "claim mismatch");
    return 0;
  }
  if (summary->repoint_count == 0u) {
    if (fault_kind != NULL) *fault_kind = STORE_KIND_TXN;
    if (fault_constraint != NULL && fault_constraint_cap > 0u)
      snprintf(fault_constraint, fault_constraint_cap, "empty transaction");
    return 0;
  }
  if (memcmp(summary->post_root, doc->post_root, TREE_HASH_BYTES) != 0) goto mismatch;
  if (summary->new_hash_count != doc->new_hash_count) goto mismatch;
  for (i = 0u; i < doc->new_hash_count; i++) {
    if (memcmp(summary->new_hashes + (size_t)i * TREE_HASH_BYTES,
               doc->new_hashes + (size_t)i * TREE_HASH_BYTES, TREE_HASH_BYTES) != 0)
      goto mismatch;
  }
  if (summary->repoint_count != doc->repoint_count) goto mismatch;
  for (i = 0u; i < doc->repoint_count; i++) {
    if (strcmp(summary->repoints[i].name, doc->repoints[i].name) != 0
        || memcmp(summary->repoints[i].old_hash, doc->repoints[i].old_hash, TREE_HASH_BYTES) != 0
        || memcmp(summary->repoints[i].new_hash, doc->repoints[i].new_hash, TREE_HASH_BYTES) != 0)
      goto mismatch;
  }
  if (summary->defs_count != doc->counts.defs
      || summary->types_count != doc->counts.types
      || summary->refs_count != doc->counts.refs
      || summary->names_count != doc->counts.names
      || summary->repointed_count != doc->counts.repointed
      || summary->rehashed_count != doc->counts.rehashed
      || summary->rechecked_count != doc->counts.rechecked
      || summary->laws_count != doc->counts.laws)
    goto mismatch;
  return 1;

mismatch:
  if (fault_kind != NULL) *fault_kind = STORE_KIND_TXN;
  if (fault_constraint != NULL && fault_constraint_cap > 0u)
    snprintf(fault_constraint, fault_constraint_cap, "claim mismatch");
  return 0;
}

int txn_apply_run(const TxnApplyRequest *req, Arena *arena, FILE *out) {
  TxnDoc doc;
  TxnParseStatus pst;
  sqlite3 *db = NULL;
  sqlite3 *owned_db = NULL;
  DbFault dbf = DB_FAULT_CORRUPT;
  int in_read = 0;
  int rc = 1;
  uint32_t i;
  uint32_t j;
  StoreTargetSnap *targets = NULL;
  unsigned char *target_hashes = NULL;
  unsigned char *dep_hashes = NULL;
  uint32_t dep_count = 0u;
  TxnNsName *ns_names = NULL;
  uint32_t ns_name_count = 0u;
  TxnBuf ctx_buf;
  TxnBuf cand_buf;
  char *joined = NULL;
  size_t joined_len = 0u;
  DeclList dom_decls;
  DeclList joined_decls;
  Machine domain_m;
  Machine machine;
  Diag diag;
  const char *label;
  int sql_rc;

  memset(&doc, 0, sizeof doc);
  txn_buf_init(&ctx_buf, TXN_MAX_BYTES);
  txn_buf_init(&cand_buf, TXN_MAX_BYTES);

  if (req == NULL || arena == NULL || out == NULL || req->checker_hash == NULL) {
    if (out != NULL)
      store_fault_line(out, "apply-txn", NULL, "", "malformed", STORE_KIND_TXN);
    return 1;
  }
  label = req->txn_path != NULL ? req->txn_path : "<txn>";

  /* 1. Total JSON parse and schema check. */
  pst = txn_doc_parse(req->txn_bytes, req->txn_len, &doc);
  if (pst != TXN_PARSE_OK) {
    switch (pst) {
      case TXN_PARSE_TRUNCATED:
        store_fault_line(out, "apply-txn", NULL, "", "truncated", STORE_KIND_TXN);
        break;
      case TXN_PARSE_SCHEMA:
        store_fault_line(out, "apply-txn", NULL, "", "schema", STORE_KIND_TXN);
        break;
      case TXN_PARSE_LAW_VERDICT:
        store_fault_line(out, "apply-txn", NULL, "", "law verdict", STORE_KIND_LAW);
        break;
      case TXN_PARSE_NOMEM:
        store_fault_line(out, "apply-txn", NULL, "", "Full", STORE_KIND_DB);
        break;
      case TXN_PARSE_MALFORMED:
      case TXN_PARSE_OK:
        store_fault_line(out, "apply-txn", NULL, "", "malformed", STORE_KIND_TXN);
        break;
    }
    goto cleanup;
  }

  /* 2. Checker hash and structural document invariants. */
  if (memcmp(doc.checker_hash, req->checker_hash, TREE_HASH_BYTES) != 0) {
    store_fault_line(out, "apply-txn", doc.checker_hash, "", "checker hash", STORE_KIND_TXN);
    goto cleanup;
  }
  if (doc.repoint_count == 0u) {
    store_fault_line(out, "apply-txn", NULL, "", "empty transaction", STORE_KIND_TXN);
    goto cleanup;
  }
  if (doc.target_count == 0u || doc.def_count != doc.target_count) {
    store_fault_line(out, "apply-txn", NULL, "", "malformed", STORE_KIND_TXN);
    goto cleanup;
  }
  for (i = 0u; i < doc.target_count; i++) {
    for (j = 0u; j < i; j++) {
      if (strcmp(doc.targets[j].name, doc.targets[i].name) == 0) {
        store_fault_line(out, "apply-txn", NULL, doc.targets[i].name, "malformed", STORE_KIND_TXN);
        goto cleanup;
      }
    }
    if (strcmp(doc.defs[i].name, doc.targets[i].name) != 0) {
      store_fault_line(out, "apply-txn", NULL, doc.defs[i].name, "malformed", STORE_KIND_TXN);
      goto cleanup;
    }
  }

  /* Validate each candidate def text parses as one allowed non-rec def. */
  for (i = 0u; i < doc.def_count; i++) {
    TokenList dtoks;
    DeclList ddecls;
    const Decl *d;
    diag_init(&diag);
    memset(&dtoks, 0, sizeof dtoks);
    memset(&ddecls, 0, sizeof ddecls);
    if (!lex_source(arena, label, doc.defs[i].text, doc.defs[i].text_len, &dtoks, &diag)
        || !parse_source(arena, label, ORIGIN_PROGRAM, &dtoks, &ddecls, &diag)) {
      store_fault_line(out, "apply-txn", doc.targets[i].hash, doc.defs[i].name,
                       diag.code != NULL ? diag.code : "PARSE", STORE_KIND_DEFINITION);
      goto cleanup;
    }
    if (ddecls.count != 1u) {
      store_fault_line(out, "apply-txn", doc.targets[i].hash, doc.defs[i].name,
                       "malformed", STORE_KIND_TXN);
      goto cleanup;
    }
    d = &ddecls.items[0];
    if (d->kind == DECL_AXIOM) {
      store_fault_line(out, "apply-txn", doc.targets[i].hash, doc.defs[i].name,
                       "REFUSE_AXIOM", STORE_KIND_DEFINITION);
      goto cleanup;
    }
    if (d->kind == DECL_FAMILY || d->kind == DECL_COFAMILY) {
      store_fault_line(out, "apply-txn", doc.targets[i].hash, doc.defs[i].name,
                       "REFUSE_DATA", STORE_KIND_DEFINITION);
      goto cleanup;
    }
    if (d->is_rec) {
      store_fault_line(out, "apply-txn", doc.targets[i].hash, doc.defs[i].name,
                       "REFUSE_REC", STORE_KIND_DEFINITION);
      goto cleanup;
    }
    if (d->name == NULL || strcmp(d->name, doc.defs[i].name) != 0) {
      store_fault_line(out, "apply-txn", doc.targets[i].hash, doc.defs[i].name,
                       "malformed", STORE_KIND_TXN);
      goto cleanup;
    }
    if (!txn_buf_append(&cand_buf, doc.defs[i].text, doc.defs[i].text_len)
        || (doc.defs[i].text_len > 0u && doc.defs[i].text[doc.defs[i].text_len - 1u] != '\n'
            && !txn_buf_append_byte(&cand_buf, '\n'))) {
      store_fault_line(out, "apply-txn", NULL, "", "Full", STORE_KIND_DB);
      goto cleanup;
    }
  }

  targets = calloc((size_t)doc.target_count, sizeof *targets);
  target_hashes = calloc((size_t)doc.target_count, TREE_HASH_BYTES);
  if (targets == NULL || target_hashes == NULL) {
    store_fault_line(out, "apply-txn", NULL, "", "Full", STORE_KIND_DB);
    goto cleanup;
  }
  for (i = 0u; i < doc.target_count; i++) {
    targets[i].name = doc.targets[i].name;
    memcpy(targets[i].hash, doc.targets[i].hash, TREE_HASH_BYTES);
    memcpy(target_hashes + (size_t)i * TREE_HASH_BYTES, doc.targets[i].hash, TREE_HASH_BYTES);
  }

  /* 3. Open DB and take one read snapshot to verify base_root and export context. */
  if (req->db != NULL) {
    db = req->db;
  } else {
    if (req->db_path == NULL || db_open_fault(&owned_db, req->db_path, DB_OPEN_WRITE_EXISTING, &dbf) != DB_OK) {
      store_fault_line(out, "apply-txn", NULL, "", db_fault_text(dbf), STORE_KIND_DB);
      goto cleanup;
    }
    db = owned_db;
  }

  sql_rc = sqlite3_exec(db, "BEGIN", NULL, NULL, NULL);
  if (sql_rc != SQLITE_OK) {
    store_fault_line(out, "apply-txn", NULL, "", db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
    goto cleanup;
  }
  in_read = 1;

  {
    unsigned char cur_root[TREE_HASH_BYTES];
    sql_rc = store_root_hash(db, cur_root);
    if (sql_rc != SQLITE_OK) {
      store_fault_line(out, "apply-txn", NULL, "", db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
      goto cleanup;
    }
    if (memcmp(cur_root, doc.base_root, TREE_HASH_BYTES) != 0) {
      store_fault_line(out, "apply-txn", NULL, "", "stale codebase", STORE_KIND_DB);
      goto cleanup;
    }
  }

  /* With base_root matched, every target hash must match DB (else doc lied). */
  for (i = 0u; i < doc.target_count; i++) {
    unsigned char cur[TREE_HASH_BYTES];
    int found = 0;
    sql_rc = store_lookup_name(db, doc.ns, doc.targets[i].name, cur, &found);
    if (sql_rc != SQLITE_OK) {
      store_fault_line(out, "apply-txn", doc.targets[i].hash, doc.targets[i].name,
                       db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
      goto cleanup;
    }
    if (!found || memcmp(cur, doc.targets[i].hash, TREE_HASH_BYTES) != 0) {
      store_fault_line(out, "apply-txn", doc.targets[i].hash, doc.targets[i].name,
                       "claim mismatch", STORE_KIND_TXN);
      goto cleanup;
    }
  }

  /* 4. Model-free export of context definitions in doc.ns. */
  diag_init(&diag);
  if (!front_load(arena, "<domain>", "", 0u, &dom_decls, &diag)
      || !check_program(arena, &dom_decls, &domain_m, &diag, req->mode)) {
    store_fault_line(out, "apply-txn", NULL, "", diag.code != NULL ? diag.code : "DOMAIN",
                     STORE_KIND_DEFINITION);
    goto cleanup;
  }
  {
    char *ns_text = NULL;
    size_t ns_len = 0u;
    TokenList ns_toks;
    TxnExportDef *ns_defs = NULL;
    uint32_t ns_def_count = 0u;
    int erc = export_text(db, &domain_m, req->mode, arena, doc.ns,
                          NULL, 0u, "apply-txn", &ns_text, &ns_len, out);
    if (erc == 1) goto cleanup;
    if (erc != 0 || ns_text == NULL) {
      free(ns_text);
      store_fault_line(out, "apply-txn", NULL, doc.ns, "Full", STORE_KIND_DB);
      goto cleanup;
    }
    diag_init(&diag);
    memset(&ns_toks, 0, sizeof ns_toks);
    if (!lex_source(arena, "<export>", ns_text, ns_len, &ns_toks, &diag)
        || !txn_extract_export_defs(arena, &ns_toks, &ns_defs, &ns_def_count)) {
      free(ns_text);
      store_fault_line(out, "apply-txn", NULL, doc.ns, "Corrupt", STORE_KIND_DB);
      goto cleanup;
    }
    sql_rc = store_ns_dependents(db, doc.ns, target_hashes, doc.target_count,
                                 &dep_hashes, &dep_count);
    if (sql_rc != SQLITE_OK) {
      free(ns_text);
      store_fault_line(out, "apply-txn", NULL, doc.ns, db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
      goto cleanup;
    }
    sql_rc = txn_load_ns_names(db, doc.ns, &ns_names, &ns_name_count);
    if (sql_rc != SQLITE_OK) {
      free(ns_text);
      store_fault_line(out, "apply-txn", NULL, doc.ns, db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
      goto cleanup;
    }
    for (i = 0u; i < ns_def_count; i++) {
      int skip = txn_name_in_targets(doc.targets, doc.target_count, ns_defs[i].name);
      for (j = 0u; !skip && j < ns_name_count; j++) {
        if (strcmp(ns_names[j].name, ns_defs[i].name) == 0
            && txn_hash_in_list(dep_hashes, dep_count, ns_names[j].hash))
          skip = 1;
      }
      if (skip) continue;
      if (!txn_buf_append(&ctx_buf, ns_defs[i].def_ptr, ns_defs[i].def_len)
          || !txn_buf_append_byte(&ctx_buf, '\n')) {
        free(ns_text);
        store_fault_line(out, "apply-txn", NULL, doc.ns, "Full", STORE_KIND_DB);
        goto cleanup;
      }
    }
    free(ns_text);
  }

  sql_rc = sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
  if (sql_rc != SQLITE_OK) {
    store_fault_line(out, "apply-txn", NULL, "", db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
    goto cleanup;
  }
  in_read = 0;

  /* 5. Model-free type-check of context + candidate defs before BEGIN IMMEDIATE. */
  joined_len = ctx_buf.len + cand_buf.len;
  joined = arena_alloc(arena, joined_len + 1u);
  if (joined == NULL) {
    store_fault_line(out, "apply-txn", NULL, "", "Full", STORE_KIND_DB);
    goto cleanup;
  }
  if (ctx_buf.len > 0u) memcpy(joined, ctx_buf.data, ctx_buf.len);
  if (cand_buf.len > 0u) memcpy(joined + ctx_buf.len, cand_buf.data, cand_buf.len);
  joined[joined_len] = '\0';

  diag_init(&diag);
  if (!front_load(arena, label, joined, joined_len, &joined_decls, &diag)
      || !check_program(arena, &joined_decls, &machine, &diag, req->mode)) {
    const char *fname = txn_diag_name(&diag);
    const unsigned char *fhash = txn_hash_for_target(doc.targets, doc.target_count, fname);
    StoreFaultKind fkind = txn_diag_is_law(diag.code) ? STORE_KIND_LAW : STORE_KIND_DEFINITION;
    store_fault_line(out, "apply-txn", fhash, fname,
                     diag.code != NULL ? diag.code : "CHECK", fkind);
    goto cleanup;
  }

  /* 6. Optional pre-commit hook (TOCTOU testing) and atomic store_rewrite. */
  if (req->before_commit != NULL)
    (void)req->before_commit(req->before_commit_ctx, db);

  {
    StoreRewriteOpts ropts;
    TxnRecheckCtx rctx;
    memset(&ropts, 0, sizeof ropts);
    ropts.targets = targets;
    ropts.target_count = doc.target_count;
    ropts.vecs = NULL;
    ropts.law_cost = doc.law_cost;
    ropts.root_hash = doc.base_root;
    ropts.dry_run = req->dry_run ? 1 : 0;
    ropts.check_root_first = 1;
    ropts.verb = "apply-txn";
    ropts.txn_hook = txn_verify_claims_hook;
    ropts.txn_hook_ctx = &doc;
    memset(&rctx, 0, sizeof rctx);
    rctx.arena = arena;
    rctx.path = label;
    rctx.text = joined;
    rctx.len = joined_len;
    rctx.mode = req->mode;
    rc = store_rewrite(db, doc.ns, &machine, req->checker_hash, &ropts,
                       txn_recheck, &rctx, out);
  }

cleanup:
  if (in_read) sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
  txn_free_ns_names(ns_names, ns_name_count);
  free(dep_hashes);
  free(target_hashes);
  free(targets);
  txn_buf_free(&cand_buf);
  txn_buf_free(&ctx_buf);
  if (owned_db != NULL) db_close(owned_db);
  txn_doc_free(&doc);
  return rc;
}
