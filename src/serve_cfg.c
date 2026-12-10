/* JSON config reader for `langc serve --config FILE` (S12 U1c). See serve_cfg.h.
   Pure C99, TinyCC and Clang clean, integer-only, zero R1 hazards. */
#include "serve_cfg.h"

#include <stdio.h>
#include <string.h>

static const char *const TOP_KEYS[] = {
  "network", "asset", "payTo", "prices", "facilitatorUrl", "extra"
};

static const char *const PAID_ROUTES[SERVE_PAID_ROUTES] = {
  "/v1/verify-txn", "/v1/check-laws", "/v1/replay-apply"
};

static const char *json_status_why(JsonStatus st) {
  switch (st) {
    case JSONIN_OK: return "ok";
    case JSONIN_SYNTAX: return "syntax error";
    case JSONIN_DEPTH: return "depth exceeds 32";
    case JSONIN_UTF8: return "invalid UTF-8";
    case JSONIN_DUP_KEY: return "duplicate object key";
    case JSONIN_OOM: return "out of memory";
  }
  return "invalid JSON";
}

static int is_clean_str(const JsonValue *v) {
  return v != NULL && v->kind == JSON_STRING && !jsonin_has_nul(v);
}

static int key_eq(const JsonValue *m, const char *s) {
  size_t n = strlen(s);
  return m->key_len == n && memcmp(m->key, s, n) == 0;
}

static int is_hex(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/* Integer JSON number text: optional '-', then digits only (no '.', 'e', 'E'). */
static int is_int_text(const char *s, size_t len) {
  size_t i = 0u;
  if (s == NULL || len == 0u) return 0;
  if (s[0] == '-') {
    if (len == 1u) return 0;
    i = 1u;
  }
  for (; i < len; i++) {
    if (s[i] < '0' || s[i] > '9') return 0;
  }
  return 1;
}

/* Validates a CAIP-2 chain id: namespace:reference.
   For eip155, reference must be a positive decimal chain id (1 to 18 digits). */
static int is_caip2(const char *s, size_t len) {
  const char *colon = memchr(s, ':', len);
  const char *ref;
  size_t ns_len;
  size_t ref_len;
  size_t i;
  if (colon == NULL) return 0;
  ns_len = (size_t)(colon - s);
  ref = colon + 1;
  ref_len = len - ns_len - 1u;
  if (ns_len < 3u || ns_len > 8u || ref_len < 1u || ref_len > 32u) return 0;
  for (i = 0u; i < ns_len; i++) {
    char c = s[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return 0;
  }
  if (ns_len == 6u && memcmp(s, "eip155", 6u) == 0) {
    if (ref_len > 18u || ref[0] < '1' || ref[0] > '9') return 0;
    for (i = 0u; i < ref_len; i++) {
      if (ref[i] < '0' || ref[i] > '9') return 0;
    }
    return 1;
  }
  for (i = 0u; i < ref_len; i++) {
    char c = ref[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-')) return 0;
  }
  return 1;
}

/* Validates a 42-byte nonzero EVM address (0x followed by 40 hex digits). */
static int is_evm_nonzero_addr(const char *s, size_t len) {
  size_t i;
  int nonzero = 0;
  if (len != 42u || s[0] != '0' || s[1] != 'x') return 0;
  for (i = 2u; i < 42u; i++) {
    if (!is_hex(s[i])) return 0;
    if (s[i] != '0') nonzero = 1;
  }
  return nonzero;
}

static int is_generic_id(const char *s, size_t len) {
  size_t i;
  if (len < 1u || len > 128u) return 0;
  for (i = 0u; i < len; i++) {
    if (s[i] < 0x21 || s[i] > 0x7e) return 0;
  }
  return 1;
}

/* Positive decimal integer in atomic units (1 to 78 digits, no leading zero). */
static int is_atomic_price(const char *s, size_t len) {
  size_t i;
  if (len < 1u || len > 78u || s[0] < '1' || s[0] > '9') return 0;
  for (i = 0u; i < len; i++) {
    if (s[i] < '0' || s[i] > '9') return 0;
  }
  return 1;
}

/* Validates a plain-HTTP loopback URL: http://(127.0.0.1|localhost)[:PORT][/PATH].
   Rejects non-loopback hosts, https, userinfo, queries, fragments and bad ports. */
static int parse_facilitator_url(Arena *arena, const char *s, size_t len, ServeConfig *cfg, Diag *diag) {
  const char *p;
  const char *end;
  const char *hend;
  size_t hlen;
  const char *host;
  unsigned long port = 80u;
  const char *path = "";
  if (len < 7u || len > 256u || memcmp(s, "http://", 7u) != 0) {
    return diag_fail(diag, "USAGE", NULL, "config key 'facilitatorUrl' must be a loopback http:// URL");
  }
  p = s + 7;
  end = s + len;
  hend = p;
  while (hend < end && *hend != ':' && *hend != '/') hend++;
  hlen = (size_t)(hend - p);
  if (hlen == 9u && memcmp(p, "127.0.0.1", 9u) == 0) {
    host = "127.0.0.1";
  } else if (hlen == 9u && memcmp(p, "localhost", 9u) == 0) {
    host = "localhost";
  } else {
    return diag_fail(diag, "USAGE", NULL, "config key 'facilitatorUrl' must be a loopback http:// URL");
  }
  p = hend;
  if (p < end && *p == ':') {
    size_t digits = 0u;
    p++;
    if (p >= end || *p < '1' || *p > '9') {
      return diag_fail(diag, "USAGE", NULL, "config key 'facilitatorUrl' has an illegal port");
    }
    port = 0u;
    while (p < end && *p >= '0' && *p <= '9') {
      if (++digits > 5u) {
        return diag_fail(diag, "USAGE", NULL, "config key 'facilitatorUrl' has an illegal port");
      }
      port = port * 10u + (unsigned long)(*p - '0');
      p++;
    }
    if (port == 0u || port > 65535u) {
      return diag_fail(diag, "USAGE", NULL, "config key 'facilitatorUrl' has an illegal port");
    }
  }
  if (p < end) {
    const char *pstart = p;
    size_t plen = (size_t)(end - pstart);
    size_t i;
    if (*pstart != '/') {
      return diag_fail(diag, "USAGE", NULL, "config key 'facilitatorUrl' must be a loopback http:// URL");
    }
    for (i = 0u; i < plen; i++) {
      char c = pstart[i];
      if (c < 0x21 || c > 0x7e || c == '?' || c == '#' || c == '\\' || c == '@') {
        return diag_fail(diag, "USAGE", NULL, "config key 'facilitatorUrl' has an illegal path");
      }
      if (i > 0u && c == '/' && pstart[i - 1u] == '/') {
        return diag_fail(diag, "USAGE", NULL, "config key 'facilitatorUrl' has an illegal path");
      }
    }
    if (plen > 0u && pstart[plen - 1u] == '/') plen--;
    if (plen > 0u) {
      path = arena_strndup(arena, pstart, plen);
      if (path == NULL) return diag_fail(diag, "OOM", NULL, "no memory for config facilitatorUrl");
    }
  }
  cfg->has_facilitator = 1;
  cfg->facilitator_url = s;
  cfg->facilitator_host = host;
  cfg->facilitator_port = (unsigned short)port;
  cfg->facilitator_path = path;
  return 1;
}

/* Validates 'extra' at its depth below the payment payload and 'accepted'.
   Strings and keys have no embedded NUL and numbers are integers only. */
static int extra_valid(const JsonValue *v, unsigned int depth) {
  const JsonValue *c;
  switch (v->kind) {
    case JSON_NULL:
    case JSON_FALSE:
    case JSON_TRUE:
      return 1;
    case JSON_NUMBER:
      return is_int_text(v->text, v->len);
    case JSON_STRING:
      return !jsonin_has_nul(v);
    case JSON_ARRAY:
      if (depth >= JSONIN_DEPTH_MAX) return 0;
      for (c = v->first; c != NULL; c = c->next) {
        if (!extra_valid(c, depth + 1u)) return 0;
      }
      return 1;
    case JSON_OBJECT:
      if (depth >= JSONIN_DEPTH_MAX) return 0;
      for (c = v->first; c != NULL; c = c->next) {
        if (memchr(c->key, '\0', c->key_len) != NULL || !extra_valid(c, depth + 1u)) return 0;
      }
      return 1;
  }
  return 0;
}

static int parse_prices(const JsonValue *prices, ServeConfig *cfg, Diag *diag) {
  const JsonValue *m;
  size_t i;
  if (prices == NULL) return diag_fail(diag, "USAGE", NULL, "config key 'prices' is absent");
  if (prices->kind != JSON_OBJECT) return diag_fail(diag, "USAGE", NULL, "config key 'prices' must be a JSON object");
  for (m = prices->first; m != NULL; m = m->next) {
    int known = 0;
    for (i = 0u; i < SERVE_PAID_ROUTES; i++) known |= key_eq(m, PAID_ROUTES[i]);
    if (!known) return diag_fail(diag, "USAGE", NULL, "config prices has unknown route '%.64s'", m->key);
  }
  for (i = 0u; i < SERVE_PAID_ROUTES; i++) {
    const JsonValue *v = jsonin_get(prices, PAID_ROUTES[i]);
    if (v == NULL) return diag_fail(diag, "USAGE", NULL, "config prices is missing route '%s'", PAID_ROUTES[i]);
    if (!is_clean_str(v) || !is_atomic_price(v->text, v->len)) {
      return diag_fail(diag, "USAGE", NULL, "config price for '%s' must be a positive decimal string", PAID_ROUTES[i]);
    }
    cfg->prices[i] = v->text;
  }
  return 1;
}

int serve_config_parse(Arena *arena, const char *text, size_t len, ServeConfig *cfg, Diag *diag) {
  const JsonValue *root = NULL;
  const JsonValue *m;
  const JsonValue *net;
  const JsonValue *asset;
  const JsonValue *pay_to;
  const JsonValue *fac;
  const JsonValue *extra;
  JsonStatus st;
  int is_evm;
  size_t i;
  memset(cfg, 0, sizeof *cfg);
  if (arena == NULL || (len > 0u && text == NULL)) {
    return diag_fail(diag, "USAGE", NULL, "config input is absent");
  }
  st = jsonin_parse(arena, text, len, &root);
  if (st == JSONIN_OOM) return diag_fail(diag, "OOM", NULL, "no memory to parse config JSON");
  if (st != JSONIN_OK) return diag_fail(diag, "USAGE", NULL, "config JSON is not legal: %s", json_status_why(st));
  if (root->kind != JSON_OBJECT) return diag_fail(diag, "USAGE", NULL, "config root must be a JSON object");
  for (m = root->first; m != NULL; m = m->next) {
    int known = 0;
    for (i = 0u; i < sizeof TOP_KEYS / sizeof TOP_KEYS[0]; i++) known |= key_eq(m, TOP_KEYS[i]);
    if (!known) return diag_fail(diag, "USAGE", NULL, "config has unknown key '%.64s'", m->key);
  }
  net = jsonin_get(root, "network");
  if (net == NULL) return diag_fail(diag, "USAGE", NULL, "config key 'network' is absent");
  if (!is_clean_str(net) || !is_caip2(net->text, net->len)) {
    return diag_fail(diag, "USAGE", NULL, "config key 'network' is not a legal CAIP-2 network id");
  }
  cfg->network = net->text;
  is_evm = strncmp(cfg->network, "eip155:", 7u) == 0;
  asset = jsonin_get(root, "asset");
  if (asset == NULL) return diag_fail(diag, "USAGE", NULL, "config key 'asset' is absent");
  if (!is_clean_str(asset) ||
      !(is_evm ? is_evm_nonzero_addr(asset->text, asset->len) : is_generic_id(asset->text, asset->len))) {
    return diag_fail(diag, "USAGE", NULL, "config key 'asset' is not a legal token address");
  }
  cfg->asset = asset->text;
  pay_to = jsonin_get(root, "payTo");
  if (pay_to == NULL) return diag_fail(diag, "USAGE", NULL, "config key 'payTo' is absent");
  if (!is_clean_str(pay_to) ||
      !(is_evm ? is_evm_nonzero_addr(pay_to->text, pay_to->len) : is_generic_id(pay_to->text, pay_to->len))) {
    return diag_fail(diag, "USAGE", NULL, "config key 'payTo' is not a legal payee address");
  }
  cfg->pay_to = pay_to->text;
  if (!parse_prices(jsonin_get(root, "prices"), cfg, diag)) return 0;
  fac = jsonin_get(root, "facilitatorUrl");
  if (fac != NULL) {
    if (!is_clean_str(fac)) {
      return diag_fail(diag, "USAGE", NULL, "config key 'facilitatorUrl' must be a loopback http:// URL");
    }
    if (!parse_facilitator_url(arena, fac->text, fac->len, cfg, diag)) return 0;
  }
  extra = jsonin_get(root, "extra");
  if (extra != NULL) {
    if (extra->kind != JSON_OBJECT || !extra_valid(extra, 2u)) {
      return diag_fail(diag, "USAGE", NULL,
                       "config key 'extra' must fit in a payment signature without floats or U+0000");
    }
    cfg->extra = extra;
  }
  return 1;
}

int serve_config_load(Arena *arena, const char *path, ServeConfig *cfg, Diag *diag) {
  FILE *file;
  char *buf;
  size_t count;
  int read_error;
  memset(cfg, 0, sizeof *cfg);
  if (path == NULL || path[0] == '\0') return diag_fail(diag, "USAGE", NULL, "config path is empty");
  file = fopen(path, "rb");
  if (file == NULL) return diag_fail(diag, "IO", NULL, "cannot open %s", path);
  buf = arena_alloc(arena, SERVE_CONFIG_MAX_BYTES + 1u);
  count = buf == NULL ? 0u : fread(buf, 1u, SERVE_CONFIG_MAX_BYTES + 1u, file);
  read_error = ferror(file);
  fclose(file);
  if (buf == NULL) return diag_fail(diag, "OOM", NULL, "no memory for %s", path);
  if (read_error) return diag_fail(diag, "IO", NULL, "cannot read %s", path);
  if (count > SERVE_CONFIG_MAX_BYTES) {
    return diag_fail(diag, "IO_SIZE", NULL, "config file is larger than %lu bytes",
                     (unsigned long)SERVE_CONFIG_MAX_BYTES);
  }
  return serve_config_parse(arena, buf, count, cfg, diag);
}

const char *serve_config_price(const ServeConfig *cfg, const char *path) {
  size_t i;
  if (cfg == NULL || path == NULL) return NULL;
  for (i = 0u; i < SERVE_PAID_ROUTES; i++) {
    if (strcmp(PAID_ROUTES[i], path) == 0) return cfg->prices[i];
  }
  return NULL;
}
