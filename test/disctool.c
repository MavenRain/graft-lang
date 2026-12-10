/* Discovery and funding manifest consistency harness for `langc serve`
   (S12 U3, Q-S12-3, Q-S12-4).
   Reads the 5 manifests (docs/openapi.yaml, server.json, llms.txt,
   .well-known/ai-donate.json, funding.json) plus docs/serve.example.json and
   src/mcp.c; verifies format, version 0.12.0 agreement, route and price
   agreement across openapi, serve.example.json and funding.json, placeholder
   values, llms.txt link resolution, absence of .github/FUNDING.yml, and
   served-byte equality across all 4 free GET routes through serve_stdio.
   Zero R1 hazards.
   Usage: build/disctool SCRATCH_DIR, from the repository root. */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "jsonin.h"
#include "serve.h"
#include "serve_cfg.h"

#define DISC_FILE_MAX_BYTES ((size_t)262144)
#define DISC_ARENA_BYTES ((size_t)16 << 20)
#define DISC_TEXT_MAX 512
#define DISC_FILES 5

#define DISC_OPENAPI "docs/openapi.yaml"
#define DISC_SERVER "server.json"
#define DISC_LLMS "llms.txt"
#define DISC_DONATE ".well-known/ai-donate.json"
#define DISC_FUNDING "funding.json"
#define DISC_CONFIG "docs/serve.example.json"

#define WANT_VERSION "0.12.0"
#define SERVER_SCHEMA "https://static.modelcontextprotocol.io/schemas/2025-12-11/server.schema.json"
#define SERVER_NAME "io.github.MavenRain/graft-lang"
#define SERVER_REPO "https://github.com/MavenRain/graft-lang"
#define FUNDING_SCHEMA "https://fundingjson.org/schema/v1.1.1.json"
#define PLACEHOLDER_ENTITY "Example Entity (placeholder, not a real recipient)"
#define PLACEHOLDER_CONTACT "https://example.invalid/contact"
#define PLACEHOLDER_NETWORK "eip155:84532"
#define PLACEHOLDER_ASSET "0x036CbD53842c5426634e7929541eC2318f3dCF7e"
#define PLACEHOLDER_PAYTO "0x000000000000000000000000000000000000dEaD"
#define GITHUB_SPONSORS "https://github.com/sponsors/MavenRain"

typedef enum { B_OPENAPI, B_SERVER, B_LLMS, B_DONATE, B_FUNDING } BlobId;

typedef struct {
  char *bytes;
  size_t len;
} Blob;

typedef struct {
  const char *path;
  const char *type; /* non-NULL for free GET routes, NULL for paid POST routes */
  BlobId blob;
  const char *price;
  const char *funding_phrase;
} RouteWant;

static const RouteWant ROUTES[] = {
  {"/llms.txt", "text/plain; charset=utf-8", B_LLMS, NULL, NULL},
  {"/openapi.yaml", "application/yaml", B_OPENAPI, NULL, NULL},
  {"/.well-known/ai-donate.json", "application/json", B_DONATE, NULL, NULL},
  {"/server.json", "application/json", B_SERVER, NULL, NULL},
  {"/v1/verify-txn", NULL, B_OPENAPI, "20000", "$0.02 for verify-txn"},
  {"/v1/check-laws", NULL, B_OPENAPI, "10000", "$0.01 for check-laws"},
  {"/v1/replay-apply", NULL, B_OPENAPI, "50000", "$0.05 for replay-apply"},
};
#define ROUTE_COUNT (sizeof ROUTES / sizeof ROUTES[0])

static const char *const REQUIRED_LINKS[] = {
  "SPEC.md",
  "SKILL.md",
  "AGENTS.md",
  "docs/CHECK-JSON.md",
  "docs/SERVE.md",
  "docs/openapi.yaml",
  "docs/TOKENS.md",
  "funding.json",
};
#define REQUIRED_COUNT (sizeof REQUIRED_LINKS / sizeof REQUIRED_LINKS[0])

static int failed;

static int expect(int ok, const char *file, const char *what) {
  if (!ok) {
    printf("FAIL discovery %s: %s\n", file, what);
    failed++;
  }
  return ok;
}

static int read_blob(const char *path, Blob *b) {
  FILE *f = fopen(path, "rb");
  b->bytes = NULL;
  b->len = 0u;
  if (f == NULL) return 0;
  b->bytes = malloc(DISC_FILE_MAX_BYTES + 2u);
  if (b->bytes != NULL) b->len = fread(b->bytes, 1u, DISC_FILE_MAX_BYTES + 1u, f);
  fclose(f);
  if (b->bytes == NULL || b->len > DISC_FILE_MAX_BYTES) return 0;
  b->bytes[b->len] = '\0';
  return 1;
}

static int is_plain_ascii(const Blob *b) {
  size_t i;
  for (i = 0u; i < b->len; i++) {
    unsigned char c = (unsigned char)b->bytes[i];
    if (c != '\n' && (c < 0x20u || c > 0x7eu)) return 0;
  }
  return 1;
}

static int is_kind(const JsonValue *v, JsonKind kind) {
  return v != NULL && v->kind == kind;
}

static int str_is(const JsonValue *v, const char *s) {
  size_t n;
  if (v == NULL || v->kind != JSON_STRING || s == NULL || jsonin_has_nul(v)) return 0;
  n = strlen(s);
  return v->len == n && (n == 0u || memcmp(v->text, s, n) == 0);
}

static int num_is(const JsonValue *v, const char *s) {
  size_t n;
  if (v == NULL || v->kind != JSON_NUMBER || s == NULL) return 0;
  n = strlen(s);
  return v->len == n && memcmp(v->text, s, n) == 0;
}

static const JsonValue *mem(const JsonValue *v, const char *name) {
  return is_kind(v, JSON_OBJECT) ? jsonin_get(v, name) : NULL;
}

static const JsonValue *at(const JsonValue *v, const char *a, const char *b, const char *c,
                           const char *d) {
  const char *names[4];
  size_t i;
  names[0] = a;
  names[1] = b;
  names[2] = c;
  names[3] = d;
  for (i = 0u; i < 4u && names[i] != NULL; i++) v = mem(v, names[i]);
  return v;
}

static const JsonValue *parse_file(Arena *arena, const char *file, const Blob *b) {
  const JsonValue *root = NULL;
  JsonStatus st = jsonin_parse(arena, b->bytes, b->len, &root);
  expect(st == JSONIN_OK && root != NULL, file, "JSON parse failed");
  return st == JSONIN_OK ? root : NULL;
}

static int mcp_version(char *out, size_t cap) {
  static const char ESC_NEEDLE[] = "\\\"serverInfo\\\":{\\\"name\\\":\\\"graft-langc\\\",\\\"version\\\":\\\"";
  Blob src;
  const char *hit = NULL;
  size_t n = 0u;
  int ok = read_blob("src/mcp.c", &src);
  if (ok) hit = strstr(src.bytes, ESC_NEEDLE);
  if (hit != NULL) n = strspn(hit + sizeof ESC_NEEDLE - 1u, "0123456789.");
  ok = hit != NULL && n > 0u && n < cap && hit[sizeof ESC_NEEDLE - 1u + n] == '\\';
  if (ok) memcpy(out, hit + sizeof ESC_NEEDLE - 1u, n);
  out[ok ? n : 0u] = '\0';
  free(src.bytes);
  return ok;
}

static int has_sig_param(const JsonValue *params) {
  const JsonValue *it;
  if (!is_kind(params, JSON_ARRAY)) return 0;
  for (it = params->first; it != NULL; it = it->next) {
    if (str_is(mem(it, "name"), "PAYMENT-SIGNATURE") && str_is(mem(it, "in"), "header")) return 1;
  }
  return 0;
}

static void check_openapi(const JsonValue *root, const char *version, const ServeConfig *cfg) {
  const JsonValue *paths = mem(root, "paths");
  const JsonValue *pay = at(root, "components", "schemas", "PaymentRequired", "properties");
  const JsonValue *hdrs = at(root, "components", "headers", NULL, NULL);
  const JsonValue *replay_desc = at(paths, "/v1/replay-apply", "post", "description", NULL);
  char what[DISC_TEXT_MAX];
  size_t i;

  expect(str_is(mem(root, "openapi"), "3.1.0"), DISC_OPENAPI, "openapi is not 3.1.0");
  expect(str_is(at(root, "info", "version", NULL, NULL), version), DISC_OPENAPI,
         "info.version does not equal src/mcp.c version");
  expect(is_kind(paths, JSON_OBJECT) && paths->count == ROUTE_COUNT, DISC_OPENAPI,
         "paths does not have exactly the 7 routes");
  for (i = 0u; i < ROUTE_COUNT; i++) {
    const RouteWant *w = &ROUTES[i];
    const JsonValue *item = mem(paths, w->path);
    if (w->type != NULL) {
      const JsonValue *r200 = at(item, "get", "responses", "200", NULL);
      int ok = is_kind(item, JSON_OBJECT) && item->count == 1u &&
               is_kind(at(r200, "content", w->type, NULL, NULL), JSON_OBJECT);
      snprintf(what, sizeof what, "free route %s is incomplete", w->path);
      expect(ok, DISC_OPENAPI, what);
    } else {
      const JsonValue *post = mem(item, "post");
      const JsonValue *r200 = at(post, "responses", "200", NULL, NULL);
      const JsonValue *r402 = at(post, "responses", "402", NULL, NULL);
      const char *cfg_price = serve_config_price(cfg, w->path);
      int ok = is_kind(item, JSON_OBJECT) && item->count == 1u &&
               has_sig_param(mem(post, "parameters")) &&
               is_kind(at(post, "requestBody", "content", "application/json", "schema"), JSON_OBJECT) &&
               is_kind(at(r200, "headers", "PAYMENT-RESPONSE", NULL, NULL), JSON_OBJECT) &&
               at(post, "responses", "400", NULL, NULL) != NULL &&
               r402 != NULL && cfg_price != NULL && strcmp(cfg_price, w->price) == 0 &&
               str_is(mem(post, "x-x402-price"), cfg_price);
      snprintf(what, sizeof what, "paid route %s schema or price disagrees with serve.example.json", w->path);
      expect(ok, DISC_OPENAPI, what);
    }
  }
  expect(mem(pay, "x402Version") != NULL && mem(pay, "resource") != NULL && mem(pay, "accepts") != NULL,
         DISC_OPENAPI, "PaymentRequired schema missing x402Version, resource or accepts");
  expect(mem(hdrs, "PaymentRequired") != NULL && mem(hdrs, "PaymentResponse") != NULL,
         DISC_OPENAPI, "components.headers missing PaymentRequired or PaymentResponse");
  expect(is_kind(replay_desc, JSON_STRING) &&
         strstr(replay_desc->text, "not a cryptographic proof") != NULL,
         DISC_OPENAPI, "/v1/replay-apply must state it is not a cryptographic proof");
}

static void check_server(const JsonValue *root, const char *version) {
  const JsonValue *desc = mem(root, "description");
  expect(is_kind(root, JSON_OBJECT) && root->count == 5u, DISC_SERVER,
         "members are not exactly $schema, name, description, version, repository");
  expect(str_is(mem(root, "$schema"), SERVER_SCHEMA), DISC_SERVER, "$schema mismatch");
  expect(str_is(mem(root, "name"), SERVER_NAME), DISC_SERVER, "name mismatch");
  expect(is_kind(desc, JSON_STRING) && desc->len >= 1u && desc->len <= 100u, DISC_SERVER,
         "description must be 1 to 100 bytes");
  expect(str_is(mem(root, "version"), version), DISC_SERVER, "version does not equal src/mcp.c");
  expect(str_is(at(root, "repository", "url", NULL, NULL), SERVER_REPO) &&
         str_is(at(root, "repository", "source", NULL, NULL), "github"),
         DISC_SERVER, "repository mismatch");
  expect(mem(root, "packages") == NULL && mem(root, "remotes") == NULL, DISC_SERVER,
         "packages or remotes must be absent");
}

static void check_donate(const JsonValue *root, const ServeConfig *cfg) {
  const JsonValue *channels = mem(root, "channels");
  const JsonValue *ch = is_kind(channels, JSON_ARRAY) ? channels->first : NULL;
  expect(is_kind(root, JSON_OBJECT) && root->count == 4u, DISC_DONATE,
         "members are not version, entity, contact, channels");
  expect(num_is(mem(root, "version"), "1"), DISC_DONATE, "version is not 1");
  expect(str_is(at(root, "entity", "name", NULL, NULL), PLACEHOLDER_ENTITY), DISC_DONATE,
         "entity.name is not the ruled placeholder");
  expect(str_is(at(root, "contact", "url", NULL, NULL), PLACEHOLDER_CONTACT), DISC_DONATE,
         "contact.url is not the ruled placeholder");
  expect(is_kind(ch, JSON_OBJECT) && str_is(mem(ch, "kind"), "x402") &&
         str_is(mem(ch, "network"), cfg->network) &&
         str_is(mem(ch, "asset"), cfg->asset) &&
         str_is(mem(ch, "payTo"), cfg->pay_to),
         DISC_DONATE, "x402 channel does not agree with docs/serve.example.json placeholders");
}

static void check_funding(const JsonValue *root) {
  const JsonValue *channels = at(root, "funding", "channels", NULL, NULL);
  const JsonValue *plans = at(root, "funding", "plans", NULL, NULL);
  const JsonValue *it;
  int has_gh = 0;
  int has_x402_ch = 0;
  int has_x402_plan = 0;
  size_t i;

  expect(str_is(mem(root, "$schema"), FUNDING_SCHEMA), DISC_FUNDING, "$schema is not v1.1.1");
  expect(str_is(mem(root, "version"), "v1.1.1"), DISC_FUNDING, "version is not v1.1.1");
  expect(str_is(at(root, "entity", "name", NULL, NULL), PLACEHOLDER_ENTITY) &&
         str_is(at(root, "entity", "webpageUrl", "url", NULL), PLACEHOLDER_CONTACT),
         DISC_FUNDING, "entity placeholder mismatch");

  if (is_kind(channels, JSON_ARRAY)) {
    for (it = channels->first; it != NULL; it = it->next) {
      if (str_is(mem(it, "guid"), "github-sponsors") &&
          str_is(mem(it, "address"), GITHUB_SPONSORS)) {
        has_gh = 1;
      }
      if (str_is(mem(it, "guid"), "x402-placeholder") &&
          str_is(mem(it, "address"), "https://example.invalid")) {
        has_x402_ch = 1;
      }
    }
  }
  expect(has_gh, DISC_FUNDING, "missing github-sponsors channel");
  expect(has_x402_ch, DISC_FUNDING, "missing x402-placeholder channel");

  if (is_kind(plans, JSON_ARRAY)) {
    for (it = plans->first; it != NULL; it = it->next) {
      if (str_is(mem(it, "guid"), "x402-pay-per-call")) {
        const JsonValue *desc = mem(it, "description");
        int prices_ok = str_is(mem(it, "status"), "inactive") &&
                        num_is(mem(it, "amount"), "0") &&
                        is_kind(desc, JSON_STRING);
        for (i = 0u; prices_ok && i < ROUTE_COUNT; i++) {
          if (ROUTES[i].funding_phrase != NULL &&
              strstr(desc->text, ROUTES[i].funding_phrase) == NULL) {
            prices_ok = 0;
          }
        }
        has_x402_plan = prices_ok;
      }
    }
  }
  expect(has_x402_plan, DISC_FUNDING,
         "x402-pay-per-call plan missing, not inactive/0, or prices disagree with serve.example.json");
}

typedef enum { LL_BLANK, LL_H1, LL_H2, LL_QUOTE, LL_ITEM, LL_TEXT, LL_BAD } LineKind;
static const LineKind LLMS_HEAD[4] = {LL_H1, LL_BLANK, LL_QUOTE, LL_BLANK};

typedef struct {
  size_t sections;
  size_t items;
  unsigned required;
} Llms;

static LineKind line_kind(const char *s, size_t n) {
  if (n == 0u) return LL_BLANK;
  if (n > 2u && memcmp(s, "# ", 2u) == 0) return LL_H1;
  if (n > 3u && memcmp(s, "## ", 3u) == 0) return LL_H2;
  if (n > 2u && memcmp(s, "> ", 2u) == 0) return LL_QUOTE;
  if (n > 2u && memcmp(s, "- ", 2u) == 0) return LL_ITEM;
  return strchr("#>- ", s[0]) != NULL ? LL_BAD : LL_TEXT;
}

static int parse_item(const char *s, size_t n, char *url, size_t cap) {
  const char *close = n > 3u && s[2] == '[' ? memchr(s + 3, ']', n - 3u) : NULL;
  const char *start = close != NULL ? close + 2 : NULL;
  const char *end = NULL;
  size_t url_len = 0u;
  size_t rest = 0u;
  if (close == NULL || close == s + 3 || start >= s + n || close[1] != '(') return 0;
  end = memchr(start, ')', n - (size_t)(start - s));
  if (end == NULL) return 0;
  url_len = (size_t)(end - start);
  rest = n - (size_t)(end + 1 - s);
  if (url_len == 0u || url_len >= cap) return 0;
  if (rest != 0u && (rest < 3u || end[1] != ':' || end[2] != ' ')) return 0;
  memcpy(url, start, url_len);
  url[url_len] = '\0';
  return 1;
}

static int link_ok(const char *url) {
  return url[0] != '/' && strstr(url, "://") == NULL && strstr(url, "..") == NULL &&
         strchr(url, '#') == NULL && access(url, F_OK) == 0;
}

static int llms_item(Llms *st, const char *s, size_t n) {
  char url[DISC_TEXT_MAX];
  size_t i;
  if (st->sections == 0u || !parse_item(s, n, url, sizeof url) || !link_ok(url)) return 0;
  for (i = 0u; i < REQUIRED_COUNT; i++) {
    if (strcmp(url, REQUIRED_LINKS[i]) == 0) st->required |= 1u << i;
  }
  st->items++;
  return 1;
}

static int llms_body(Llms *st, LineKind kind, const char *s, size_t n) {
  switch (kind) {
    case LL_BLANK:
    case LL_TEXT:
      return 1;
    case LL_H2: {
      int ok = st->sections == 0u || st->items > 0u;
      st->sections++;
      st->items = 0u;
      return ok;
    }
    case LL_ITEM:
      return llms_item(st, s, n);
    case LL_H1:
    case LL_QUOTE:
    case LL_BAD:
      return 0;
  }
  return 0;
}

static void check_llms(const Blob *b) {
  Llms st;
  const char *p = b->bytes;
  const char *end = b->bytes + b->len;
  size_t line = 0u;
  int ok = b->len > 0u && end[-1] == '\n';
  char what[DISC_TEXT_MAX];
  memset(&st, 0, sizeof st);
  while (ok && p < end) {
    const char *nl = memchr(p, '\n', (size_t)(end - p));
    size_t n = (size_t)(nl - p);
    LineKind kind = line_kind(p, n);
    ok = line < 4u ? kind == LLMS_HEAD[line] : llms_body(&st, kind, p, n);
    p = nl + 1;
    line++;
  }
  snprintf(what, sizeof what, "line %lu is invalid or link does not exist in repo",
           (unsigned long)line);
  expect(ok, DISC_LLMS, what);
  expect(!ok || (st.sections > 0u && st.items > 0u), DISC_LLMS, "a section has no link");
  expect(!ok || st.required == (1u << REQUIRED_COUNT) - 1u, DISC_LLMS, "a required link is absent");
}

static int write_text(const char *path, const char *text) {
  FILE *f = fopen(path, "wb");
  int ok = f != NULL && fputs(text, f) != EOF;
  return (f == NULL || fclose(f) == 0) && ok;
}

static int served_ok(const ServeConfig *cfg, const char *dir, const RouteWant *w, const Blob *file) {
  char req_path[DISC_TEXT_MAX];
  char resp_path[DISC_TEXT_MAX];
  char text[DISC_TEXT_MAX];
  Blob resp = {NULL, 0u};
  Diag diag;
  FILE *in = NULL;
  FILE *out = NULL;
  int n = 0;
  int ok;
  snprintf(req_path, sizeof req_path, "%s/disc-request", dir);
  snprintf(resp_path, sizeof resp_path, "%s/disc-response", dir);
  snprintf(text, sizeof text, "GET %s HTTP/1.1\r\nHost: localhost\r\n\r\n", w->path);
  ok = write_text(req_path, text);
  if (ok) in = fopen(req_path, "rb");
  if (in != NULL) out = fopen(resp_path, "wb");
  diag_init(&diag);
  ok = out != NULL && serve_stdio(in, out, cfg, NULL, &diag) == 0;
  if (in != NULL) fclose(in);
  if (out != NULL) ok = fclose(out) == 0 && ok;
  ok = ok && read_blob(resp_path, &resp);
  n = snprintf(text, sizeof text,
               "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n",
               w->type, (unsigned long)file->len);
  ok = ok && n > 0 && resp.len == (size_t)n + file->len &&
       memcmp(resp.bytes, text, (size_t)n) == 0 &&
       memcmp(resp.bytes + n, file->bytes, file->len) == 0;
  free(resp.bytes);
  return ok;
}

int main(int argc, char **argv) {
  static const char *const FILES[DISC_FILES] = {
    DISC_OPENAPI, DISC_SERVER, DISC_LLMS, DISC_DONATE, DISC_FUNDING
  };
  Blob blobs[DISC_FILES];
  Arena arena;
  ServeConfig cfg;
  Diag diag;
  char version[DISC_TEXT_MAX];
  size_t i;
  int loaded = 1;
  int have_cfg;
  int served_routes = 0;

  if (argc != 2) {
    fputs("usage: disctool SCRATCH_DIR\n", stderr);
    return 2;
  }
  arena_init(&arena, DISC_ARENA_BYTES);
  diag_init(&diag);
  for (i = 0u; i < DISC_FILES; i++) {
    int ok = expect(read_blob(FILES[i], &blobs[i]), FILES[i], "cannot read the file");
    ok = ok && expect(is_plain_ascii(&blobs[i]), FILES[i], "non-ASCII byte present");
    loaded = loaded && ok;
  }
  expect(mcp_version(version, sizeof version) && strcmp(version, WANT_VERSION) == 0,
         "src/mcp.c", "serverInfo version is not " WANT_VERSION);
  have_cfg = expect(serve_config_load(&arena, DISC_CONFIG, &cfg, &diag) &&
                    serve_check_offers(&cfg, &diag),
                    DISC_CONFIG, "example config failed validation");
  if (have_cfg) {
    expect(strcmp(cfg.network, PLACEHOLDER_NETWORK) == 0 &&
           strcmp(cfg.asset, PLACEHOLDER_ASSET) == 0 &&
           strcmp(cfg.pay_to, PLACEHOLDER_PAYTO) == 0 &&
           !cfg.has_facilitator,
           DISC_CONFIG, "example config placeholders mismatch");
  }
  if (loaded && have_cfg) {
    const JsonValue *oa = parse_file(&arena, DISC_OPENAPI, &blobs[B_OPENAPI]);
    const JsonValue *sv = parse_file(&arena, DISC_SERVER, &blobs[B_SERVER]);
    const JsonValue *dn = parse_file(&arena, DISC_DONATE, &blobs[B_DONATE]);
    const JsonValue *fn = parse_file(&arena, DISC_FUNDING, &blobs[B_FUNDING]);
    if (oa != NULL) check_openapi(oa, version, &cfg);
    if (sv != NULL) check_server(sv, version);
    check_llms(&blobs[B_LLMS]);
    if (dn != NULL) check_donate(dn, &cfg);
    if (fn != NULL) check_funding(fn);
  }
  for (i = 0u; loaded && have_cfg && i < ROUTE_COUNT; i++) {
    const RouteWant *w = &ROUTES[i];
    if (w->type != NULL) {
      if (expect(served_ok(&cfg, argv[1], w, &blobs[w->blob]), FILES[w->blob],
                 "served bytes do not equal repo file bytes")) {
        served_routes++;
      }
    }
  }
  expect(access(".github/FUNDING.yml", F_OK) != 0, ".github/FUNDING.yml",
         "must be absent (account-wide MavenRain/.github applies)");
  for (i = 0u; i < DISC_FILES; i++) free(blobs[i].bytes);
  arena_release(&arena);
  printf("discovery: %d files checked, %d served routes matched, %d failed\n",
         DISC_FILES, served_routes, failed);
  return failed == 0 ? 0 : 1;
}
