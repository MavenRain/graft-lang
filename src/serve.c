/* The HTTP/1.1 + x402 v2 front end of `langc serve` (S12 U1c, Q-S12-1 to
   Q-S12-4). See serve.h.
   Fail-closed check order: request line (414, 400, 505, 405), header lines
   (431, 400), path/query (404, 400), method of path (405), body framing (400,
   413, 400), then route handler.
   For /v1/verify-txn without --db, returns 503 before any 402 or payment.
   Paid routes emit an x402 v2 402 challenge (PAYMENT-REQUIRED base64 header +
   identical JSON body), refuse x402 v1 X-PAYMENT, run local PAYMENT-SIGNATURE
   pre-checks, validate the request body, and when a facilitator transport is
   present run /verify, the route backend, and /settle in that order. */
#include "serve.h"

#include <stdlib.h>
#include <string.h>

#include "assets.h"
#include "base/sha256.h"
#include "base64.h"
#include "check_json.h"
#include "checker_hash.h"
#include "db/txn.h"
#include "fmt.h"
#include "front/check.h"
#include "front/front.h"
#include "front/lower.h"
#include "jsonin.h"
#include "riscv.h"
#include "rvexec.h"

#define SERVE_ARENA_LIMIT_BYTES ((size_t)256 << 20)
#define SERVE_TOOL_ARENA_BYTES ((size_t)256 << 20)
#define SERVE_RESP_ARENA_BYTES ((size_t)32 << 20)

typedef enum {
  ROUTE_FREE_LLMS,
  ROUTE_FREE_OPENAPI,
  ROUTE_FREE_DONATE,
  ROUTE_FREE_SERVER,
  ROUTE_PAID_VERIFY_TXN,
  ROUTE_PAID_CHECK_LAWS,
  ROUTE_PAID_REPLAY_APPLY
} RouteId;

typedef struct {
  RouteId id;
  const char *path;
  int paid;                   /* 1: paid POST route. 0: free GET route. */
  const char *type;           /* media type of a free route */
  const unsigned char *bytes; /* free route embedded bytes (assets.h) */
  const size_t *len;
  const char *desc;           /* ResourceInfo.description for paid routes */
} Route;

static const Route ROUTES[] = {
  {ROUTE_FREE_LLMS, "/llms.txt", 0, "text/plain; charset=utf-8",
   asset_llms, &asset_llms_len, NULL},
  {ROUTE_FREE_OPENAPI, "/openapi.yaml", 0, "application/yaml",
   asset_openapi, &asset_openapi_len, NULL},
  {ROUTE_FREE_DONATE, "/.well-known/ai-donate.json", 0, "application/json",
   asset_donate, &asset_donate_len, NULL},
  {ROUTE_FREE_SERVER, "/server.json", 0, "application/json",
   asset_server, &asset_server_len, NULL},
  {ROUTE_PAID_VERIFY_TXN, "/v1/verify-txn", 1, NULL, NULL, NULL,
   "Verify a graft-lang rewrite transaction (dry run)"},
  {ROUTE_PAID_CHECK_LAWS, "/v1/check-laws", 1, NULL, NULL, NULL,
   "Check a graft-lang program and its boundary laws"},
  {ROUTE_PAID_REPLAY_APPLY, "/v1/replay-apply", 1, NULL, NULL, NULL,
   "Re-execute a graft-lang RISC-V guest and return results and ELF SHA-256"},
};

typedef enum { LINE_OK, LINE_LONG, LINE_EOF, LINE_BAD } LineStatus;

typedef struct {
  FILE *file;
  const char *buf;
  size_t len;
  size_t pos;
} ReqReader;

typedef struct {
  int has_length;
  unsigned long long length;
  int has_payment_sig;
  size_t payment_sig_len;
  char payment_sig[SERVE_HEADER_MAX_BYTES + 1u];
  int has_x_payment;
  int has_kit_query;
  int kit_query;
  const Route *route;
  const char *allow;
  const char *why;
} Head;

typedef struct {
  const char *route; /* canonical matched route path, or "-" */
  int settled;       /* 1 after /settle returned success:true */
} ServeTrace;

static int rr_getc(ReqReader *r) {
  if (r->file != NULL) return fgetc(r->file);
  if (r->pos >= r->len) return EOF;
  return (unsigned char)r->buf[r->pos++];
}

static int rr_read_exact(ReqReader *r, char *dst, size_t n) {
  if (n == 0u) return 1;
  if (r->file != NULL) return fread(dst, 1u, n, r->file) == n;
  if (n > r->len - r->pos) return 0;
  memcpy(dst, r->buf + r->pos, n);
  r->pos += n;
  return 1;
}

static const Route *find_route_exact(const char *path, size_t plen) {
  size_t i;
  for (i = 0u; i < sizeof ROUTES / sizeof ROUTES[0]; i++) {
    size_t rlen = strlen(ROUTES[i].path);
    if (rlen == plen && memcmp(ROUTES[i].path, path, plen) == 0) return &ROUTES[i];
  }
  return NULL;
}

static const char *reason_of(int code) {
  switch (code) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 402: return "Payment Required";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 413: return "Content Too Large";
    case 414: return "URI Too Long";
    case 422: return "Unprocessable Content";
    case 431: return "Request Header Fields Too Large";
    case 503: return "Service Unavailable";
    case 505: return "HTTP Version Not Supported";
    default: return "Internal Server Error";
  }
}

/* Writes one HTTP/1.1 response into OUT. Every response has Content-Length
   and Connection: close. */
static int respond(FmtBuf *out, int code, const char *type, const char *hdr_name,
                   const char *hdr_val, const char *body, size_t len) {
  char head_buf[256];
  int n = snprintf(head_buf, sizeof head_buf,
                   "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\nConnection: close\r\n",
                   code, reason_of(code), type, (unsigned long)len);
  if (n <= 0 || (size_t)n >= sizeof head_buf) return 0;
  fmt_buf_put(out, head_buf, (size_t)n);
  if (hdr_name != NULL && hdr_val != NULL) {
    fmt_buf_puts(out, hdr_name);
    fmt_buf_puts(out, ": ");
    fmt_buf_puts(out, hdr_val);
    fmt_buf_puts(out, "\r\n");
  }
  fmt_buf_puts(out, "\r\n");
  if (len > 0u) fmt_buf_put(out, body, len);
  return !out->failed;
}

/* Writes a JSON error refusal. WHY is plain ASCII text. */
static int refuse(FmtBuf *out, int code, const char *allow, const char *why) {
  char body[256];
  int n = snprintf(body, sizeof body, "{\"error\":\"%s\"}\n", why);
  if (n <= 0 || (size_t)n >= sizeof body) return 0;
  return respond(out, code, "application/json", allow != NULL ? "Allow" : NULL, allow, body, (size_t)n);
}

/* Reads one line ending with CR LF into BUF (room for CAP + 2 bytes).
   A bare LF is rejected. */
static LineStatus read_line(ReqReader *in, char *buf, size_t cap, size_t *len) {
  size_t n = 0u;
  int c = rr_getc(in);
  while (c != EOF && c != '\n') {
    if (n > cap) return LINE_LONG;
    buf[n++] = (char)c;
    c = rr_getc(in);
  }
  if (c == EOF) return LINE_EOF;
  if (n == 0u || buf[n - 1u] != '\r') return LINE_BAD;
  buf[n - 1u] = '\0';
  *len = n - 1u;
  return LINE_OK;
}

static int bytes_ok(const char *s, size_t len, int tab_ok) {
  size_t i;
  for (i = 0u; i < len; i++) {
    int plain = s[i] >= 0x20 && s[i] <= 0x7e;
    if (!plain && !(tab_ok && s[i] == '\t')) return 0;
  }
  return 1;
}

static int split_request_line(char *line, size_t len, char **method, char **target, char **version) {
  char *end = line + len;
  char *sp1 = memchr(line, ' ', len);
  char *sp2 = sp1 == NULL ? NULL : memchr(sp1 + 1, ' ', (size_t)(end - (sp1 + 1)));
  if (sp2 == NULL || memchr(sp2 + 1, ' ', (size_t)(end - (sp2 + 1))) != NULL) return 0;
  *sp1 = '\0';
  *sp2 = '\0';
  *method = line;
  *target = sp1 + 1;
  *version = sp2 + 1;
  return **method != '\0' && **target == '/' && **version != '\0';
}

static int is_token(const char *name, size_t len) {
  size_t i;
  for (i = 0u; i < len; i++) {
    if (name[i] <= 0x20 || name[i] > 0x7e || strchr("\"(),/:;<=>?@[\\]{}", name[i]) != NULL) return 0;
  }
  return len > 0u;
}

static int name_is(const char *name, size_t len, const char *want) {
  size_t i;
  if (strlen(want) != len) return 0;
  for (i = 0u; i < len; i++) {
    char c = name[i];
    if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    if (c != want[i]) return 0;
  }
  return 1;
}

static int parse_length(const char *text, unsigned long long *out) {
  unsigned long long value = 0u;
  size_t digits = 0u;
  for (; *text >= '0' && *text <= '9'; text++) {
    if (++digits > 18u) return 0;
    value = value * 10u + (unsigned long long)(*text - '0');
  }
  *out = value;
  return digits > 0u && *text == '\0';
}

static int take_header(char *line, size_t len, Head *head) {
  char *colon = memchr(line, ':', len);
  char *value = colon == NULL ? NULL : colon + 1;
  char *end = line + len;
  size_t name_len = colon == NULL ? 0u : (size_t)(colon - line);
  head->why = "a header line is not legal";
  if (colon == NULL || !bytes_ok(line, len, 1) || !is_token(line, name_len)) return 400;
  while (value < end && (*value == ' ' || *value == '\t')) value++;
  while (end > value && (end[-1] == ' ' || end[-1] == '\t')) end--;
  *end = '\0';
  head->why = "Transfer-Encoding is not served";
  if (name_is(line, name_len, "transfer-encoding")) return 400;
  if (name_is(line, name_len, "x-payment")) {
    head->has_x_payment = 1;
    return 0;
  }
  if (name_is(line, name_len, "payment-signature")) {
    size_t vlen = (size_t)(end - value);
    head->why = "PAYMENT-SIGNATURE must not repeat";
    if (head->has_payment_sig || vlen > SERVE_HEADER_MAX_BYTES) return 400;
    if (vlen > 0u) memcpy(head->payment_sig, value, vlen);
    head->payment_sig[vlen] = '\0';
    head->payment_sig_len = vlen;
    head->has_payment_sig = 1;
    return 0;
  }
  if (!name_is(line, name_len, "content-length")) return 0;
  head->why = "Content-Length is not one decimal number";
  if (head->has_length || !parse_length(value, &head->length)) return 400;
  head->has_length = 1;
  return 0;
}

static int read_head(ReqReader *in, Head *head) {
  char line[SERVE_HEADER_MAX_BYTES + 2u];
  size_t len = 0u;
  size_t count = 0u;
  int code = 0;
  LineStatus st = read_line(in, line, SERVE_HEADER_MAX_BYTES, &len);
  while (st == LINE_OK && len > 0u && code == 0) {
    count++;
    code = count > SERVE_HEADERS_MAX ? 431 : take_header(line, len, head);
    if (code == 0) st = read_line(in, line, SERVE_HEADER_MAX_BYTES, &len);
  }
  if (code != 0) return code;
  if (st == LINE_LONG) return 431;
  head->why = "the header block has no legal end";
  return st == LINE_OK ? 0 : 400;
}

/* ---- JSON helpers for x402 offers and pre-checks ---- */

static void write_json_value(FmtBuf *out, const JsonValue *v) {
  const JsonValue *c;
  switch (v->kind) {
    case JSON_NULL:
      fmt_buf_puts(out, "null");
      return;
    case JSON_FALSE:
      fmt_buf_puts(out, "false");
      return;
    case JSON_TRUE:
      fmt_buf_puts(out, "true");
      return;
    case JSON_NUMBER:
      fmt_buf_put(out, v->text, v->len);
      return;
    case JSON_STRING:
      check_json_string_n(out, v->text, v->len);
      return;
    case JSON_ARRAY:
      fmt_buf_puts(out, "[");
      for (c = v->first; c != NULL; c = c->next) {
        if (c != v->first) fmt_buf_puts(out, ",");
        write_json_value(out, c);
      }
      fmt_buf_puts(out, "]");
      return;
    case JSON_OBJECT:
      fmt_buf_puts(out, "{");
      for (c = v->first; c != NULL; c = c->next) {
        if (c != v->first) fmt_buf_puts(out, ",");
        check_json_string_n(out, c->key, c->key_len);
        fmt_buf_puts(out, ":");
        write_json_value(out, c);
      }
      fmt_buf_puts(out, "}");
      return;
  }
}

static void write_requirements_json(FmtBuf *out, const ServeConfig *cfg, const char *price) {
  fmt_buf_puts(out, "{\"scheme\":\"exact\",\"network\":");
  check_json_string(out, cfg->network);
  fmt_buf_puts(out, ",\"amount\":");
  check_json_string(out, price);
  fmt_buf_puts(out, ",\"asset\":");
  check_json_string(out, cfg->asset);
  fmt_buf_puts(out, ",\"payTo\":");
  check_json_string(out, cfg->pay_to);
  fmt_buf_puts(out, ",\"maxTimeoutSeconds\":");
  fmt_buf_u64(out, (uint64_t)SERVE_MAX_TIMEOUT_SECONDS);
  if (cfg->extra != NULL) {
    fmt_buf_puts(out, ",\"extra\":");
    write_json_value(out, cfg->extra);
  }
  fmt_buf_puts(out, "}");
}

static void write_challenge_json(FmtBuf *out, const Route *route, const ServeConfig *cfg,
                                 const char *price, const char *why) {
  fmt_buf_puts(out, "{\"x402Version\":2,\"error\":");
  check_json_string(out, why);
  fmt_buf_puts(out, ",\"resource\":{\"url\":");
  check_json_string(out, route->path);
  fmt_buf_puts(out, ",\"description\":");
  check_json_string(out, route->desc);
  fmt_buf_puts(out, ",\"mimeType\":\"application/json\"},\"accepts\":[");
  write_requirements_json(out, cfg, price);
  fmt_buf_puts(out, "]}");
}

static int respond_402(FmtBuf *out, Arena *arena, const Route *route, const ServeConfig *cfg,
                       const char *price, const char *why) {
  FmtBuf json;
  size_t b64_need;
  size_t b64_len = 0u;
  char *b64;
  fmt_buf_init(&json, arena);
  write_challenge_json(&json, route, cfg, price, why);
  if (json.failed || json.data == NULL || json.len == 0u) {
    return refuse(out, 500, NULL, "cannot build payment challenge");
  }
  b64_need = base64_encoded_len(json.len);
  b64 = b64_need == 0u ? NULL : arena_alloc(arena, b64_need + 1u);
  if (b64 == NULL ||
      !base64_encode((const unsigned char *)json.data, json.len, b64, b64_need + 1u, &b64_len)) {
    return refuse(out, 500, NULL, "cannot build payment challenge");
  }
  return respond(out, 402, "application/json", "PAYMENT-REQUIRED", b64, json.data, json.len);
}

static int json_str_eq(const JsonValue *v, const char *s) {
  size_t n;
  if (v == NULL || v->kind != JSON_STRING || s == NULL || jsonin_has_nul(v)) return 0;
  n = strlen(s);
  return v->len == n && (n == 0u || memcmp(v->text, s, n) == 0);
}

static int json_uint_eq(const JsonValue *v, unsigned int want) {
  char buf[16];
  int n = snprintf(buf, sizeof buf, "%u", want);
  return v != NULL && v->kind == JSON_NUMBER && n > 0 &&
         v->len == (size_t)n && memcmp(v->text, buf, (size_t)n) == 0;
}

static const JsonValue *json_member_bytes(const JsonValue *obj, const char *key, size_t key_len) {
  const JsonValue *m;
  for (m = obj->first; m != NULL; m = m->next) {
    if (m->key_len == key_len && (key_len == 0u || memcmp(m->key, key, key_len) == 0)) return m;
  }
  return NULL;
}

/* Deep equality for parsed JsonValue trees (object key order independent). */
static int json_val_eq(const JsonValue *a, const JsonValue *b) {
  const JsonValue *ca;
  const JsonValue *cb;
  if (a == NULL || b == NULL || a->kind != b->kind) return 0;
  switch (a->kind) {
    case JSON_NULL:
    case JSON_FALSE:
    case JSON_TRUE:
      return 1;
    case JSON_NUMBER:
      return a->len == b->len && memcmp(a->text, b->text, a->len) == 0;
    case JSON_STRING:
      return a->len == b->len && (a->len == 0u || memcmp(a->text, b->text, a->len) == 0);
    case JSON_ARRAY:
      if (a->count != b->count) return 0;
      for (ca = a->first, cb = b->first; ca != NULL; ca = ca->next, cb = cb->next) {
        if (!json_val_eq(ca, cb)) return 0;
      }
      return 1;
    case JSON_OBJECT:
      if (a->count != b->count) return 0;
      for (ca = a->first; ca != NULL; ca = ca->next) {
        cb = json_member_bytes(b, ca->key, ca->key_len);
        if (cb == NULL || !json_val_eq(ca, cb)) return 0;
      }
      return 1;
  }
  return 0;
}

static int accepted_matches(const JsonValue *accepted, const ServeConfig *cfg, const char *price) {
  uint32_t want_count = cfg->extra != NULL ? 7u : 6u;
  if (accepted == NULL || accepted->kind != JSON_OBJECT || accepted->count != want_count) return 0;
  if (!json_str_eq(jsonin_get(accepted, "scheme"), "exact")) return 0;
  if (!json_str_eq(jsonin_get(accepted, "network"), cfg->network)) return 0;
  if (!json_str_eq(jsonin_get(accepted, "amount"), price)) return 0;
  if (!json_str_eq(jsonin_get(accepted, "asset"), cfg->asset)) return 0;
  if (!json_str_eq(jsonin_get(accepted, "payTo"), cfg->pay_to)) return 0;
  if (!json_uint_eq(jsonin_get(accepted, "maxTimeoutSeconds"), SERVE_MAX_TIMEOUT_SECONDS)) return 0;
  if (cfg->extra != NULL && !json_val_eq(jsonin_get(accepted, "extra"), cfg->extra)) return 0;
  return 1;
}

/* Local pre-checks on PAYMENT-SIGNATURE and X-PAYMENT (Q-S12-1 (a)).
   Returns NULL on pass, or a fixed ASCII refusal message. */
static const char *check_payment_sig(Arena *arena, const Head *head, const ServeConfig *cfg,
                                     const char *price, const char **out_json, size_t *out_len,
                                     int *oom) {
  size_t dec_cap;
  size_t dec_len = 0u;
  unsigned char *dec_buf;
  const JsonValue *root = NULL;
  const JsonValue *payload;
  JsonStatus st;
  *oom = 0;
  *out_json = NULL;
  *out_len = 0u;
  if (head->has_x_payment) {
    return "x402 v1 X-PAYMENT is not supported; send PAYMENT-SIGNATURE with x402Version 2";
  }
  if (!head->has_payment_sig) return "PAYMENT-SIGNATURE header is required";
  if (head->payment_sig_len == 0u) return "PAYMENT-SIGNATURE is not valid base64";
  dec_cap = base64_decoded_max(head->payment_sig_len);
  dec_buf = arena_alloc(arena, dec_cap + 1u);
  if (dec_buf == NULL) {
    *oom = 1;
    return "no memory for payment header";
  }
  if (!base64_decode(head->payment_sig, head->payment_sig_len, dec_buf, dec_cap, &dec_len)) {
    return "PAYMENT-SIGNATURE is not valid base64";
  }
  dec_buf[dec_len] = '\0';
  st = jsonin_parse(arena, (const char *)dec_buf, dec_len, &root);
  if (st == JSONIN_OOM) {
    *oom = 1;
    return "no memory for payment header";
  }
  if (st != JSONIN_OK || root == NULL || root->kind != JSON_OBJECT) {
    return "PAYMENT-SIGNATURE is not a legal JSON object";
  }
  if (!json_uint_eq(jsonin_get(root, "x402Version"), 2u)) {
    return "PAYMENT-SIGNATURE x402Version must be 2";
  }
  if (!accepted_matches(jsonin_get(root, "accepted"), cfg, price)) {
    return "PAYMENT-SIGNATURE accepted does not match offer";
  }
  payload = jsonin_get(root, "payload");
  if (payload == NULL || payload->kind != JSON_OBJECT) {
    return "PAYMENT-SIGNATURE payload must be a JSON object";
  }
  *out_json = (const char *)dec_buf;
  *out_len = dec_len;
  return NULL;
}

int serve_check_offers(const ServeConfig *cfg, Diag *diag) {
  static const char SIGNATURE_HEADER[] = "PAYMENT-SIGNATURE:";
  static const char PAYLOAD_FRAME[] = "{\"x402Version\":2,\"accepted\":,\"payload\":{}}";
  Arena scratch;
  size_t i;
  arena_init(&scratch, (size_t)256u * 1024u);
  for (i = 0u; i < sizeof ROUTES / sizeof ROUTES[0]; i++) {
    const Route *route = &ROUTES[i];
    FmtBuf reqs;
    size_t encoded_len;
    if (!route->paid) continue;
    fmt_buf_init(&reqs, &scratch);
    write_requirements_json(&reqs, cfg, serve_config_price(cfg, route->path));
    if (reqs.failed || reqs.len == 0u) {
      arena_release(&scratch);
      return diag_fail(diag, "OOM", NULL, "cannot build payment requirements for %s", route->path);
    }
    encoded_len = base64_encoded_len(reqs.len + sizeof PAYLOAD_FRAME - 1u);
    if (encoded_len == 0u || encoded_len > SERVE_HEADER_MAX_BYTES - (sizeof SIGNATURE_HEADER - 1u)) {
      arena_release(&scratch);
      return diag_fail(diag, "USAGE", NULL, "payment offer for %s does not fit in PAYMENT-SIGNATURE",
                       route->path);
    }
  }
  arena_release(&scratch);
  return 1;
}

/* ---- C99 tmpfile() capture helper ---- */

static int read_tmpfile_capped(FILE *f, size_t max_bytes, unsigned char **out_buf, size_t *out_len) {
  size_t cap = 4096u;
  size_t len = 0u;
  unsigned char *buf;
  size_t got;
  *out_buf = NULL;
  *out_len = 0u;
  rewind(f);
  buf = malloc(cap + 1u);
  if (buf == NULL) return 0;
  while ((got = fread(buf + len, 1u, cap - len, f)) > 0u) {
    len += got;
    if (len > max_bytes) {
      free(buf);
      return 0;
    }
    if (len == cap) {
      size_t next_cap = cap <= max_bytes / 2u ? cap * 2u : max_bytes + 1u;
      unsigned char *next = realloc(buf, next_cap + 1u);
      if (next == NULL) {
        free(buf);
        return 0;
      }
      buf = next;
      cap = next_cap;
    }
  }
  if (ferror(f)) {
    free(buf);
    return 0;
  }
  buf[len] = '\0';
  *out_buf = buf;
  *out_len = len;
  return 1;
}

/* ---- Route validation & backends (Q-S12-2 (a)) ---- */

static int obj_only_keys(const JsonValue *obj, const char *k1, const char *k2, const char *k3) {
  const JsonValue *m;
  for (m = obj->first; m != NULL; m = m->next) {
    int ok = 0;
    if (k1 != NULL && m->key_len == strlen(k1) && memcmp(m->key, k1, m->key_len) == 0) ok = 1;
    if (k2 != NULL && m->key_len == strlen(k2) && memcmp(m->key, k2, m->key_len) == 0) ok = 1;
    if (k3 != NULL && m->key_len == strlen(k3) && memcmp(m->key, k3, m->key_len) == 0) ok = 1;
    if (!ok) return 0;
  }
  return 1;
}

static int parse_kit_field(const JsonValue *obj, CheckMode def_mode, CheckMode *out_mode) {
  const JsonValue *kit = jsonin_get(obj, "kit");
  *out_mode = def_mode;
  if (kit == NULL) return 1;
  if (kit->kind == JSON_TRUE) {
    *out_mode = CHECK_KIT;
    return 1;
  }
  if (kit->kind == JSON_FALSE) {
    *out_mode = CHECK_GUEST;
    return 1;
  }
  return 0;
}

static int validate_check_laws(const JsonValue *obj, CheckMode def_mode,
                               const JsonValue **src_out, CheckMode *mode_out,
                               int *http_code, const char **why) {
  const JsonValue *src;
  if (!obj_only_keys(obj, "source", "kit", NULL)) {
    *http_code = 400;
    *why = "unknown key in check-laws request";
    return 0;
  }
  src = jsonin_get(obj, "source");
  if (src == NULL || src->kind != JSON_STRING || jsonin_has_nul(src)) {
    *http_code = 400;
    *why = "source must be a UTF-8 string";
    return 0;
  }
  if (src->len > SERVE_SOURCE_MAX_BYTES) {
    *http_code = 413;
    *why = "source exceeds 1048576 bytes";
    return 0;
  }
  if (!parse_kit_field(obj, def_mode, mode_out)) {
    *http_code = 400;
    *why = "kit must be a boolean";
    return 0;
  }
  *src_out = src;
  return 1;
}

static int validate_replay_apply(const JsonValue *obj, CheckMode def_mode,
                                 const JsonValue **src_out, const JsonValue **calls_out,
                                 CheckMode *mode_out, int *http_code, const char **why) {
  const JsonValue *src;
  const JsonValue *calls;
  const JsonValue *item;
  if (!obj_only_keys(obj, "source", "kit", "calls")) {
    *http_code = 400;
    *why = "unknown key in replay-apply request";
    return 0;
  }
  src = jsonin_get(obj, "source");
  if (src == NULL || src->kind != JSON_STRING || jsonin_has_nul(src)) {
    *http_code = 400;
    *why = "source must be a UTF-8 string";
    return 0;
  }
  if (src->len > SERVE_SOURCE_MAX_BYTES) {
    *http_code = 413;
    *why = "source exceeds 1048576 bytes";
    return 0;
  }
  if (!parse_kit_field(obj, def_mode, mode_out)) {
    *http_code = 400;
    *why = "kit must be a boolean";
    return 0;
  }
  calls = jsonin_get(obj, "calls");
  if (calls == NULL || calls->kind != JSON_ARRAY || calls->count == 0u ||
      calls->count > SERVE_REPLAY_CALLS_MAX) {
    *http_code = 400;
    *why = "calls must be an array of 1 to 256 call objects";
    return 0;
  }
  for (item = calls->first; item != NULL; item = item->next) {
    const JsonValue *entry;
    const JsonValue *args;
    const JsonValue *arg;
    if (item->kind != JSON_OBJECT || !obj_only_keys(item, "entry", "args", NULL)) {
      *http_code = 400;
      *why = "each call must be an object with entry and optional args";
      return 0;
    }
    entry = jsonin_get(item, "entry");
    if (entry == NULL || entry->kind != JSON_STRING || entry->len == 0u || jsonin_has_nul(entry)) {
      *http_code = 400;
      *why = "call entry must be a non-empty string";
      return 0;
    }
    args = jsonin_get(item, "args");
    if (args != NULL) {
      if (args->kind != JSON_ARRAY || args->count >= RV_HINT_WORDS_MAX) {
        *http_code = 400;
        *why = "call args must be an array of at most 256 decimal strings";
        return 0;
      }
      for (arg = args->first; arg != NULL; arg = arg->next) {
        uint64_t tmp_v = 0u;
        if (arg->kind != JSON_STRING || jsonin_has_nul(arg) ||
            !rvexec_parse_u64(arg->text, arg->len, &tmp_v)) {
          *http_code = 400;
          *why = "each call arg must be a decimal u64 string";
          return 0;
        }
      }
    }
  }
  *src_out = src;
  *calls_out = calls;
  return 1;
}

static void write_code_msg_json(FmtBuf *out, const char *code, const char *msg) {
  fmt_buf_puts(out, "{\"code\":");
  check_json_string(out, code != NULL && code[0] != '\0' ? code : "ERROR");
  fmt_buf_puts(out, ",\"message\":");
  check_json_string(out, msg != NULL ? msg : "");
  fmt_buf_puts(out, "}");
}

static void write_hex_lower(char *out, const unsigned char *bytes, size_t n) {
  static const char HEX[17] = "0123456789abcdef";
  size_t i;
  for (i = 0u; i < n; i++) {
    out[2u * i] = HEX[bytes[i] >> 4];
    out[2u * i + 1u] = HEX[bytes[i] & 0x0fu];
  }
  out[2u * n] = '\0';
}

typedef struct {
  int status;        /* 200, 400, 422, 500, 503 */
  const char *body;  /* allocated in result arena */
  size_t len;
} BackendOut;

static void run_verify_txn(Arena *res_arena, const ServeIo *io, const Head *head,
                           const char *raw_body, size_t raw_len, BackendOut *out) {
  Arena tool_arena;
  FILE *tmp;
  TxnApplyRequest req;
  unsigned char *cap_buf = NULL;
  size_t cap_len = 0u;
  char *copy;
  CheckMode mode = io != NULL ? io->default_mode : CHECK_GUEST;
  if (head->has_kit_query) mode = head->kit_query ? CHECK_KIT : CHECK_GUEST;
  tmp = tmpfile();
  if (tmp == NULL) {
    out->status = 500;
    out->body = "{\"error\":\"cannot open temporary capture file\"}\n";
    out->len = strlen(out->body);
    return;
  }
  memset(&req, 0, sizeof req);
  req.db_path = io->db_path;
  req.txn_path = "<serve>";
  req.txn_bytes = raw_body;
  req.txn_len = raw_len;
  req.mode = mode;
  req.checker_hash = CHECKER_HASH;
  req.dry_run = 1;
  arena_init(&tool_arena, SERVE_TOOL_ARENA_BYTES);
  (void)txn_apply_run(&req, &tool_arena, tmp);
  arena_release(&tool_arena);
  if (!read_tmpfile_capped(tmp, SERVE_BODY_MAX_BYTES, &cap_buf, &cap_len)) {
    fclose(tmp);
    out->status = 500;
    out->body = "{\"error\":\"cannot capture verify-txn output\"}\n";
    out->len = strlen(out->body);
    return;
  }
  fclose(tmp);
  if (cap_len > 0u && cap_buf[cap_len - 1u] == '\n') {
    cap_len--;
    cap_buf[cap_len] = '\0';
  }
  if (cap_len == 0u) {
    free(cap_buf);
    out->status = 500;
    out->body = "{\"error\":\"verify-txn produced empty output\"}\n";
    out->len = strlen(out->body);
    return;
  }
  copy = arena_strndup(res_arena, (const char *)cap_buf, cap_len);
  free(cap_buf);
  if (copy == NULL) {
    out->status = 500;
    out->body = "{\"error\":\"out of memory\"}\n";
    out->len = strlen(out->body);
    return;
  }
  if (strstr(copy, "\"constraint\":\"Busy\"") != NULL && strstr(copy, "\"kind\":\"db\"") != NULL) {
    out->status = 503;
  } else {
    out->status = 200;
  }
  out->body = copy;
  out->len = cap_len;
}

static void run_check_laws(Arena *res_arena, const JsonValue *src, CheckMode mode,
                           BackendOut *out) {
  Arena tool_arena;
  FmtBuf res;
  Diag diag;
  size_t rlen;
  char *copy;
  arena_init(&tool_arena, SERVE_TOOL_ARENA_BYTES);
  diag_init(&diag);
  (void)check_json_run(&tool_arena, mode, "<serve>", src->text, src->len, &res, &diag);
  if (res.failed || res.data == NULL) {
    arena_release(&tool_arena);
    out->status = 500;
    out->body = "{\"error\":\"out of memory\"}\n";
    out->len = strlen(out->body);
    return;
  }
  rlen = res.len;
  if (rlen > 0u && res.data[rlen - 1u] == '\n') rlen--;
  copy = arena_strndup(res_arena, res.data, rlen);
  arena_release(&tool_arena);
  if (copy == NULL) {
    out->status = 500;
    out->body = "{\"error\":\"out of memory\"}\n";
    out->len = strlen(out->body);
    return;
  }
  out->status = 200;
  out->body = copy;
  out->len = rlen;
}

static void run_replay_apply(Arena *res_arena, const JsonValue *src, const JsonValue *calls,
                             CheckMode mode, BackendOut *out) {
  Arena tool_arena;
  DeclList decls;
  Machine machine;
  IrProgram prog;
  Diag diag;
  FILE *elf_f = NULL;
  FILE *err_f = NULL;
  unsigned char *elf_buf = NULL;
  size_t elf_len = 0u;
  unsigned char digest[SHA256_DIGEST];
  char hex[65];
  RvImage im;
  RvError rverr;
  FmtBuf fb;
  const JsonValue *item;
  int first = 1;

  arena_init(&tool_arena, SERVE_TOOL_ARENA_BYTES);
  diag_init(&diag);
  memset(&prog, 0, sizeof prog);
  if (!front_load(&tool_arena, "<serve>", src->text, src->len, &decls, &diag) ||
      !check_program(&tool_arena, &decls, &machine, &diag, mode) ||
      !lower_program(&machine, &prog)) {
    fmt_buf_init(&fb, res_arena);
    write_code_msg_json(&fb, diag.set ? diag.code : "CHECK", diag.set ? diag.msg : "program refused");
    arena_release(&tool_arena);
    if (fb.failed) {
      out->status = 500;
      out->body = "{\"error\":\"out of memory\"}\n";
      out->len = strlen(out->body);
      return;
    }
    out->status = 422;
    out->body = fb.data;
    out->len = fb.len;
    return;
  }
  elf_f = tmpfile();
  err_f = tmpfile();
  if (elf_f == NULL || err_f == NULL) {
    if (elf_f != NULL) fclose(elf_f);
    if (err_f != NULL) fclose(err_f);
    arena_release(&tool_arena);
    out->status = 500;
    out->body = "{\"error\":\"cannot open temporary file for RISC-V build\"}\n";
    out->len = strlen(out->body);
    return;
  }
  if (!riscv_write(&prog, elf_f, err_f)) {
    unsigned char *ebuf = NULL;
    size_t elen = 0u;
    (void)read_tmpfile_capped(err_f, 4096u, &ebuf, &elen);
    fclose(elf_f);
    fclose(err_f);
    arena_release(&tool_arena);
    if (ebuf != NULL && elen > 0u && ebuf[elen - 1u] == '\n') ebuf[--elen] = '\0';
    fmt_buf_init(&fb, res_arena);
    write_code_msg_json(&fb, "RISCV", ebuf != NULL && elen > 0u ? (const char *)ebuf : "riscv build refused");
    free(ebuf);
    if (fb.failed) {
      out->status = 500;
      out->body = "{\"error\":\"out of memory\"}\n";
      out->len = strlen(out->body);
      return;
    }
    out->status = 422;
    out->body = fb.data;
    out->len = fb.len;
    return;
  }
  arena_release(&tool_arena);
  fclose(err_f);
  if (!read_tmpfile_capped(elf_f, RV_FILE_MAX, &elf_buf, &elf_len)) {
    fclose(elf_f);
    out->status = 500;
    out->body = "{\"error\":\"cannot capture RISC-V ELF bytes\"}\n";
    out->len = strlen(out->body);
    return;
  }
  fclose(elf_f);

  sha256(elf_buf, elf_len, digest);
  write_hex_lower(hex, digest, SHA256_DIGEST);

  rvexec_init(&im);
  rvexec_err_init(&rverr);
  if (!rvexec_adopt(&im, elf_buf, elf_len, &rverr) || !rvexec_parse(&im, &rverr) ||
      !rvexec_check_text(&im, &rverr) || !rvexec_load(&im, &rverr)) {
    fmt_buf_init(&fb, res_arena);
    write_code_msg_json(&fb, rverr.code, rverr.msg);
    rvexec_free(&im);
    if (fb.failed) {
      out->status = 500;
      out->body = "{\"error\":\"out of memory\"}\n";
      out->len = strlen(out->body);
      return;
    }
    out->status = 422;
    out->body = fb.data;
    out->len = fb.len;
    return;
  }

  for (item = calls->first; item != NULL; item = item->next) {
    const JsonValue *entry = jsonin_get(item, "entry");
    if (!rvexec_find_entry(&im, entry->text, entry->len, NULL)) {
      rvexec_free(&im);
      out->status = 400;
      out->body = "{\"error\":\"unknown entry in GRAFT note\"}\n";
      out->len = strlen(out->body);
      return;
    }
  }

  fmt_buf_init(&fb, res_arena);
  fmt_buf_puts(&fb, "{\"elfSha256\":");
  check_json_string(&fb, hex);
  fmt_buf_puts(&fb, ",\"words\":");
  fmt_buf_u64(&fb, im.filesz[0] / 4u);
  fmt_buf_puts(&fb, ",\"entries\":");
  fmt_buf_u64(&fb, (uint64_t)im.entry_count);
  fmt_buf_puts(&fb, ",\"results\":[");

  for (item = calls->first; item != NULL; item = item->next) {
    const JsonValue *entry = jsonin_get(item, "entry");
    const JsonValue *args = jsonin_get(item, "args");
    uint64_t arg_vals[RV_HINT_WORDS_MAX];
    size_t arg_count = 0u;
    RvResult rvres;
    char res_text[64];
    size_t rlen;
    if (args != NULL) {
      const JsonValue *arg;
      for (arg = args->first; arg != NULL; arg = arg->next) {
        (void)rvexec_parse_u64(arg->text, arg->len, &arg_vals[arg_count++]);
      }
    }
    rvexec_err_init(&rverr);
    if (!rvexec_call_entry(&im, entry->text, entry->len, arg_vals, arg_count, &rvres, &rverr)) {
      int is_usage = rverr.exit_code == 2;
      fmt_buf_init(&fb, res_arena);
      if (is_usage) {
        fmt_buf_puts(&fb, "{\"error\":");
        check_json_string(&fb, rverr.msg);
        fmt_buf_puts(&fb, "}\n");
      } else {
        write_code_msg_json(&fb, rverr.code, rverr.msg);
      }
      rvexec_free(&im);
      if (fb.failed) {
        out->status = 500;
        out->body = "{\"error\":\"out of memory\"}\n";
        out->len = strlen(out->body);
        return;
      }
      out->status = is_usage ? 400 : 422;
      out->body = fb.data;
      out->len = fb.len;
      return;
    }
    rlen = rvexec_format_result(&rvres, res_text, sizeof res_text);
    if (!first) fmt_buf_puts(&fb, ",");
    first = 0;
    fmt_buf_puts(&fb, "{\"entry\":");
    check_json_string_n(&fb, entry->text, entry->len);
    fmt_buf_puts(&fb, ",\"result\":");
    check_json_string_n(&fb, res_text, rlen);
    fmt_buf_puts(&fb, "}");
  }
  fmt_buf_puts(&fb, "]}");
  rvexec_free(&im);
  if (fb.failed) {
    out->status = 500;
    out->body = "{\"error\":\"out of memory\"}\n";
    out->len = strlen(out->body);
    return;
  }
  out->status = 200;
  out->body = fb.data;
  out->len = fb.len;
}

/* ---- x402 v2 verify -> backend -> settle flow ---- */

static int settle_reply_valid(const JsonValue *reply, int *succeeded) {
  const JsonValue *ok_v = jsonin_get(reply, "success");
  const JsonValue *tx_v = jsonin_get(reply, "transaction");
  const JsonValue *net_v = jsonin_get(reply, "network");
  if (ok_v == NULL || (ok_v->kind != JSON_TRUE && ok_v->kind != JSON_FALSE)) return 0;
  if (tx_v == NULL || tx_v->kind != JSON_STRING) return 0;
  if (net_v == NULL || net_v->kind != JSON_STRING) return 0;
  *succeeded = ok_v->kind == JSON_TRUE;
  return 1;
}

static int settle_and_respond(FmtBuf *out, Arena *arena, const Route *route, const ServeConfig *cfg,
                              const ServeIo *io, ServeTrace *trace, const char *price,
                              const char *sig_json, size_t sig_len, const char *reqs,
                              size_t reqs_len, const char *tool_json, size_t tool_len) {
  const JsonValue *reply = NULL;
  const char *fac_body = NULL;
  size_t fac_len = 0u;
  int succeeded = 0;
  size_t b64_need;
  size_t b64_len = 0u;
  char *b64;
  if (!serve_fac_post(arena, cfg, io, "/settle", sig_json, sig_len, reqs, reqs_len, &reply,
                      &fac_body, &fac_len)) {
    return respond_402(out, arena, route, cfg, price,
                       "payment settlement unavailable: no valid facilitator reply");
  }
  if (!settle_reply_valid(reply, &succeeded)) {
    return respond_402(out, arena, route, cfg, price, "payment settlement reply is malformed");
  }
  b64_need = base64_encoded_len(fac_len);
  b64 = (fac_len != 0u && b64_need == 0u) ? NULL : arena_alloc(arena, b64_need + 1u);
  if (b64 == NULL ||
      !base64_encode((const unsigned char *)fac_body, fac_len, b64, b64_need + 1u, &b64_len)) {
    return refuse(out, 500, NULL, "cannot encode settlement response");
  }
  if (!succeeded) {
    return respond(out, 402, "application/json", "PAYMENT-RESPONSE", b64, "{}", 2u);
  }
  if (trace != NULL) trace->settled = 1;
  return respond(out, 200, "application/json", "PAYMENT-RESPONSE", b64, tool_json, tool_len);
}

static int answer_paid(ReqReader *in, FmtBuf *out, Arena *arena, const Route *route,
                       const ServeConfig *cfg, const ServeIo *io, ServeTrace *trace,
                       const Head *head, char *body, size_t len) {
  const char *price;
  const char *sig_json = NULL;
  size_t sig_len = 0u;
  const char *why;
  int oom = 0;
  const JsonValue *body_obj = NULL;
  const JsonValue *src = NULL;
  const JsonValue *calls = NULL;
  CheckMode def_mode = io != NULL ? io->default_mode : CHECK_GUEST;
  CheckMode mode = def_mode;
  JsonStatus jst;
  FmtBuf reqs;
  const JsonValue *vreply = NULL;
  const char *vbody = NULL;
  size_t vlen = 0u;
  const JsonValue *valid;
  BackendOut bout;

  if (body == NULL) return refuse(out, 500, NULL, "no memory for the body");
  if (!rr_read_exact(in, body, len)) {
    return refuse(out, 400, NULL, "the body is shorter than Content-Length");
  }
  body[len] = '\0';

  /* /v1/verify-txn without --db fails closed with 503 before any 402 or payment. */
  if (route->id == ROUTE_PAID_VERIFY_TXN &&
      (io == NULL || io->db_path == NULL || io->db_path[0] == '\0')) {
    return refuse(out, 503, NULL, "verify-txn requires --db PATH");
  }

  price = serve_config_price(cfg, route->path);
  if (price == NULL) return refuse(out, 500, NULL, "no price for this route");

  why = check_payment_sig(arena, head, cfg, price, &sig_json, &sig_len, &oom);
  if (oom) return refuse(out, 500, NULL, why);
  if (why != NULL) return respond_402(out, arena, route, cfg, price, why);

  if (!cfg->has_facilitator) {
    return respond_402(out, arena, route, cfg, price,
                       "payment verification unavailable: no facilitator configured");
  }
  if (io == NULL || io->fac_ops == NULL) {
    return respond_402(out, arena, route, cfg, price,
                       "payment verification unavailable: this mode opens no facilitator connection");
  }

  jst = jsonin_parse(arena, body, len, &body_obj);
  if (jst == JSONIN_OOM) return refuse(out, 500, NULL, "no memory to parse request body");
  if (jst != JSONIN_OK || body_obj == NULL || body_obj->kind != JSON_OBJECT) {
    return refuse(out, 400, NULL, "request body is not a JSON object");
  }

  {
    int vcode = 400;
    const char *vwhy = "bad request";
    switch (route->id) {
      case ROUTE_PAID_VERIFY_TXN:
        break;
      case ROUTE_PAID_CHECK_LAWS:
        if (!validate_check_laws(body_obj, def_mode, &src, &mode, &vcode, &vwhy)) {
          return refuse(out, vcode, NULL, vwhy);
        }
        break;
      case ROUTE_PAID_REPLAY_APPLY:
        if (!validate_replay_apply(body_obj, def_mode, &src, &calls, &mode, &vcode, &vwhy)) {
          return refuse(out, vcode, NULL, vwhy);
        }
        break;
      case ROUTE_FREE_LLMS:
      case ROUTE_FREE_OPENAPI:
      case ROUTE_FREE_DONATE:
      case ROUTE_FREE_SERVER:
        return refuse(out, 500, NULL, "unexpected free route in paid handler");
    }
  }

  fmt_buf_init(&reqs, arena);
  write_requirements_json(&reqs, cfg, price);
  if (reqs.failed || reqs.len == 0u) {
    return refuse(out, 500, NULL, "cannot build payment requirements");
  }

  if (!serve_fac_post(arena, cfg, io, "/verify", sig_json, sig_len, reqs.data, reqs.len,
                      &vreply, &vbody, &vlen)) {
    return respond_402(out, arena, route, cfg, price,
                       "payment verification unavailable: no valid facilitator reply");
  }
  valid = jsonin_get(vreply, "isValid");
  if (valid == NULL || valid->kind != JSON_TRUE) {
    return respond_402(out, arena, route, cfg, price, "payment is not valid");
  }

  memset(&bout, 0, sizeof bout);
  switch (route->id) {
    case ROUTE_PAID_VERIFY_TXN:
      run_verify_txn(arena, io, head, body, len, &bout);
      break;
    case ROUTE_PAID_CHECK_LAWS:
      run_check_laws(arena, src, mode, &bout);
      break;
    case ROUTE_PAID_REPLAY_APPLY:
      run_replay_apply(arena, src, calls, mode, &bout);
      break;
    case ROUTE_FREE_LLMS:
    case ROUTE_FREE_OPENAPI:
    case ROUTE_FREE_DONATE:
    case ROUTE_FREE_SERVER:
      return refuse(out, 500, NULL, "unexpected free route in paid handler");
  }

  if (bout.status != 200) {
    return respond(out, bout.status, "application/json", NULL, NULL, bout.body, bout.len);
  }
  return settle_and_respond(out, arena, route, cfg, io, trace, price, sig_json, sig_len,
                            reqs.data, reqs.len, bout.body, bout.len);
}

static int serve_paid(ReqReader *in, FmtBuf *out, const Route *route, const ServeConfig *cfg,
                      const ServeIo *io, ServeTrace *trace, const Head *head) {
  Arena arena;
  size_t len = (size_t)head->length;
  int ok;
  arena_init(&arena, SERVE_ARENA_LIMIT_BYTES);
  ok = answer_paid(in, out, &arena, route, cfg, io, trace, head, arena_alloc(&arena, len + 1u), len);
  arena_release(&arena);
  return ok;
}

/* ---- Request head framing ---- */

static int match_target(const char *target, Head *head) {
  const char *q = strchr(target, '?');
  size_t plen = q != NULL ? (size_t)(q - target) : strlen(target);
  const Route *route = find_route_exact(target, plen);
  if (route == NULL) {
    head->why = "no such path";
    return 404;
  }
  if (q != NULL) {
    const char *qs = q + 1;
    if (route->id != ROUTE_PAID_VERIFY_TXN) {
      head->why = "no such path";
      return 404;
    }
    if (strcmp(qs, "kit") == 0 || strcmp(qs, "kit=1") == 0 || strcmp(qs, "kit=true") == 0) {
      head->has_kit_query = 1;
      head->kit_query = 1;
    } else if (strcmp(qs, "kit=0") == 0 || strcmp(qs, "kit=false") == 0) {
      head->has_kit_query = 1;
      head->kit_query = 0;
    } else {
      head->route = route;
      head->why = "query parameter must be kit, kit=1, kit=true, kit=0 or kit=false";
      return 400;
    }
  }
  head->route = route;
  return 0;
}

static int read_request_head(ReqReader *in, Head *head) {
  char line[SERVE_REQUEST_LINE_MAX_BYTES + 2u];
  size_t len = 0u;
  char *method = NULL;
  char *target = NULL;
  char *version = NULL;
  int is_post;
  int code;
  LineStatus st = read_line(in, line, SERVE_REQUEST_LINE_MAX_BYTES, &len);
  memset(head, 0, sizeof *head);
  if (st == LINE_LONG) {
    head->why = "the request line is longer than 2048 bytes";
    return 414;
  }
  head->why = "the request line is not legal";
  if (st != LINE_OK || !bytes_ok(line, len, 0) ||
      !split_request_line(line, len, &method, &target, &version)) {
    return 400;
  }
  if (strcmp(version, "HTTP/1.1") != 0 && strcmp(version, "HTTP/1.0") != 0) {
    if (strncmp(version, "HTTP/", 5u) != 0) return 400;
    head->why = "only HTTP/1.1 and HTTP/1.0 are served";
    return 505;
  }
  is_post = strcmp(method, "POST") == 0;
  if (!is_post && strcmp(method, "GET") != 0) {
    head->allow = "GET, POST";
    head->why = "only GET and POST are served";
    return 405;
  }
  code = read_head(in, head);
  if (code == 431) {
    head->why = "more than 32 header lines, or a header line longer than 8192 bytes";
  }
  if (code != 0) return code;
  code = match_target(target, head);
  if (code != 0) return code;
  if (head->route->paid != is_post) {
    head->allow = head->route->paid ? "POST" : "GET";
    head->why = "the method is not legal for this path";
    return 405;
  }
  if (is_post && !head->has_length) {
    head->why = "a POST request needs Content-Length";
    return 400;
  }
  if (is_post && head->length > SERVE_BODY_MAX_BYTES) {
    head->why = "the body is larger than 4194304 bytes";
    return 413;
  }
  if (!is_post && head->length != 0u) {
    head->why = "a GET request takes no body";
    return 400;
  }
  return 0;
}

int serve_request_body_length(const char *bytes, size_t len, size_t *body_len) {
  ReqReader rr;
  Head head;
  if (body_len == NULL) return 0;
  rr.file = NULL;
  rr.buf = bytes;
  rr.len = len;
  rr.pos = 0u;
  *body_len = read_request_head(&rr, &head) == 0 ? (size_t)head.length : 0u;
  return 1;
}

static int serve_request(ReqReader *in, FmtBuf *out, const ServeConfig *cfg,
                         const ServeIo *io, ServeTrace *trace) {
  Head head;
  int code = read_request_head(in, &head);
  const Route *route = head.route;
  if (trace != NULL && route != NULL) trace->route = route->path;
  if (code != 0) return refuse(out, code, head.allow, head.why);
  if (route->paid) return serve_paid(in, out, route, cfg, io, trace, &head);
  return respond(out, 200, route->type, NULL, NULL, (const char *)route->bytes, *route->len);
}

static int response_status(const char *resp, size_t resp_len) {
  if (resp_len < 12u || memcmp(resp, "HTTP/1.1 ", 9u) != 0) return 0;
  if (resp[9] < '0' || resp[9] > '9' || resp[10] < '0' || resp[10] > '9' ||
      resp[11] < '0' || resp[11] > '9') {
    return 0;
  }
  return (resp[9] - '0') * 100 + (resp[10] - '0') * 10 + (resp[11] - '0');
}

static int write_log_line(Arena *arena, const ServeIo *io, const ServeTrace *trace,
                          const char *resp, size_t resp_len) {
  FmtBuf line;
  int status;
  const char *route;
  if (io == NULL || io->log == NULL) return 1;
  status = response_status(resp, resp_len);
  route = (trace != NULL && trace->route != NULL) ? trace->route : "-";
  fmt_buf_init(&line, arena);
  fmt_buf_puts(&line, "{\"route\":");
  check_json_string(&line, route);
  fmt_buf_puts(&line, ",\"status\":");
  fmt_buf_u64(&line, (uint64_t)(status > 0 ? status : 0));
  fmt_buf_puts(&line, ",\"settled\":");
  fmt_buf_puts(&line, (trace != NULL && trace->settled) ? "true" : "false");
  fmt_buf_puts(&line, "}\n");
  return !line.failed && line.data != NULL &&
         fwrite(line.data, 1u, line.len, io->log) == line.len && fflush(io->log) == 0;
}

int serve_stdio(FILE *in, FILE *out, const ServeConfig *cfg, const ServeIo *io, Diag *diag) {
  Arena resp_arena;
  FmtBuf resp;
  ReqReader rr;
  ServeTrace trace = {"-", 0};
  int ok;
  if (cfg == NULL) return diag_fail(diag, "USAGE", NULL, "server config is absent") + 2;
  arena_init(&resp_arena, SERVE_RESP_ARENA_BYTES);
  fmt_buf_init(&resp, &resp_arena);
  rr.file = in;
  rr.buf = NULL;
  rr.len = 0u;
  rr.pos = 0u;
  ok = serve_request(&rr, &resp, cfg, io, &trace);
  if (ok && resp.data != NULL) {
    ok = fwrite(resp.data, 1u, resp.len, out) == resp.len && fflush(out) == 0;
    if (ok && !write_log_line(&resp_arena, io, &trace, resp.data, resp.len)) ok = 0;
  } else {
    ok = 0;
  }
  arena_release(&resp_arena);
  if (ok) return 0;
  return diag_fail(diag, "IO", NULL, "cannot write the HTTP response") + 2;
}

int serve_connection(int fd, const ServeConfig *cfg, const ServeIo *io) {
  char *req = NULL;
  size_t req_len = 0u;
  int timed_out = 0;
  ServeTrace trace = {"-", 0};
  Arena resp_arena;
  FmtBuf resp;
  long long end_ms;
  int ok;
  if (cfg == NULL || io == NULL || !serve_fd_nonblock(fd)) return 0;
  end_ms = serve_deadline_ms(io->client_deadline_ms);
  if (end_ms < 0 || !serve_read_request(fd, end_ms, &req, &req_len, &timed_out)) return 0;
  if (!timed_out && req_len == 0u) {
    free(req);
    return 1;
  }
  arena_init(&resp_arena, SERVE_RESP_ARENA_BYTES);
  fmt_buf_init(&resp, &resp_arena);
  if (timed_out) {
    ok = refuse(&resp, 408, NULL, "the request was not read before the deadline");
  } else {
    ReqReader rr;
    rr.file = NULL;
    rr.buf = req;
    rr.len = req_len;
    rr.pos = 0u;
    ok = serve_request(&rr, &resp, cfg, io, &trace);
  }
  free(req);
  if (!ok || resp.data == NULL) {
    arena_release(&resp_arena);
    return 0;
  }
  end_ms = serve_deadline_ms(io->client_deadline_ms);
  ok = end_ms >= 0 && serve_fd_write(fd, resp.data, resp.len, end_ms);
  if (!write_log_line(&resp_arena, io, &trace, resp.data, resp.len)) ok = 0;
  arena_release(&resp_arena);
  return ok;
}
