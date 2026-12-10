/* FastApply-1.5B-v1.0 Q8_0 adapter with L2 check and splice fallback (S5, M2, R1). */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include "model/apply.h"

#include <stdlib.h>
#include <string.h>

#define APPLY_JSON_DEPTH_MAX 32u
#define APPLY_PROMPT_LIMIT (2u * 1024u * 1024u)
#define APPLY_REQ_LIMIT (4u * 1024u * 1024u)
#define APPLY_OPEN_TAG "<updated-code>"
#define APPLY_CLOSE_TAG "</updated-code>"

const char *apply_source_text(ApplySource src) {
  switch (src) {
    case APPLY_SRC_MODEL: return "MODEL";
    case APPLY_SRC_SPLICE: return "SPLICE";
  }
  return "SPLICE";
}

const char *apply_check_text(ApplyCheck chk) {
  switch (chk) {
    case APPLY_CHECK_OK: return "ok";
    case APPLY_CHECK_TRANSPORT: return "transport";
    case APPLY_CHECK_OFF_PHI: return "off-phi violation";
    case APPLY_CHECK_ON_PHI: return "on-phi violation";
  }
  return "transport";
}

void apply_result_free(ApplyResult *res) {
  if (res == NULL) return;
  free(res->code);
  res->code = NULL;
  res->code_len = 0u;
}

/* ---- Float-free JSON parser for /api/generate ---- */

typedef struct {
  const unsigned char *s;
  size_t len;
  size_t pos;
  uint32_t depth;
} AJsonCur;

static void aj_skip_ws(AJsonCur *c) {
  while (c->pos < c->len) {
    unsigned char ch = c->s[c->pos];
    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') c->pos++;
    else break;
  }
}

static int aj_hex_val(unsigned char ch) {
  if (ch >= '0' && ch <= '9') return (int)(ch - '0');
  if (ch >= 'a' && ch <= 'f') return 10 + (int)(ch - 'a');
  if (ch >= 'A' && ch <= 'F') return 10 + (int)(ch - 'A');
  return -1;
}

static int aj_read_hex4(AJsonCur *c, uint32_t *out) {
  uint32_t v = 0u;
  uint32_t i;
  if (c->len - c->pos < 4u) return 0;
  for (i = 0u; i < 4u; i++) {
    int d = aj_hex_val(c->s[c->pos++]);
    if (d < 0) return 0;
    v = (v << 4u) | (uint32_t)d;
  }
  *out = v;
  return 1;
}

static ModelFault aj_emit_utf8(ModelBuf *out, uint32_t cp) {
  unsigned char buf[4];
  if (cp <= 0x7fu) {
    buf[0] = (unsigned char)cp;
    return model_buf_append(out, buf, 1u);
  }
  if (cp <= 0x7ffu) {
    buf[0] = (unsigned char)(0xc0u | (cp >> 6u));
    buf[1] = (unsigned char)(0x80u | (cp & 0x3fu));
    return model_buf_append(out, buf, 2u);
  }
  if (cp <= 0xffffu) {
    buf[0] = (unsigned char)(0xe0u | (cp >> 12u));
    buf[1] = (unsigned char)(0x80u | ((cp >> 6u) & 0x3fu));
    buf[2] = (unsigned char)(0x80u | (cp & 0x3fu));
    return model_buf_append(out, buf, 3u);
  }
  if (cp <= 0x10ffffu) {
    buf[0] = (unsigned char)(0xf0u | (cp >> 18u));
    buf[1] = (unsigned char)(0x80u | ((cp >> 12u) & 0x3fu));
    buf[2] = (unsigned char)(0x80u | ((cp >> 6u) & 0x3fu));
    buf[3] = (unsigned char)(0x80u | (cp & 0x3fu));
    return model_buf_append(out, buf, 4u);
  }
  return MODEL_FAULT_BAD_JSON;
}

/* Parses a JSON string; if OUT != NULL writes unescaped UTF-8 bytes to OUT;
 * if KEY != NULL sets *EQ_OUT when exact plain ASCII key matches. */
static ModelFault aj_parse_string(AJsonCur *c, ModelBuf *out,
                                  const char *key, int *eq_out) {
  size_t start;
  int has_esc = 0;
  ModelFault st;
  if (eq_out != NULL) *eq_out = 0;
  if (c->pos >= c->len || c->s[c->pos] != '"') return MODEL_FAULT_BAD_JSON;
  c->pos++;
  start = c->pos;
  while (c->pos < c->len) {
    unsigned char ch = c->s[c->pos++];
    if (ch == '"') {
      size_t end = c->pos - 1u;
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
        case '"': case '\\': case '/':
          if (out != NULL) {
            st = model_buf_append_byte(out, ch);
            if (st != MODEL_OK) return st;
          }
          break;
        case 'b':
          if (out != NULL) {
            st = model_buf_append_byte(out, '\b');
            if (st != MODEL_OK) return st;
          }
          break;
        case 'f':
          if (out != NULL) {
            st = model_buf_append_byte(out, '\f');
            if (st != MODEL_OK) return st;
          }
          break;
        case 'n':
          if (out != NULL) {
            st = model_buf_append_byte(out, '\n');
            if (st != MODEL_OK) return st;
          }
          break;
        case 'r':
          if (out != NULL) {
            st = model_buf_append_byte(out, '\r');
            if (st != MODEL_OK) return st;
          }
          break;
        case 't':
          if (out != NULL) {
            st = model_buf_append_byte(out, '\t');
            if (st != MODEL_OK) return st;
          }
          break;
        case 'u': {
          uint32_t u1 = 0u;
          if (!aj_read_hex4(c, &u1)) return MODEL_FAULT_BAD_JSON;
          if (u1 >= 0xd800u && u1 <= 0xdbffu) {
            uint32_t u2 = 0u;
            if (c->len - c->pos < 6u || c->s[c->pos] != '\\' || c->s[c->pos + 1u] != 'u')
              return MODEL_FAULT_BAD_JSON;
            c->pos += 2u;
            if (!aj_read_hex4(c, &u2) || u2 < 0xdc00u || u2 > 0xdfffu)
              return MODEL_FAULT_BAD_JSON;
            u1 = 0x10000u + (((u1 - 0xd800u) << 10u) | (u2 - 0xdc00u));
          } else if (u1 >= 0xdc00u && u1 <= 0xdfffu) {
            return MODEL_FAULT_BAD_JSON;
          }
          if (out != NULL) {
            st = aj_emit_utf8(out, u1);
            if (st != MODEL_OK) return st;
          }
          break;
        }
        default:
          return MODEL_FAULT_BAD_JSON;
      }
    } else if (out != NULL) {
      st = model_buf_append_byte(out, ch);
      if (st != MODEL_OK) return st;
    }
  }
  return MODEL_FAULT_BAD_JSON;
}

static ModelFault aj_skip_number(AJsonCur *c) {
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

static ModelFault aj_skip_value(AJsonCur *c);

static ModelFault aj_skip_array(AJsonCur *c) {
  ModelFault st;
  if (c->depth >= APPLY_JSON_DEPTH_MAX) return MODEL_FAULT_BAD_JSON;
  c->depth++;
  c->pos++;
  aj_skip_ws(c);
  if (c->pos < c->len && c->s[c->pos] == ']') {
    c->pos++;
    c->depth--;
    return MODEL_OK;
  }
  while (c->pos < c->len) {
    st = aj_skip_value(c);
    if (st != MODEL_OK) {
      c->depth--;
      return st;
    }
    aj_skip_ws(c);
    if (c->pos < c->len && c->s[c->pos] == ',') {
      c->pos++;
      aj_skip_ws(c);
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

static ModelFault aj_skip_object(AJsonCur *c) {
  ModelFault st;
  if (c->depth >= APPLY_JSON_DEPTH_MAX) return MODEL_FAULT_BAD_JSON;
  c->depth++;
  c->pos++;
  aj_skip_ws(c);
  if (c->pos < c->len && c->s[c->pos] == '}') {
    c->pos++;
    c->depth--;
    return MODEL_OK;
  }
  while (c->pos < c->len) {
    st = aj_parse_string(c, NULL, NULL, NULL);
    if (st != MODEL_OK) {
      c->depth--;
      return st;
    }
    aj_skip_ws(c);
    if (c->pos >= c->len || c->s[c->pos] != ':') {
      c->depth--;
      return MODEL_FAULT_BAD_JSON;
    }
    c->pos++;
    aj_skip_ws(c);
    st = aj_skip_value(c);
    if (st != MODEL_OK) {
      c->depth--;
      return st;
    }
    aj_skip_ws(c);
    if (c->pos < c->len && c->s[c->pos] == ',') {
      c->pos++;
      aj_skip_ws(c);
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

static ModelFault aj_skip_value(AJsonCur *c) {
  aj_skip_ws(c);
  if (c->pos >= c->len) return MODEL_FAULT_BAD_JSON;
  switch (c->s[c->pos]) {
    case '"': return aj_parse_string(c, NULL, NULL, NULL);
    case '[': return aj_skip_array(c);
    case '{': return aj_skip_object(c);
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
      return aj_skip_number(c);
  }
}

ModelFault apply_parse_response_json(const unsigned char *json, size_t len,
                                     ModelBuf *out_buf) {
  AJsonCur c;
  int found = 0;
  int closed = 0;
  ModelFault st;
  if (json == NULL || out_buf == NULL) return MODEL_FAULT_IO;
  memset(&c, 0, sizeof c);
  c.s = json;
  c.len = len;
  aj_skip_ws(&c);
  if (c.pos >= c.len || c.s[c.pos] != '{') return MODEL_FAULT_BAD_JSON;
  c.pos++;
  aj_skip_ws(&c);
  if (c.pos < c.len && c.s[c.pos] == '}') return MODEL_FAULT_BAD_JSON;

  while (c.pos < c.len) {
    int is_resp = 0;
    st = aj_parse_string(&c, NULL, "response", &is_resp);
    if (st != MODEL_OK) return st;
    aj_skip_ws(&c);
    if (c.pos >= c.len || c.s[c.pos] != ':') return MODEL_FAULT_BAD_JSON;
    c.pos++;
    aj_skip_ws(&c);
    if (is_resp && !found) {
      st = aj_parse_string(&c, out_buf, NULL, NULL);
      if (st != MODEL_OK) return st;
      found = 1;
    } else {
      st = aj_skip_value(&c);
      if (st != MODEL_OK) return st;
    }
    aj_skip_ws(&c);
    if (c.pos < c.len && c.s[c.pos] == ',') {
      c.pos++;
      aj_skip_ws(&c);
      continue;
    }
    if (c.pos < c.len && c.s[c.pos] == '}') {
      c.pos++;
      closed = 1;
      break;
    }
    return MODEL_FAULT_BAD_JSON;
  }

  aj_skip_ws(&c);
  if (c.pos != c.len || !closed || !found) return MODEL_FAULT_BAD_JSON;
  return MODEL_OK;
}

/* ---- Tag extraction and L2 boundary check ---- */

static const char *find_lit(const char *hay, size_t hay_len, const char *needle) {
  size_t nlen = strlen(needle);
  size_t i;
  if (nlen == 0u || hay_len < nlen) return NULL;
  for (i = 0u; i <= hay_len - nlen; i++) {
    if (memcmp(hay + i, needle, nlen) == 0) return hay + i;
  }
  return NULL;
}

ModelFault apply_extract_tags(const char *resp, size_t len,
                              const char **slice_out, size_t *slice_len_out) {
  size_t open_len = sizeof APPLY_OPEN_TAG - 1u;
  const char *open_p;
  const char *body_start;
  size_t rem;
  const char *close_p;
  if (slice_out != NULL) *slice_out = NULL;
  if (slice_len_out != NULL) *slice_len_out = 0u;
  if (resp == NULL) return MODEL_FAULT_BAD_TAGS;
  open_p = find_lit(resp, len, APPLY_OPEN_TAG);
  if (open_p == NULL) return MODEL_FAULT_BAD_TAGS;
  body_start = open_p + open_len;
  rem = len - (size_t)(body_start - resp);
  close_p = find_lit(body_start, rem, APPLY_CLOSE_TAG);
  if (close_p == NULL) return MODEL_FAULT_BAD_TAGS;
  if (slice_out != NULL) *slice_out = body_start;
  if (slice_len_out != NULL) *slice_len_out = (size_t)(close_p - body_start);
  return MODEL_OK;
}

static void clamp_phi(const ApplyInput *in, size_t *pref_len,
                      size_t *suff_start, size_t *suff_len) {
  size_t p = in->phi_off <= in->orig_len ? in->phi_off : in->orig_len;
  size_t rem = in->orig_len - p;
  size_t plen = in->phi_len <= rem ? in->phi_len : rem;
  *pref_len = p;
  *suff_start = p + plen;
  *suff_len = in->orig_len - (p + plen);
}

ApplyCheck apply_check_l2(const ApplyInput *in, const char *cand, size_t cand_len) {
  size_t pref_len = 0u;
  size_t suff_start = 0u;
  size_t suff_len = 0u;
  size_t mid_len;
  if (in == NULL || (cand_len > 0u && cand == NULL))
    return APPLY_CHECK_OFF_PHI;
  clamp_phi(in, &pref_len, &suff_start, &suff_len);
  /* Equation 2 (off phi = original): prefix and suffix must match orig exactly. */
  if (cand_len < pref_len || cand_len - pref_len < suff_len)
    return APPLY_CHECK_OFF_PHI;
  if (pref_len > 0u && memcmp(cand, in->orig, pref_len) != 0)
    return APPLY_CHECK_OFF_PHI;
  if (suff_len > 0u && memcmp(cand + (cand_len - suff_len), in->orig + suff_start, suff_len) != 0)
    return APPLY_CHECK_OFF_PHI;
  /* Equation 1 (on phi = snippet): middle slice must equal snippet exactly. */
  mid_len = cand_len - pref_len - suff_len;
  if (mid_len != in->snippet_len)
    return APPLY_CHECK_ON_PHI;
  if (mid_len > 0u && memcmp(cand + pref_len, in->snippet, mid_len) != 0)
    return APPLY_CHECK_ON_PHI;
  return APPLY_CHECK_OK;
}

static int build_splice(const ApplyInput *in, ApplyResult *out) {
  size_t pref_len = 0u;
  size_t suff_start = 0u;
  size_t suff_len = 0u;
  size_t total;
  char *buf;
  clamp_phi(in, &pref_len, &suff_start, &suff_len);
  if (in->snippet_len > SIZE_MAX - pref_len - 1u
      || suff_len > SIZE_MAX - pref_len - in->snippet_len - 1u)
    return 0;
  total = pref_len + in->snippet_len + suff_len;
  buf = malloc(total + 1u);
  if (buf == NULL) return 0;
  if (pref_len > 0u) memcpy(buf, in->orig, pref_len);
  if (in->snippet_len > 0u) memcpy(buf + pref_len, in->snippet, in->snippet_len);
  if (suff_len > 0u) memcpy(buf + pref_len + in->snippet_len, in->orig + suff_start, suff_len);
  buf[total] = '\0';
  out->code = buf;
  out->code_len = total;
  return 1;
}

int apply_splice(const ApplyInput *in, ApplyResult *out) {
  if (out == NULL || in == NULL) return 0;
  memset(out, 0, sizeof *out);
  out->source = APPLY_SRC_SPLICE;
  out->check = APPLY_CHECK_OK;
  out->fault = MODEL_OK;
  if (!build_splice(in, out)) {
    out->fault = MODEL_FAULT_IO;
    return 0;
  }
  out->check = apply_check_l2(in, out->code, out->code_len);
  return 1;
}

int model_apply(const NetOps *ops, const ApplyConfig *cfg,
                const ApplyInput *in, ApplyResult *out) {
  ModelBuf prompt;
  ModelBuf req_body;
  ModelBuf resp_text;
  HttpPostReq req;
  HttpResponse resp;
  const char *model_id;
  const char *cand = NULL;
  size_t cand_len = 0u;
  ModelFault st;
  ApplyCheck chk;

  if (out == NULL || in == NULL) return 0;
  memset(out, 0, sizeof *out);
  out->source = APPLY_SRC_SPLICE;
  out->check = APPLY_CHECK_TRANSPORT;

  if (cfg == NULL || cfg->host == NULL || cfg->port == 0u || cfg->tpl == NULL) {
    out->fault = MODEL_FAULT_IO;
    return build_splice(in, out);
  }
  model_id = cfg->model_id != NULL && cfg->model_id[0] != '\0'
      ? cfg->model_id : MODEL_DEFAULT_APPLY_ID;

  model_buf_init(&prompt, APPLY_PROMPT_LIMIT);
  st = model_template_render(cfg->tpl,
                             "{{code}}", in->orig != NULL ? in->orig : "", in->orig_len,
                             "{{update}}", in->snippet != NULL ? in->snippet : "", in->snippet_len,
                             &prompt);
  if (st != MODEL_OK) {
    model_buf_free(&prompt);
    out->fault = st;
    return build_splice(in, out);
  }

  model_buf_init(&req_body, APPLY_REQ_LIMIT);
  st = model_buf_append_cstr(&req_body, "{\"model\":");
  if (st == MODEL_OK) st = model_buf_append_json_str(&req_body, model_id, strlen(model_id));
  if (st == MODEL_OK) st = model_buf_append_cstr(&req_body, ",\"prompt\":");
  if (st == MODEL_OK) st = model_buf_append_json_str(&req_body, (const char *)prompt.data, prompt.len);
  if (st == MODEL_OK) st = model_buf_append_cstr(&req_body, ",\"raw\":true,\"stream\":false,\"options\":{\"temperature\":0}}");
  model_buf_free(&prompt);
  if (st != MODEL_OK) {
    model_buf_free(&req_body);
    out->fault = st;
    return build_splice(in, out);
  }

  req.host = cfg->host;
  req.port = cfg->port;
  req.path = "/api/generate";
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
    return build_splice(in, out);
  }

  model_buf_init(&resp_text, cfg->resp_cap != 0u ? cfg->resp_cap : MODEL_RESP_CAP_DEFAULT);
  st = apply_parse_response_json(resp.body, resp.body_len, &resp_text);
  http_response_free(&resp);
  if (st != MODEL_OK) {
    model_buf_free(&resp_text);
    out->fault = st;
    return build_splice(in, out);
  }

  st = apply_extract_tags((const char *)resp_text.data, resp_text.len, &cand, &cand_len);
  if (st != MODEL_OK) {
    model_buf_free(&resp_text);
    out->fault = st;
    return build_splice(in, out);
  }

  chk = apply_check_l2(in, cand, cand_len);
  if (chk == APPLY_CHECK_OK) {
    char *copy = malloc(cand_len + 1u);
    if (copy != NULL) {
      if (cand_len > 0u) memcpy(copy, cand, cand_len);
      copy[cand_len] = '\0';
      model_buf_free(&resp_text);
      out->source = APPLY_SRC_MODEL;
      out->check = APPLY_CHECK_OK;
      out->fault = MODEL_OK;
      out->code = copy;
      out->code_len = cand_len;
      return 1;
    }
    model_buf_free(&resp_text);
    out->fault = MODEL_FAULT_IO;
    return build_splice(in, out);
  }

  model_buf_free(&resp_text);
  out->source = APPLY_SRC_SPLICE;
  out->check = chk;
  out->fault = MODEL_OK;
  return build_splice(in, out);
}
