/* Strict RFC 8259 JSON parser into an Arena (S10 U3, Q-S10-3 (a)).
   See src/jsonin.h. Pure C99, TinyCC clean, integer-only, zero R1 hazards. */
#include <string.h>

#include "jsonin.h"

typedef struct {
  Arena *arena;
  const unsigned char *in;
  size_t len;
  size_t pos;
  unsigned int depth;
} JsonParser;

static void json_skip_ws(JsonParser *p) {
  while (p->pos < p->len) {
    unsigned char c = p->in[p->pos];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      p->pos++;
    } else {
      break;
    }
  }
}

static int json_hex_val(unsigned char c) {
  if (c >= '0' && c <= '9') return (int)(c - '0');
  if (c >= 'a' && c <= 'f') return (int)(c - 'a') + 10;
  if (c >= 'A' && c <= 'F') return (int)(c - 'A') + 10;
  return -1;
}

/* Parses 4 hex digits at in[pos..pos+3] into *out. Returns 1 on ok. */
static int json_parse_hex4(const unsigned char *in, size_t len, size_t pos, uint32_t *out) {
  uint32_t v = 0u;
  size_t i;
  if (pos + 4u > len) return 0;
  for (i = 0u; i < 4u; i++) {
    int d = json_hex_val(in[pos + i]);
    if (d < 0) return 0;
    v = (v << 4) | (uint32_t)d;
  }
  *out = v;
  return 1;
}

/* Encodes Unicode scalar CP into UTF-8 (if DST != NULL) and returns byte count. */
static size_t json_put_utf8(char *dst, size_t offset, uint32_t cp) {
  if (cp <= 0x7Fu) {
    if (dst != NULL) dst[offset] = (char)cp;
    return 1u;
  }
  if (cp <= 0x7FFu) {
    if (dst != NULL) {
      dst[offset] = (char)(0xC0u | (cp >> 6));
      dst[offset + 1u] = (char)(0x80u | (cp & 0x3Fu));
    }
    return 2u;
  }
  if (cp <= 0xFFFFu) {
    if (dst != NULL) {
      dst[offset] = (char)(0xE0u | (cp >> 12));
      dst[offset + 1u] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
      dst[offset + 2u] = (char)(0x80u | (cp & 0x3Fu));
    }
    return 3u;
  }
  if (dst != NULL) {
    dst[offset] = (char)(0xF0u | (cp >> 18));
    dst[offset + 1u] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    dst[offset + 2u] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    dst[offset + 3u] = (char)(0x80u | (cp & 0x3Fu));
  }
  return 4u;
}

/* Validates one raw non-ASCII UTF-8 sequence starting at in[pos].
   Returns byte length (2..4) on valid scalar, or 0 on invalid UTF-8. */
static size_t json_valid_utf8(const unsigned char *in, size_t len, size_t pos) {
  unsigned char b0 = in[pos];
  if (b0 >= 0xC2u && b0 <= 0xDFu) {
    if (pos + 2u > len) return 0u;
    if ((in[pos + 1u] & 0xC0u) != 0x80u) return 0u;
    return 2u;
  }
  if (b0 >= 0xE0u && b0 <= 0xEFu) {
    unsigned char b1;
    unsigned char b2;
    if (pos + 3u > len) return 0u;
    b1 = in[pos + 1u];
    b2 = in[pos + 2u];
    if ((b2 & 0xC0u) != 0x80u) return 0u;
    if (b0 == 0xE0u) {
      if (b1 < 0xA0u || b1 > 0xBFu) return 0u;
    } else if (b0 == 0xEDu) {
      if (b1 < 0x80u || b1 > 0x9Fu) return 0u;
    } else {
      if ((b1 & 0xC0u) != 0x80u) return 0u;
    }
    return 3u;
  }
  if (b0 >= 0xF0u && b0 <= 0xF4u) {
    unsigned char b1;
    unsigned char b2;
    unsigned char b3;
    if (pos + 4u > len) return 0u;
    b1 = in[pos + 1u];
    b2 = in[pos + 2u];
    b3 = in[pos + 3u];
    if ((b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return 0u;
    if (b0 == 0xF0u) {
      if (b1 < 0x90u || b1 > 0xBFu) return 0u;
    } else if (b0 == 0xF4u) {
      if (b1 < 0x80u || b1 > 0x8Fu) return 0u;
    } else {
      if ((b1 & 0xC0u) != 0x80u) return 0u;
    }
    return 4u;
  }
  return 0u;
}

/* Scans or decodes a JSON string starting at in[start] (which must be '"').
   If DST == NULL, validates and computes *out_len and *end_pos (past closing '"').
   If DST != NULL, writes decoded bytes into DST. */
static JsonStatus json_scan_string(const unsigned char *in, size_t len, size_t start,
                                   char *dst, size_t *out_len, size_t *end_pos) {
  size_t pos = start;
  size_t written = 0u;
  if (pos >= len || in[pos] != '"') return JSONIN_SYNTAX;
  pos++;
  while (pos < len) {
    unsigned char c = in[pos];
    if (c == '"') {
      *out_len = written;
      *end_pos = pos + 1u;
      return JSONIN_OK;
    }
    if (c < 0x20u) return JSONIN_SYNTAX;
    if (c == '\\') {
      unsigned char esc;
      pos++;
      if (pos >= len) return JSONIN_SYNTAX;
      esc = in[pos++];
      if (esc == '"') {
        if (dst != NULL) dst[written] = '"';
        written++;
      } else if (esc == '\\') {
        if (dst != NULL) dst[written] = '\\';
        written++;
      } else if (esc == '/') {
        if (dst != NULL) dst[written] = '/';
        written++;
      } else if (esc == 'b') {
        if (dst != NULL) dst[written] = '\b';
        written++;
      } else if (esc == 'f') {
        if (dst != NULL) dst[written] = '\f';
        written++;
      } else if (esc == 'n') {
        if (dst != NULL) dst[written] = '\n';
        written++;
      } else if (esc == 'r') {
        if (dst != NULL) dst[written] = '\r';
        written++;
      } else if (esc == 't') {
        if (dst != NULL) dst[written] = '\t';
        written++;
      } else if (esc == 'u') {
        uint32_t hi = 0u;
        if (!json_parse_hex4(in, len, pos, &hi)) return JSONIN_SYNTAX;
        pos += 4u;
        if (hi >= 0xDC00u && hi <= 0xDFFFu) return JSONIN_UTF8;
        if (hi >= 0xD800u && hi <= 0xDBFFu) {
          uint32_t lo = 0u;
          uint32_t cp;
          if (pos + 2u > len || in[pos] != '\\' || in[pos + 1u] != 'u') return JSONIN_UTF8;
          pos += 2u;
          if (!json_parse_hex4(in, len, pos, &lo)) return JSONIN_SYNTAX;
          pos += 4u;
          if (lo < 0xDC00u || lo > 0xDFFFu) return JSONIN_UTF8;
          cp = 0x10000u + (((hi - 0xD800u) << 10) | (lo - 0xDC00u));
          written += json_put_utf8(dst, written, cp);
        } else {
          written += json_put_utf8(dst, written, hi);
        }
      } else {
        return JSONIN_SYNTAX;
      }
    } else if (c < 0x80u) {
      if (dst != NULL) dst[written] = (char)c;
      written++;
      pos++;
    } else {
      size_t seq = json_valid_utf8(in, len, pos);
      if (seq == 0u) return JSONIN_UTF8;
      if (dst != NULL) memcpy(dst + written, in + pos, seq);
      written += seq;
      pos += seq;
    }
  }
  return JSONIN_SYNTAX;
}

static JsonStatus json_parse_string_raw(JsonParser *p, const char **out_text, size_t *out_len) {
  size_t decoded_len = 0u;
  size_t end_pos = 0u;
  size_t dummy_len = 0u;
  size_t dummy_end = 0u;
  char *buf;
  JsonStatus st = json_scan_string(p->in, p->len, p->pos, NULL, &decoded_len, &end_pos);
  if (st != JSONIN_OK) return st;
  buf = arena_alloc(p->arena, decoded_len + 1u);
  if (buf == NULL) return JSONIN_OOM;
  st = json_scan_string(p->in, p->len, p->pos, buf, &dummy_len, &dummy_end);
  if (st != JSONIN_OK) return st;
  buf[decoded_len] = '\0';
  p->pos = end_pos;
  *out_text = buf;
  *out_len = decoded_len;
  return JSONIN_OK;
}

static JsonStatus json_parse_value(JsonParser *p, JsonValue **out);

static JsonStatus json_parse_literal(JsonParser *p, const char *lit, size_t lit_len, JsonKind kind, JsonValue **out) {
  JsonValue *v;
  if (p->pos + lit_len > p->len || memcmp(p->in + p->pos, lit, lit_len) != 0) return JSONIN_SYNTAX;
  v = arena_alloc(p->arena, sizeof *v);
  if (v == NULL) return JSONIN_OOM;
  v->kind = kind;
  p->pos += lit_len;
  *out = v;
  return JSONIN_OK;
}

static JsonStatus json_parse_number(JsonParser *p, JsonValue **out) {
  size_t start = p->pos;
  size_t nlen;
  char *copy;
  JsonValue *v;
  if (p->pos < p->len && p->in[p->pos] == '-') p->pos++;
  if (p->pos >= p->len) return JSONIN_SYNTAX;
  if (p->in[p->pos] == '0') {
    p->pos++;
    if (p->pos < p->len && p->in[p->pos] >= '0' && p->in[p->pos] <= '9') return JSONIN_SYNTAX;
  } else if (p->in[p->pos] >= '1' && p->in[p->pos] <= '9') {
    p->pos++;
    while (p->pos < p->len && p->in[p->pos] >= '0' && p->in[p->pos] <= '9') p->pos++;
  } else {
    return JSONIN_SYNTAX;
  }
  if (p->pos < p->len && p->in[p->pos] == '.') {
    p->pos++;
    if (p->pos >= p->len || p->in[p->pos] < '0' || p->in[p->pos] > '9') return JSONIN_SYNTAX;
    while (p->pos < p->len && p->in[p->pos] >= '0' && p->in[p->pos] <= '9') p->pos++;
  }
  if (p->pos < p->len && (p->in[p->pos] == 'e' || p->in[p->pos] == 'E')) {
    p->pos++;
    if (p->pos < p->len && (p->in[p->pos] == '+' || p->in[p->pos] == '-')) p->pos++;
    if (p->pos >= p->len || p->in[p->pos] < '0' || p->in[p->pos] > '9') return JSONIN_SYNTAX;
    while (p->pos < p->len && p->in[p->pos] >= '0' && p->in[p->pos] <= '9') p->pos++;
  }
  nlen = p->pos - start;
  copy = arena_strndup(p->arena, (const char *)(p->in + start), nlen);
  v = arena_alloc(p->arena, sizeof *v);
  if (copy == NULL || v == NULL) return JSONIN_OOM;
  v->kind = JSON_NUMBER;
  v->text = copy;
  v->len = nlen;
  *out = v;
  return JSONIN_OK;
}

static JsonStatus json_parse_array(JsonParser *p, JsonValue **out) {
  JsonValue *arr;
  JsonValue *head = NULL;
  JsonValue *tail = NULL;
  uint32_t count = 0u;
  if (p->depth >= JSONIN_DEPTH_MAX) return JSONIN_DEPTH;
  p->depth++;
  p->pos++; /* '[' */
  arr = arena_alloc(p->arena, sizeof *arr);
  if (arr == NULL) {
    p->depth--;
    return JSONIN_OOM;
  }
  arr->kind = JSON_ARRAY;
  json_skip_ws(p);
  if (p->pos < p->len && p->in[p->pos] == ']') {
    p->pos++;
    p->depth--;
    *out = arr;
    return JSONIN_OK;
  }
  for (;;) {
    JsonValue *elem = NULL;
    JsonStatus st;
    json_skip_ws(p);
    st = json_parse_value(p, &elem);
    if (st != JSONIN_OK) {
      p->depth--;
      return st;
    }
    if (head == NULL) {
      head = elem;
    } else {
      tail->next = elem;
    }
    tail = elem;
    count++;
    json_skip_ws(p);
    if (p->pos >= p->len) {
      p->depth--;
      return JSONIN_SYNTAX;
    }
    if (p->in[p->pos] == ',') {
      p->pos++;
      continue;
    }
    if (p->in[p->pos] == ']') {
      p->pos++;
      break;
    }
    p->depth--;
    return JSONIN_SYNTAX;
  }
  arr->first = head;
  arr->count = count;
  p->depth--;
  *out = arr;
  return JSONIN_OK;
}

static uint32_t json_key_hash(const char *key, size_t len) {
  uint32_t h = 2166136261u;
  size_t i;
  for (i = 0u; i < len; i++) {
    h ^= (unsigned char)key[i];
    h *= 16777619u;
  }
  return h;
}

static int json_key_table_grow(Arena *arena, const JsonValue *head,
                               const JsonValue ***slots, size_t *cap) {
  size_t next_cap = (*cap == 0u) ? 64u : (*cap * 2u);
  const JsonValue **tab;
  const JsonValue *m;
  if (next_cap < *cap || next_cap > SIZE_MAX / sizeof *tab) return 0;
  tab = arena_alloc(arena, next_cap * sizeof *tab);
  if (tab == NULL) return 0;
  for (m = head; m != NULL; m = m->next) {
    size_t idx = (size_t)json_key_hash(m->key, m->key_len) & (next_cap - 1u);
    while (tab[idx] != NULL) idx = (idx + 1u) & (next_cap - 1u);
    tab[idx] = m;
  }
  *slots = tab;
  *cap = next_cap;
  return 1;
}

static JsonStatus json_parse_object(JsonParser *p, JsonValue **out) {
  JsonValue *obj;
  JsonValue *head = NULL;
  JsonValue *tail = NULL;
  const JsonValue **slots = NULL;
  size_t slot_cap = 0u;
  uint32_t count = 0u;
  if (p->depth >= JSONIN_DEPTH_MAX) return JSONIN_DEPTH;
  p->depth++;
  p->pos++; /* '{' */
  obj = arena_alloc(p->arena, sizeof *obj);
  if (obj == NULL) {
    p->depth--;
    return JSONIN_OOM;
  }
  obj->kind = JSON_OBJECT;
  json_skip_ws(p);
  if (p->pos < p->len && p->in[p->pos] == '}') {
    p->pos++;
    p->depth--;
    *out = obj;
    return JSONIN_OK;
  }
  for (;;) {
    const char *key = NULL;
    size_t key_len = 0u;
    const JsonValue *scan;
    JsonValue *val = NULL;
    JsonStatus st;
    json_skip_ws(p);
    if (p->pos >= p->len || p->in[p->pos] != '"') {
      p->depth--;
      return JSONIN_SYNTAX;
    }
    st = json_parse_string_raw(p, &key, &key_len);
    if (st != JSONIN_OK) {
      p->depth--;
      return st;
    }
    if ((slots == NULL && count >= 16u) || (slots != NULL && ((size_t)count + 1u) * 2u >= slot_cap)) {
      if (!json_key_table_grow(p->arena, head, &slots, &slot_cap)) {
        p->depth--;
        return JSONIN_OOM;
      }
    }
    if (slots != NULL) {
      size_t idx = (size_t)json_key_hash(key, key_len) & (slot_cap - 1u);
      while (slots[idx] != NULL) {
        scan = slots[idx];
        if (scan->key_len == key_len && (key_len == 0u || memcmp(scan->key, key, key_len) == 0)) {
          p->depth--;
          return JSONIN_DUP_KEY;
        }
        idx = (idx + 1u) & (slot_cap - 1u);
      }
    } else {
      for (scan = head; scan != NULL; scan = scan->next) {
        if (scan->key_len == key_len && (key_len == 0u || memcmp(scan->key, key, key_len) == 0)) {
          p->depth--;
          return JSONIN_DUP_KEY;
        }
      }
    }
    json_skip_ws(p);
    if (p->pos >= p->len || p->in[p->pos] != ':') {
      p->depth--;
      return JSONIN_SYNTAX;
    }
    p->pos++;
    json_skip_ws(p);
    st = json_parse_value(p, &val);
    if (st != JSONIN_OK) {
      p->depth--;
      return st;
    }
    val->key = key;
    val->key_len = key_len;
    if (head == NULL) {
      head = val;
    } else {
      tail->next = val;
    }
    tail = val;
    if (slots != NULL) {
      size_t idx = (size_t)json_key_hash(key, key_len) & (slot_cap - 1u);
      while (slots[idx] != NULL) idx = (idx + 1u) & (slot_cap - 1u);
      slots[idx] = val;
    }
    count++;
    json_skip_ws(p);
    if (p->pos >= p->len) {
      p->depth--;
      return JSONIN_SYNTAX;
    }
    if (p->in[p->pos] == ',') {
      p->pos++;
      continue;
    }
    if (p->in[p->pos] == '}') {
      p->pos++;
      break;
    }
    p->depth--;
    return JSONIN_SYNTAX;
  }
  obj->first = head;
  obj->count = count;
  p->depth--;
  *out = obj;
  return JSONIN_OK;
}

static JsonStatus json_parse_value(JsonParser *p, JsonValue **out) {
  unsigned char c;
  if (p->pos >= p->len) return JSONIN_SYNTAX;
  c = p->in[p->pos];
  if (c == 'n') return json_parse_literal(p, "null", 4u, JSON_NULL, out);
  if (c == 'f') return json_parse_literal(p, "false", 5u, JSON_FALSE, out);
  if (c == 't') return json_parse_literal(p, "true", 4u, JSON_TRUE, out);
  if (c == '"') {
    const char *text = NULL;
    size_t slen = 0u;
    JsonValue *v;
    JsonStatus st = json_parse_string_raw(p, &text, &slen);
    if (st != JSONIN_OK) return st;
    v = arena_alloc(p->arena, sizeof *v);
    if (v == NULL) return JSONIN_OOM;
    v->kind = JSON_STRING;
    v->text = text;
    v->len = slen;
    *out = v;
    return JSONIN_OK;
  }
  if (c == '[') return json_parse_array(p, out);
  if (c == '{') return json_parse_object(p, out);
  if (c == '-' || (c >= '0' && c <= '9')) return json_parse_number(p, out);
  return JSONIN_SYNTAX;
}

JsonStatus jsonin_parse(Arena *arena, const char *bytes, size_t len, const JsonValue **out) {
  JsonParser p;
  JsonValue *root = NULL;
  JsonStatus st;
  if (out != NULL) *out = NULL;
  if (arena == NULL || out == NULL || (bytes == NULL && len > 0u)) return JSONIN_SYNTAX;
  p.arena = arena;
  p.in = (const unsigned char *)(bytes != NULL ? bytes : "");
  p.len = len;
  p.pos = 0u;
  p.depth = 0u;
  json_skip_ws(&p);
  if (p.pos >= p.len) return JSONIN_SYNTAX;
  st = json_parse_value(&p, &root);
  if (st != JSONIN_OK) return st;
  json_skip_ws(&p);
  if (p.pos != p.len) return JSONIN_SYNTAX;
  *out = root;
  return JSONIN_OK;
}

const JsonValue *jsonin_get(const JsonValue *object, const char *key) {
  size_t klen;
  const JsonValue *m;
  if (object == NULL || object->kind != JSON_OBJECT || key == NULL) return NULL;
  klen = strlen(key);
  for (m = object->first; m != NULL; m = m->next) {
    if (m->key_len == klen && (klen == 0u || memcmp(m->key, key, klen) == 0)) return m;
  }
  return NULL;
}

int jsonin_has_nul(const JsonValue *string) {
  if (string == NULL || string->kind != JSON_STRING) return 0;
  return string->len > 0u && memchr(string->text, '\0', string->len) != NULL ? 1 : 0;
}
