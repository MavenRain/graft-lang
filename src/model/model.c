/* Host model common helpers, template loader and model_hash (S5, R1). */
#include "model/model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *model_fault_text(ModelFault fault) {
  switch (fault) {
    case MODEL_OK: return "ok";
    case MODEL_FAULT_DNS: return "dns";
    case MODEL_FAULT_CONNECT: return "connect";
    case MODEL_FAULT_TIMEOUT: return "timeout";
    case MODEL_FAULT_CLOSED: return "closed";
    case MODEL_FAULT_HTTP_STATUS: return "http status";
    case MODEL_FAULT_BAD_RESPONSE: return "bad response";
    case MODEL_FAULT_OVER: return "response over limit";
    case MODEL_FAULT_BAD_JSON: return "bad json";
    case MODEL_FAULT_BAD_DIMS: return "wrong dimensions";
    case MODEL_FAULT_BAD_NUMBER: return "bad number";
    case MODEL_FAULT_BAD_TAGS: return "missing tags";
    case MODEL_FAULT_IO: return "io";
  }
  return "io";
}

ModelFault model_template_load(const char *path, ModelTemplate *out) {
  FILE *fp;
  unsigned char *buf;
  size_t n;
  int err;
  if (out == NULL) return MODEL_FAULT_IO;
  out->bytes = NULL;
  out->len = 0u;
  if (path == NULL || path[0] == '\0') return MODEL_FAULT_IO;
  fp = fopen(path, "rb");
  if (fp == NULL) return MODEL_FAULT_IO;
  buf = malloc(MODEL_TEMPLATE_MAX_BYTES + 1u);
  if (buf == NULL) {
    fclose(fp);
    return MODEL_FAULT_IO;
  }
  n = fread(buf, 1u, MODEL_TEMPLATE_MAX_BYTES + 1u, fp);
  err = ferror(fp);
  fclose(fp);
  if (err != 0) {
    free(buf);
    return MODEL_FAULT_IO;
  }
  if (n > MODEL_TEMPLATE_MAX_BYTES) {
    free(buf);
    return MODEL_FAULT_OVER;
  }
  buf[n] = '\0';
  out->bytes = buf;
  out->len = n;
  return MODEL_OK;
}

void model_template_free(ModelTemplate *tpl) {
  if (tpl == NULL) return;
  free(tpl->bytes);
  tpl->bytes = NULL;
  tpl->len = 0u;
}

void model_hash_compute(unsigned char out[SHA256_DIGEST],
                        const char *model_id,
                        const unsigned char *tpl_bytes, size_t tpl_len) {
  Sha256Ctx ctx;
  unsigned char nul = 0u;
  const char *id = model_id != NULL ? model_id : "";
  sha256_init_tag(&ctx, MODEL_HASH_TAG);
  sha256_update(&ctx, (const unsigned char *)id, strlen(id));
  sha256_update(&ctx, &nul, 1u);
  if (tpl_bytes != NULL && tpl_len > 0u)
    sha256_update(&ctx, tpl_bytes, tpl_len);
  sha256_final(&ctx, out);
}

static int valid_host_char(unsigned char c) {
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
    return 1;
  return c == '.' || c == '-' || c == '_' || c == ':';
}

ModelFault model_parse_endpoint(const char *endpoint,
                                char *host_out, size_t host_cap,
                                uint16_t *port_out) {
  const char *p = endpoint;
  const char *host_start;
  size_t host_len;
  uint32_t port = MODEL_DEFAULT_PORT;
  size_t i;
  if (endpoint == NULL || host_out == NULL || host_cap < 2u || port_out == NULL)
    return MODEL_FAULT_IO;
  if (strncmp(p, "http://", 7u) == 0) {
    p += 7u;
  } else if (strstr(p, "://") != NULL) {
    return MODEL_FAULT_IO;
  }
  if (*p == '\0') return MODEL_FAULT_IO;
  if (*p == '[') {
    const char *close = strchr(p + 1, ']');
    if (close == NULL) return MODEL_FAULT_IO;
    host_start = p + 1;
    host_len = (size_t)(close - host_start);
    p = close + 1;
    if (*p == ':') {
      p++;
      if (*p == '\0') return MODEL_FAULT_IO;
      port = 0u;
      while (*p != '\0' && *p != '/') {
        if (*p < '0' || *p > '9') return MODEL_FAULT_IO;
        port = port * 10u + (uint32_t)(*p - '0');
        if (port > 65535u) return MODEL_FAULT_IO;
        p++;
      }
      if (port == 0u) return MODEL_FAULT_IO;
    }
  } else {
    const char *colon = strchr(p, ':');
    const char *slash = strchr(p, '/');
    const char *end = slash != NULL ? slash : p + strlen(p);
    if (colon != NULL && colon < end) {
      const char *q = colon + 1;
      host_start = p;
      host_len = (size_t)(colon - p);
      if (q == end) return MODEL_FAULT_IO;
      port = 0u;
      while (q < end) {
        if (*q < '0' || *q > '9') return MODEL_FAULT_IO;
        port = port * 10u + (uint32_t)(*q - '0');
        if (port > 65535u) return MODEL_FAULT_IO;
        q++;
      }
      if (port == 0u) return MODEL_FAULT_IO;
    } else {
      host_start = p;
      host_len = (size_t)(end - p);
    }
    p = end;
  }
  /* Only an optional trailing "/" is permitted in a base endpoint URL. */
  if (*p == '/') p++;
  if (*p != '\0') return MODEL_FAULT_IO;
  if (host_len == 0u || host_len >= host_cap) return MODEL_FAULT_IO;
  for (i = 0u; i < host_len; i++) {
    if (!valid_host_char((unsigned char)host_start[i]))
      return MODEL_FAULT_IO;
  }
  memcpy(host_out, host_start, host_len);
  host_out[host_len] = '\0';
  *port_out = (uint16_t)port;
  return MODEL_OK;
}

static size_t utf8_lead_len(unsigned char c) {
  if ((c & 0x80u) == 0u) return 1u;
  if ((c & 0xE0u) == 0xC0u) return 2u;
  if ((c & 0xF0u) == 0xE0u) return 3u;
  if ((c & 0xF8u) == 0xF0u) return 4u;
  return 0u;
}

size_t model_utf8_cap(const char *s, size_t len, size_t max_bytes) {
  size_t cut;
  size_t back;
  if (s == NULL || len == 0u || max_bytes == 0u) return 0u;
  if (len <= max_bytes) return len;
  cut = max_bytes;
  /* Walk back over up to 3 trailing bytes to check if the last character
   * starting before CUT extends past MAX_BYTES. */
  for (back = 1u; back <= 4u && back <= cut; back++) {
    size_t pos = cut - back;
    unsigned char b = (unsigned char)s[pos];
    if ((b & 0xC0u) == 0x80u)
      continue;
    {
      size_t seq = utf8_lead_len(b);
      if (seq == 0u) return cut;
      if (pos + seq > max_bytes) return pos;
      return cut;
    }
  }
  return cut;
}

void model_buf_init(ModelBuf *b, size_t limit) {
  if (b == NULL) return;
  b->data = NULL;
  b->len = 0u;
  b->cap = 0u;
  b->limit = limit;
}

void model_buf_free(ModelBuf *b) {
  if (b == NULL) return;
  free(b->data);
  b->data = NULL;
  b->len = 0u;
  b->cap = 0u;
}

static ModelFault model_buf_grow(ModelBuf *b, size_t add) {
  size_t need;
  size_t new_cap;
  unsigned char *p;
  if (b == NULL) return MODEL_FAULT_IO;
  if (add > b->limit || b->len > b->limit - add) return MODEL_FAULT_OVER;
  need = b->len + add + 1u;
  if (need <= b->cap) return MODEL_OK;
  new_cap = b->cap == 0u ? 256u : b->cap;
  while (new_cap < need) {
    if (new_cap > (b->limit + 1u) / 2u) {
      new_cap = b->limit + 1u;
      break;
    }
    new_cap *= 2u;
  }
  if (new_cap < need) new_cap = need;
  p = realloc(b->data, new_cap);
  if (p == NULL) return MODEL_FAULT_IO;
  b->data = p;
  b->cap = new_cap;
  return MODEL_OK;
}

ModelFault model_buf_append(ModelBuf *b, const void *src, size_t n) {
  ModelFault st;
  if (n == 0u) {
    if (b->cap == 0u) {
      st = model_buf_grow(b, 0u);
      if (st != MODEL_OK) return st;
      b->data[0] = '\0';
    }
    return MODEL_OK;
  }
  if (src == NULL) return MODEL_FAULT_IO;
  st = model_buf_grow(b, n);
  if (st != MODEL_OK) return st;
  memcpy(b->data + b->len, src, n);
  b->len += n;
  b->data[b->len] = '\0';
  return MODEL_OK;
}

ModelFault model_buf_append_byte(ModelBuf *b, unsigned char c) {
  return model_buf_append(b, &c, 1u);
}

ModelFault model_buf_append_cstr(ModelBuf *b, const char *s) {
  if (s == NULL) return MODEL_FAULT_IO;
  return model_buf_append(b, s, strlen(s));
}

ModelFault model_buf_append_json_str(ModelBuf *b, const char *s, size_t len) {
  static const char HEX[] = "0123456789abcdef";
  ModelFault st = model_buf_append_byte(b, '"');
  size_t i;
  if (st != MODEL_OK) return st;
  for (i = 0u; i < len; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '"' || c == '\\') {
      char esc[2];
      esc[0] = '\\';
      esc[1] = (char)c;
      st = model_buf_append(b, esc, 2u);
    } else if (c == '\b') {
      st = model_buf_append(b, "\\b", 2u);
    } else if (c == '\f') {
      st = model_buf_append(b, "\\f", 2u);
    } else if (c == '\n') {
      st = model_buf_append(b, "\\n", 2u);
    } else if (c == '\r') {
      st = model_buf_append(b, "\\r", 2u);
    } else if (c == '\t') {
      st = model_buf_append(b, "\\t", 2u);
    } else if (c < 0x20u) {
      char esc[6];
      esc[0] = '\\';
      esc[1] = 'u';
      esc[2] = '0';
      esc[3] = '0';
      esc[4] = HEX[(c >> 4u) & 0x0fu];
      esc[5] = HEX[c & 0x0fu];
      st = model_buf_append(b, esc, 6u);
    } else {
      st = model_buf_append_byte(b, c);
    }
    if (st != MODEL_OK) return st;
  }
  return model_buf_append_byte(b, '"');
}

ModelFault model_template_render(const ModelTemplate *tpl,
                                 const char *slot1, const char *val1, size_t len1,
                                 const char *slot2, const char *val2, size_t len2,
                                 ModelBuf *out) {
  size_t s1_len;
  size_t s2_len;
  int hit1 = 0;
  int hit2 = 0;
  size_t i = 0u;
  ModelFault st;
  if (tpl == NULL || tpl->bytes == NULL || slot1 == NULL || out == NULL)
    return MODEL_FAULT_IO;
  s1_len = strlen(slot1);
  s2_len = slot2 != NULL ? strlen(slot2) : 0u;
  if (s1_len == 0u) return MODEL_FAULT_IO;
  if (slot2 != NULL && s2_len == 0u) return MODEL_FAULT_IO;
  while (i < tpl->len) {
    if (i + s1_len <= tpl->len && memcmp(tpl->bytes + i, slot1, s1_len) == 0) {
      st = model_buf_append(out, val1 != NULL ? val1 : "", len1);
      if (st != MODEL_OK) return st;
      hit1 = 1;
      i += s1_len;
    } else if (slot2 != NULL && i + s2_len <= tpl->len
               && memcmp(tpl->bytes + i, slot2, s2_len) == 0) {
      st = model_buf_append(out, val2 != NULL ? val2 : "", len2);
      if (st != MODEL_OK) return st;
      hit2 = 1;
      i += s2_len;
    } else {
      st = model_buf_append_byte(out, tpl->bytes[i]);
      if (st != MODEL_OK) return st;
      i++;
    }
  }
  if (!hit1 || (slot2 != NULL && !hit2))
    return MODEL_FAULT_IO;
  return MODEL_OK;
}
