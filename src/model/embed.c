/* CodeRankEmbed Q8_0 Ollama HTTP adapter and integer-only JSON decoder (S5, M1, M3, R1). */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include "model/embed.h"

#include <string.h>

#define EMBED_JSON_DEPTH_MAX 32u
#define EMBED_FIXED_CAP 1000000000000000LL /* 10^15 (10^6 scaled by 10^9) */
#define EMBED_MAX_EXP 308
#define EMBED_EXP_CLAMP 1000000

void embed_vec_pack(const int16_t comps[EMBED_DIMS], unsigned char blob[EMBED_VEC_BYTES]) {
  uint32_t i;
  for (i = 0u; i < EMBED_DIMS; i++) {
    uint16_t u = (uint16_t)comps[i];
    blob[2u * i] = (unsigned char)(u & 0xffu);
    blob[2u * i + 1u] = (unsigned char)((u >> 8u) & 0xffu);
  }
}

void embed_vec_unpack(const unsigned char blob[EMBED_VEC_BYTES], int16_t comps[EMBED_DIMS]) {
  uint32_t i;
  for (i = 0u; i < EMBED_DIMS; i++) {
    uint16_t u = (uint16_t)blob[2u * i] | ((uint16_t)blob[2u * i + 1u] << 8u);
    int32_t s = u >= 32768u ? (int32_t)u - 65536 : (int32_t)u;
    comps[i] = (int16_t)s;
  }
}

/* Exact floor(sqrt(n)) via 32-step non-restoring bit algorithm (integer-only). */
static uint64_t isqrt64_round(uint64_t n) {
  uint64_t rem = 0u;
  uint64_t root = 0u;
  uint32_t i;
  for (i = 0u; i < 32u; i++) {
    uint64_t top = (n >> 62u) & 3u;
    n <<= 2u;
    rem = (rem << 2u) | top;
    root <<= 1u;
    if (rem >= (root << 1u) + 1u) {
      rem -= (root << 1u) + 1u;
      root |= 1u;
    }
  }
  /* Round to nearest: (root + 0.5)^2 = root^2 + root + 0.25, so round up iff rem > root. */
  if (rem > root) root++;
  return root;
}

void embed_l2_quantize(const int64_t raw[EMBED_DIMS], int16_t out[EMBED_DIMS]) {
  uint64_t max_abs = 0u;
  uint64_t y[EMBED_DIMS];
  unsigned char neg[EMBED_DIMS];
  uint32_t i;
  int shift = 0;
  uint64_t sum = 0u;
  uint64_t norm;

  for (i = 0u; i < EMBED_DIMS; i++) {
    int64_t v = raw[i];
    uint64_t a;
    if (v < 0) {
      neg[i] = 1u;
      a = (uint64_t)(-(v + 1)) + 1u;
    } else {
      neg[i] = 0u;
      a = (uint64_t)v;
    }
    y[i] = a;
    if (a > max_abs) max_abs = a;
  }
  if (max_abs == 0u) {
    memset(out, 0, EMBED_DIMS * sizeof out[0]);
    return;
  }

  /* Scale max_abs into [2^24, 2^25 - 1] so sum(y_i^2) < 768 * 2^50 < 2^60. */
  while (max_abs >= (1ULL << 25u) && shift < 60) {
    max_abs >>= 1u;
    shift++;
  }
  while (max_abs < (1ULL << 24u) && shift > -30) {
    max_abs <<= 1u;
    shift--;
  }

  for (i = 0u; i < EMBED_DIMS; i++) {
    uint64_t v = y[i];
    if (shift > 0) {
      uint64_t half = 1ULL << (unsigned)(shift - 1);
      v = (v + half) >> (unsigned)shift;
    } else if (shift < 0) {
      v = v << (unsigned)(-shift);
    }
    y[i] = v;
    sum += v * v;
  }

  norm = isqrt64_round(sum);
  if (norm == 0u) {
    memset(out, 0, EMBED_DIMS * sizeof out[0]);
    return;
  }

  for (i = 0u; i < EMBED_DIMS; i++) {
    uint64_t num = 32767ULL * y[i];
    uint64_t q = (num + norm / 2u) / norm;
    if (q > 32767u) q = 32767u;
    out[i] = neg[i] != 0u ? (int16_t)(-(int32_t)q) : (int16_t)q;
  }
}

/* ---- Float-free JSON parser for /api/embed and /api/embeddings ---- */

typedef struct {
  const unsigned char *s;
  size_t len;
  size_t pos;
  uint32_t depth;
} JsonCur;

static void j_skip_ws(JsonCur *c) {
  while (c->pos < c->len) {
    unsigned char ch = c->s[c->pos];
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') c->pos++;
    else break;
  }
}

static int j_is_hex(unsigned char ch) {
  return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
}

/* Skips a JSON string and optionally checks exact equality to KEY (when KEY != NULL,
 * without unescaping: keys we match are plain ASCII identifiers). */
static ModelFault j_scan_string(JsonCur *c, const char *key, int *eq_out) {
  size_t start;
  size_t end;
  int has_esc = 0;
  if (eq_out != NULL) *eq_out = 0;
  if (c->pos >= c->len || c->s[c->pos] != '"') return MODEL_FAULT_BAD_JSON;
  c->pos++;
  start = c->pos;
  while (c->pos < c->len) {
    unsigned char ch = c->s[c->pos++];
    if (ch == '"') {
      end = c->pos - 1u;
      if (key != NULL && eq_out != NULL && !has_esc) {
        size_t klen = strlen(key);
        if (end - start == klen && memcmp(c->s + start, key, klen) == 0)
          *eq_out = 1;
      }
      return MODEL_OK;
    }
    if (ch < 0x20u) return MODEL_FAULT_BAD_JSON;
    if (ch == '\\') {
      has_esc = 1;
      if (c->pos >= c->len) return MODEL_FAULT_BAD_JSON;
      ch = c->s[c->pos++];
      switch (ch) {
        case '"': case '\\': case '/': case 'b':
        case 'f': case 'n': case 'r': case 't':
          break;
        case 'u': {
          uint32_t k;
          if (c->len - c->pos < 4u) return MODEL_FAULT_BAD_JSON;
          for (k = 0u; k < 4u; k++) {
            if (!j_is_hex(c->s[c->pos++])) return MODEL_FAULT_BAD_JSON;
          }
          break;
        }
        default:
          return MODEL_FAULT_BAD_JSON;
      }
    }
  }
  return MODEL_FAULT_BAD_JSON;
}

static ModelFault j_skip_number(JsonCur *c) {
  if (c->pos < c->len && c->s[c->pos] == '-') c->pos++;
  if (c->pos >= c->len) return MODEL_FAULT_BAD_JSON;
  if (c->s[c->pos] == '0') {
    c->pos++;
    if (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9')
      return MODEL_FAULT_BAD_JSON;
  } else if (c->s[c->pos] >= '1' && c->s[c->pos] <= '9') {
    while (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9') c->pos++;
  } else {
    return MODEL_FAULT_BAD_JSON;
  }
  if (c->pos < c->len && c->s[c->pos] == '.') {
    c->pos++;
    if (c->pos >= c->len || c->s[c->pos] < '0' || c->s[c->pos] > '9')
      return MODEL_FAULT_BAD_JSON;
    while (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9') c->pos++;
  }
  if (c->pos < c->len && (c->s[c->pos] == 'e' || c->s[c->pos] == 'E')) {
    c->pos++;
    if (c->pos < c->len && (c->s[c->pos] == '+' || c->s[c->pos] == '-')) c->pos++;
    if (c->pos >= c->len || c->s[c->pos] < '0' || c->s[c->pos] > '9')
      return MODEL_FAULT_BAD_JSON;
    while (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9') c->pos++;
  }
  return MODEL_OK;
}

static ModelFault j_skip_value(JsonCur *c);

static ModelFault j_skip_array(JsonCur *c) {
  ModelFault st;
  if (c->depth >= EMBED_JSON_DEPTH_MAX) return MODEL_FAULT_BAD_JSON;
  c->depth++;
  c->pos++; /* '[' */
  j_skip_ws(c);
  if (c->pos < c->len && c->s[c->pos] == ']') {
    c->pos++;
    c->depth--;
    return MODEL_OK;
  }
  while (c->pos < c->len) {
    st = j_skip_value(c);
    if (st != MODEL_OK) {
      c->depth--;
      return st;
    }
    j_skip_ws(c);
    if (c->pos < c->len && c->s[c->pos] == ',') {
      c->pos++;
      j_skip_ws(c);
      continue;
    }
    if (c->pos < c->len && c->s[c->pos] == ']') {
      c->pos++;
      c->depth--;
      return MODEL_OK;
    }
    break;
  }
  c->depth--;
  return MODEL_FAULT_BAD_JSON;
}

static ModelFault j_skip_object(JsonCur *c) {
  ModelFault st;
  if (c->depth >= EMBED_JSON_DEPTH_MAX) return MODEL_FAULT_BAD_JSON;
  c->depth++;
  c->pos++; /* '{' */
  j_skip_ws(c);
  if (c->pos < c->len && c->s[c->pos] == '}') {
    c->pos++;
    c->depth--;
    return MODEL_OK;
  }
  while (c->pos < c->len) {
    st = j_scan_string(c, NULL, NULL);
    if (st != MODEL_OK) {
      c->depth--;
      return st;
    }
    j_skip_ws(c);
    if (c->pos >= c->len || c->s[c->pos] != ':') {
      c->depth--;
      return MODEL_FAULT_BAD_JSON;
    }
    c->pos++;
    j_skip_ws(c);
    st = j_skip_value(c);
    if (st != MODEL_OK) {
      c->depth--;
      return st;
    }
    j_skip_ws(c);
    if (c->pos < c->len && c->s[c->pos] == ',') {
      c->pos++;
      j_skip_ws(c);
      continue;
    }
    if (c->pos < c->len && c->s[c->pos] == '}') {
      c->pos++;
      c->depth--;
      return MODEL_OK;
    }
    break;
  }
  c->depth--;
  return MODEL_FAULT_BAD_JSON;
}

static ModelFault j_skip_value(JsonCur *c) {
  j_skip_ws(c);
  if (c->pos >= c->len) return MODEL_FAULT_BAD_JSON;
  switch (c->s[c->pos]) {
    case '"':
      return j_scan_string(c, NULL, NULL);
    case '[':
      return j_skip_array(c);
    case '{':
      return j_skip_object(c);
    case 't':
      if (c->len - c->pos >= 4u && memcmp(c->s + c->pos, "true", 4u) == 0) {
        c->pos += 4u;
        return MODEL_OK;
      }
      return MODEL_FAULT_BAD_JSON;
    case 'f':
      if (c->len - c->pos >= 5u && memcmp(c->s + c->pos, "false", 5u) == 0) {
        c->pos += 5u;
        return MODEL_OK;
      }
      return MODEL_FAULT_BAD_JSON;
    case 'n':
      if (c->len - c->pos >= 4u && memcmp(c->s + c->pos, "null", 4u) == 0) {
        c->pos += 4u;
        return MODEL_OK;
      }
      return MODEL_FAULT_BAD_JSON;
    default:
      return j_skip_number(c);
  }
}

/* Parses one JSON finite number into signed int64 scaled by 10^9, saturating
 * at +-EMBED_FIXED_CAP. Refuses NaN, Infinity, null, strings, bad grammar and
 * exponents > EMBED_MAX_EXP with MODEL_FAULT_BAD_NUMBER. */
static ModelFault j_parse_fixed_i64(JsonCur *c, int64_t *out) {
  int neg = 0;
  uint64_t mant = 0u;
  uint32_t sig = 0u;
  int64_t dec_exp = 0;
  int round_digit = 0;
  int has_round = 0;
  int sticky = 0;
  int64_t exp_val = 0;
  int64_t shift;
  uint64_t mag;

  j_skip_ws(c);
  if (c->pos >= c->len) return MODEL_FAULT_BAD_JSON;
  if (c->s[c->pos] == '-') {
    neg = 1;
    c->pos++;
  }
  if (c->pos >= c->len) return MODEL_FAULT_BAD_NUMBER;

  /* Integer part. */
  if (c->s[c->pos] == '0') {
    c->pos++;
    if (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9')
      return MODEL_FAULT_BAD_NUMBER;
  } else if (c->s[c->pos] >= '1' && c->s[c->pos] <= '9') {
    while (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9') {
      uint64_t d = (uint64_t)(c->s[c->pos++] - '0');
      if (sig == 0u) {
        if (d != 0u) {
          mant = d;
          sig = 1u;
          dec_exp = 0;
        }
      } else if (sig < 18u) {
        mant = mant * 10u + d;
        sig++;
      } else {
        if (!has_round) {
          round_digit = (int)d;
          has_round = 1;
        } else if (d != 0u) {
          sticky = 1;
        }
        if (dec_exp < EMBED_EXP_CLAMP) dec_exp++;
      }
    }
  } else {
    return MODEL_FAULT_BAD_NUMBER;
  }

  /* Fractional part. */
  if (c->pos < c->len && c->s[c->pos] == '.') {
    int64_t frac_idx = 0;
    c->pos++;
    if (c->pos >= c->len || c->s[c->pos] < '0' || c->s[c->pos] > '9')
      return MODEL_FAULT_BAD_NUMBER;
    while (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9') {
      uint64_t d = (uint64_t)(c->s[c->pos++] - '0');
      if (frac_idx < EMBED_EXP_CLAMP) frac_idx++;
      if (sig == 0u) {
        if (d != 0u) {
          mant = d;
          sig = 1u;
          dec_exp = -frac_idx;
        }
      } else if (sig < 18u) {
        mant = mant * 10u + d;
        sig++;
        if (dec_exp > -EMBED_EXP_CLAMP) dec_exp--;
      } else {
        if (!has_round) {
          round_digit = (int)d;
          has_round = 1;
        } else if (d != 0u) {
          sticky = 1;
        }
      }
    }
  }

  /* Exponent part. */
  if (c->pos < c->len && (c->s[c->pos] == 'e' || c->s[c->pos] == 'E')) {
    int exp_neg = 0;
    c->pos++;
    if (c->pos < c->len && (c->s[c->pos] == '+' || c->s[c->pos] == '-')) {
      exp_neg = (c->s[c->pos] == '-');
      c->pos++;
    }
    if (c->pos >= c->len || c->s[c->pos] < '0' || c->s[c->pos] > '9')
      return MODEL_FAULT_BAD_NUMBER;
    while (c->pos < c->len && c->s[c->pos] >= '0' && c->s[c->pos] <= '9') {
      int64_t d = (int64_t)(c->s[c->pos++] - '0');
      if (exp_val < EMBED_EXP_CLAMP) exp_val = exp_val * 10 + d;
    }
    if (exp_neg) exp_val = -exp_val;
  }

  /* Ensure token ends at a valid JSON delimiter. */
  if (c->pos < c->len) {
    unsigned char ch = c->s[c->pos];
    if (ch != ',' && ch != ']' && ch != '}' && ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n')
      return MODEL_FAULT_BAD_NUMBER;
  }

  if (sig == 0u || mant == 0u) {
    *out = 0;
    return MODEL_OK;
  }

  /* Total scientific order of magnitude: most significant digit is at
   * dec_exp + (sig - 1) + exp_val. Refuse non-finite binary64 range (> 308). */
  if (dec_exp + (int64_t)(sig - 1u) + exp_val > EMBED_MAX_EXP)
    return MODEL_FAULT_BAD_NUMBER;

  shift = dec_exp + exp_val + 9;
  if (shift < -18) {
    *out = 0;
    return MODEL_OK;
  }
  if (shift < 0) {
    uint64_t div = 1u;
    int64_t k;
    uint64_t q;
    uint64_t rem;
    for (k = 0; k < -shift; k++) div *= 10u;
    q = mant / div;
    rem = mant % div;
    if (rem > div / 2u || (rem == div / 2u && (round_digit > 0 || sticky || (q & 1u) != 0u)))
      q++;
    mag = q;
  } else {
    int64_t k;
    mag = mant;
    if (shift == 0 && (round_digit > 5 || (round_digit == 5 && (sticky || (mag & 1u) != 0u))))
      mag++;
    for (k = 0; k < shift; k++) {
      if (mag > (uint64_t)EMBED_FIXED_CAP / 10u) {
        mag = (uint64_t)EMBED_FIXED_CAP;
        break;
      }
      mag *= 10u;
    }
  }
  if (mag > (uint64_t)EMBED_FIXED_CAP) mag = (uint64_t)EMBED_FIXED_CAP;
  *out = neg ? -(int64_t)mag : (int64_t)mag;
  return MODEL_OK;
}

static ModelFault j_parse_vec_array(JsonCur *c, int64_t raw[EMBED_DIMS]) {
  uint32_t count = 0u;
  j_skip_ws(c);
  if (c->pos >= c->len || c->s[c->pos] != '[') return MODEL_FAULT_BAD_JSON;
  c->pos++;
  j_skip_ws(c);
  if (c->pos < c->len && c->s[c->pos] == ']') {
    c->pos++;
    return MODEL_FAULT_BAD_DIMS;
  }
  while (c->pos < c->len) {
    int64_t val = 0;
    ModelFault st = j_parse_fixed_i64(c, &val);
    if (st != MODEL_OK) return st;
    if (count < EMBED_DIMS) raw[count] = val;
    count++;
    j_skip_ws(c);
    if (c->pos < c->len && c->s[c->pos] == ',') {
      c->pos++;
      j_skip_ws(c);
      continue;
    }
    if (c->pos < c->len && c->s[c->pos] == ']') {
      c->pos++;
      return count == EMBED_DIMS ? MODEL_OK : MODEL_FAULT_BAD_DIMS;
    }
    return MODEL_FAULT_BAD_JSON;
  }
  return MODEL_FAULT_BAD_JSON;
}

ModelFault embed_parse_response(const unsigned char *json, size_t len,
                                int16_t comps[EMBED_DIMS],
                                unsigned char blob[EMBED_VEC_BYTES]) {
  JsonCur c;
  int64_t raw[EMBED_DIMS];
  int found = 0;
  int closed = 0;
  ModelFault st;

  if (json == NULL || comps == NULL || blob == NULL) return MODEL_FAULT_IO;
  memset(&c, 0, sizeof c);
  c.s = json;
  c.len = len;
  j_skip_ws(&c);
  if (c.pos >= c.len || c.s[c.pos] != '{') return MODEL_FAULT_BAD_JSON;
  c.pos++;
  j_skip_ws(&c);
  if (c.pos < c.len && c.s[c.pos] == '}') return MODEL_FAULT_BAD_JSON;

  while (c.pos < c.len) {
    int is_embeddings = 0;
    int is_embedding = 0;
    size_t key_start = c.pos;
    st = j_scan_string(&c, "embeddings", &is_embeddings);
    if (st != MODEL_OK) return st;
    if (!is_embeddings) {
      c.pos = key_start;
      st = j_scan_string(&c, "embedding", &is_embedding);
      if (st != MODEL_OK) return st;
    }
    j_skip_ws(&c);
    if (c.pos >= c.len || c.s[c.pos] != ':') return MODEL_FAULT_BAD_JSON;
    c.pos++;
    j_skip_ws(&c);

    if (is_embeddings && !found) {
      if (c.pos >= c.len || c.s[c.pos] != '[') return MODEL_FAULT_BAD_JSON;
      c.pos++;
      j_skip_ws(&c);
      if (c.pos >= c.len || c.s[c.pos] == ']') return MODEL_FAULT_BAD_DIMS;
      st = j_parse_vec_array(&c, raw);
      if (st != MODEL_OK) return st;
      found = 1;
      j_skip_ws(&c);
      while (c.pos < c.len && c.s[c.pos] == ',') {
        c.pos++;
        st = j_skip_value(&c);
        if (st != MODEL_OK) return st;
        j_skip_ws(&c);
      }
      if (c.pos >= c.len || c.s[c.pos] != ']') return MODEL_FAULT_BAD_JSON;
      c.pos++;
    } else if (is_embedding && !found) {
      st = j_parse_vec_array(&c, raw);
      if (st != MODEL_OK) return st;
      found = 1;
    } else {
      st = j_skip_value(&c);
      if (st != MODEL_OK) return st;
    }

    j_skip_ws(&c);
    if (c.pos < c.len && c.s[c.pos] == ',') {
      c.pos++;
      j_skip_ws(&c);
      continue;
    }
    if (c.pos < c.len && c.s[c.pos] == '}') {
      c.pos++;
      closed = 1;
      break;
    }
    return MODEL_FAULT_BAD_JSON;
  }

  j_skip_ws(&c);
  if (c.pos != c.len || !closed) return MODEL_FAULT_BAD_JSON;
  if (!found) return MODEL_FAULT_BAD_JSON;

  embed_l2_quantize(raw, comps);
  embed_vec_pack(comps, blob);
  return MODEL_OK;
}

static ModelFault embed_call(const NetOps *ops, const EmbedConfig *cfg,
                             const char *input, size_t len, EmbedResult *out) {
  ModelBuf req_body;
  HttpPostReq req;
  HttpResponse resp;
  size_t capped;
  const char *model_id;
  ModelFault st;

  if (out == NULL) return MODEL_FAULT_IO;
  memset(out, 0, sizeof *out);
  if (cfg == NULL || cfg->host == NULL || cfg->port == 0u) {
    out->fault = MODEL_FAULT_IO;
    return MODEL_FAULT_IO;
  }
  model_id = cfg->model_id != NULL && cfg->model_id[0] != '\0'
      ? cfg->model_id : MODEL_DEFAULT_EMBED_ID;
  capped = model_utf8_cap(input != NULL ? input : "", len, MODEL_EMBED_INPUT_CAP);

  model_buf_init(&req_body, 16384u);
  st = model_buf_append_cstr(&req_body, "{\"model\":");
  if (st == MODEL_OK) st = model_buf_append_json_str(&req_body, model_id, strlen(model_id));
  if (st == MODEL_OK) st = model_buf_append_cstr(&req_body, ",\"input\":");
  if (st == MODEL_OK) st = model_buf_append_json_str(&req_body, input != NULL ? input : "", capped);
  if (st == MODEL_OK) st = model_buf_append_byte(&req_body, '}');
  if (st != MODEL_OK) {
    model_buf_free(&req_body);
    out->fault = st;
    return st;
  }

  req.host = cfg->host;
  req.port = cfg->port;
  req.path = "/api/embed";
  req.body = req_body.data;
  req.body_len = req_body.len;
  req.timeout_ms = cfg->timeout_ms;
  req.resp_cap = cfg->resp_cap;

  st = http_post_json(ops, &req, &resp);
  model_buf_free(&req_body);
  out->http_status = resp.status;
  out->err_num = resp.err_num;
  if (st != MODEL_OK) {
    http_response_free(&resp);
    out->fault = st;
    return st;
  }

  st = embed_parse_response(resp.body, resp.body_len, out->comps, out->blob);
  http_response_free(&resp);
  out->fault = st;
  return st;
}

ModelFault model_embed_doc(const NetOps *ops, const EmbedConfig *cfg,
                           const char *text, size_t len, EmbedResult *out) {
  return embed_call(ops, cfg, text, len, out);
}

ModelFault model_embed_query(const NetOps *ops, const EmbedConfig *cfg,
                             const char *query, size_t len, EmbedResult *out) {
  ModelBuf rendered;
  ModelFault st;
  size_t q_cap;
  if (out == NULL) return MODEL_FAULT_IO;
  memset(out, 0, sizeof *out);
  if (cfg == NULL || cfg->tpl == NULL) {
    out->fault = MODEL_FAULT_IO;
    return MODEL_FAULT_IO;
  }
  q_cap = model_utf8_cap(query != NULL ? query : "", len, MODEL_EMBED_INPUT_CAP);
  model_buf_init(&rendered, MODEL_TEMPLATE_MAX_BYTES + MODEL_EMBED_INPUT_CAP + 256u);
  st = model_template_render(cfg->tpl, "{{query}}",
                             query != NULL ? query : "", q_cap,
                             NULL, NULL, 0u, &rendered);
  if (st != MODEL_OK) {
    model_buf_free(&rendered);
    out->fault = st;
    return st;
  }
  st = embed_call(ops, cfg, (const char *)rendered.data, rendered.len, out);
  model_buf_free(&rendered);
  return st;
}
