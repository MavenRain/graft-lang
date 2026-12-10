/* Minimal read-only stdio MCP server for langc (S10 U3, Q-S10-3 (a)).
   See src/mcp.h. Pure C99, TinyCC clean, integer-only JSON, zero R1 hazards. */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check_json.h"
#include "db/db.h"
#include "db/query.h"
#include "fmt.h"
#include "front/front.h"
#include "jsonin.h"
#include "mcp.h"

#define MCP_LINE_MAX ((size_t)1 << 20)
#define MCP_ARENA_BYTES ((size_t)64 << 20)
#define MCP_QUERY_OUT_MAX ((size_t)16 << 20)

static const char MCP_ERR_LINE_TOO_LONG[] =
  "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32600,\"message\":\"request line exceeds 1048576 bytes\"}}\n";
static const char MCP_ERR_INTERNAL_FALLBACK[] =
  "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32603,\"message\":\"internal error\"}}\n";

static const char MCP_TOOLS_LIST_JSON[] =
  "{\"tools\":["
  "{\"name\":\"check\",\"description\":\"Type-check graft-lang source and return a graft-check-v1 JSON verdict.\","
  "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
  "\"source\":{\"type\":\"string\",\"description\":\"graft-lang source text.\"},"
  "\"kit\":{\"type\":\"boolean\",\"description\":\"Use kit mode when true, guest mode when false.\"}"
  "},\"required\":[\"source\"],\"additionalProperties\":false},"
  "\"annotations\":{\"readOnlyHint\":true}},"
  "{\"name\":\"fmt\",\"description\":\"Format graft-lang source into canonical form.\","
  "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
  "\"source\":{\"type\":\"string\",\"description\":\"graft-lang source text.\"}"
  "},\"required\":[\"source\"],\"additionalProperties\":false},"
  "\"annotations\":{\"readOnlyHint\":true}},"
  "{\"name\":\"query\",\"description\":\"Run any read-only langc query form against the codebase database.\","
  "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
  "\"form\":{\"type\":\"string\",\"enum\":[\"name\",\"hash\",\"refs\",\"dependents\",\"history\",\"callers\",\"type\",\"find-by-signature\"]},"
  "\"arg\":{\"type\":\"string\",\"description\":\"Query argument (optional for history, required for all other forms).\"}"
  "},\"required\":[\"form\"],\"additionalProperties\":false},"
  "\"annotations\":{\"readOnlyHint\":true}},"
  "{\"name\":\"callers\",\"description\":\"List direct callers of a definition hash.\","
  "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
  "\"hash\":{\"type\":\"string\",\"pattern\":\"^[0-9a-fA-F]{64}$\"}"
  "},\"required\":[\"hash\"],\"additionalProperties\":false},"
  "\"annotations\":{\"readOnlyHint\":true}},"
  "{\"name\":\"dependents\",\"description\":\"List transitive named dependents of a definition hash.\","
  "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
  "\"hash\":{\"type\":\"string\",\"pattern\":\"^[0-9a-fA-F]{64}$\"}"
  "},\"required\":[\"hash\"],\"additionalProperties\":false},"
  "\"annotations\":{\"readOnlyHint\":true}},"
  "{\"name\":\"type\",\"description\":\"Return the type hash and surface type text of a definition hash.\","
  "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
  "\"hash\":{\"type\":\"string\",\"pattern\":\"^[0-9a-fA-F]{64}$\"}"
  "},\"required\":[\"hash\"],\"additionalProperties\":false},"
  "\"annotations\":{\"readOnlyHint\":true}},"
  "{\"name\":\"find_by_signature\",\"description\":\"Find named term definitions matching a type hash or closed type text.\","
  "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
  "\"signature\":{\"type\":\"string\"}"
  "},\"required\":[\"signature\"],\"additionalProperties\":false},"
  "\"annotations\":{\"readOnlyHint\":true}}"
  "]}";

static int mcp_str_eq(const JsonValue *v, const char *lit) {
  size_t n;
  if (v == NULL || v->kind != JSON_STRING) return 0;
  n = strlen(lit);
  return v->len == n && (n == 0u || memcmp(v->text, lit, n) == 0);
}

static int mcp_key_eq(const JsonValue *v, const char *lit) {
  size_t n;
  if (v == NULL || lit == NULL) return 0;
  n = strlen(lit);
  return v->key_len == n && (n == 0u || memcmp(v->key, lit, n) == 0);
}

static void mcp_json_string_n(Arena *arena, FmtBuf *out, const char *text, size_t len) {
  (void)arena;
  check_json_string_n(out, text, len);
}

static void mcp_put_id(Arena *arena, FmtBuf *out, const JsonValue *id) {
  if (id == NULL) {
    fmt_buf_puts(out, "null");
  } else if (id->kind == JSON_NUMBER) {
    fmt_buf_put(out, id->text, id->len);
  } else if (id->kind == JSON_STRING) {
    mcp_json_string_n(arena, out, id->text, id->len);
  } else {
    fmt_buf_puts(out, "null");
  }
}

static void mcp_reply_error(Arena *arena, FmtBuf *out, const JsonValue *id, int code, const char *message) {
  char num[32];
  int n = snprintf(num, sizeof num, "%d", code);
  fmt_buf_puts(out, "{\"jsonrpc\":\"2.0\",\"id\":");
  mcp_put_id(arena, out, id);
  fmt_buf_puts(out, ",\"error\":{\"code\":");
  if (n > 0 && (size_t)n < sizeof num) fmt_buf_put(out, num, (size_t)n);
  fmt_buf_puts(out, ",\"message\":");
  check_json_string(out, message);
  fmt_buf_puts(out, "}}");
}

static void mcp_reply_result_raw(Arena *arena, FmtBuf *out, const JsonValue *id, const char *json_result) {
  fmt_buf_puts(out, "{\"jsonrpc\":\"2.0\",\"id\":");
  mcp_put_id(arena, out, id);
  fmt_buf_puts(out, ",\"result\":");
  fmt_buf_puts(out, json_result);
  fmt_buf_put(out, "}", 1u);
}

static void mcp_reply_tool_text(Arena *arena, FmtBuf *out, const JsonValue *id,
                                const char *text, size_t len, int is_error) {
  fmt_buf_puts(out, "{\"jsonrpc\":\"2.0\",\"id\":");
  mcp_put_id(arena, out, id);
  fmt_buf_puts(out, ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":");
  mcp_json_string_n(arena, out, text, len);
  fmt_buf_puts(out, "}],\"isError\":");
  fmt_buf_puts(out, is_error ? "true" : "false");
  fmt_buf_puts(out, "}}");
}

static void mcp_reply_tool_err_cstr(Arena *arena, FmtBuf *out, const JsonValue *id, const char *msg) {
  mcp_reply_tool_text(arena, out, id, msg, strlen(msg), 1);
}

/* Checks that every key of ARGS is either K1 or K2 (if K2 != NULL). */
static int mcp_check_allowed_keys(const JsonValue *args, const char *k1, const char *k2) {
  const JsonValue *m;
  if (args == NULL) return 1;
  for (m = args->first; m != NULL; m = m->next) {
    if (!mcp_key_eq(m, k1) && (k2 == NULL || !mcp_key_eq(m, k2))) return 0;
  }
  return 1;
}

static int mcp_req_string(const JsonValue *args, const char *key, size_t max_len,
                          const JsonValue **out, const char **err) {
  const JsonValue *v = args != NULL ? jsonin_get(args, key) : NULL;
  if (v == NULL) {
    *err = "missing required argument";
    return 0;
  }
  if (v->kind != JSON_STRING) {
    *err = "argument must be a string";
    return 0;
  }
  if (jsonin_has_nul(v)) {
    *err = "string argument contains NUL";
    return 0;
  }
  if (max_len > 0u && v->len > max_len) {
    *err = "argument exceeds 1048576 bytes";
    return 0;
  }
  *out = v;
  return 1;
}

static void mcp_handle_initialize(Arena *arena, FmtBuf *out, const JsonValue *id, const JsonValue *params) {
  static const char *const VERSIONS[] = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
  const char *ver = "2025-11-25";
  const JsonValue *pv = params != NULL ? jsonin_get(params, "protocolVersion") : NULL;
  size_t i;
  if (pv != NULL && pv->kind == JSON_STRING) {
    for (i = 0u; i < sizeof VERSIONS / sizeof VERSIONS[0]; i++) {
      if (mcp_str_eq(pv, VERSIONS[i])) {
        ver = VERSIONS[i];
        break;
      }
    }
  }
  fmt_buf_puts(out, "{\"jsonrpc\":\"2.0\",\"id\":");
  mcp_put_id(arena, out, id);
  fmt_buf_puts(out, ",\"result\":{\"protocolVersion\":");
  check_json_string(out, ver);
  fmt_buf_puts(out, ",\"capabilities\":{\"tools\":{\"listChanged\":false}},"
                    "\"serverInfo\":{\"name\":\"graft-langc\",\"version\":\"0.12.0\"}}}");
}

static void mcp_tool_check(const McpConfig *cfg, Arena *arena, const JsonValue *id,
                           const JsonValue *args, FmtBuf *out) {
  const JsonValue *src = NULL;
  const JsonValue *kit = NULL;
  const char *err = NULL;
  CheckMode mode = cfg->mode;
  FmtBuf res;
  Diag diag;
  int rc;
  size_t rlen;
  if (!mcp_check_allowed_keys(args, "source", "kit")) {
    mcp_reply_tool_err_cstr(arena, out, id, "unknown argument");
    return;
  }
  if (!mcp_req_string(args, "source", MCP_LINE_MAX, &src, &err)) {
    mcp_reply_tool_err_cstr(arena, out, id, err);
    return;
  }
  kit = args != NULL ? jsonin_get(args, "kit") : NULL;
  if (kit != NULL) {
    if (kit->kind == JSON_TRUE) {
      mode = CHECK_KIT;
    } else if (kit->kind == JSON_FALSE) {
      mode = CHECK_GUEST;
    } else {
      mcp_reply_tool_err_cstr(arena, out, id, "kit must be a boolean");
      return;
    }
  }
  diag_init(&diag);
  rc = check_json_run(arena, mode, "<mcp>", src->text, src->len, &res, &diag);
  if (res.failed) {
    mcp_reply_error(arena, out, id, -32603, "out of memory");
    return;
  }
  rlen = res.len;
  if (rlen > 0u && res.data[rlen - 1u] == '\n') rlen--;
  mcp_reply_tool_text(arena, out, id, res.data != NULL ? res.data : "", rlen, rc != 0);
}

static void mcp_tool_fmt(Arena *arena, const JsonValue *id, const JsonValue *args, FmtBuf *out) {
  const JsonValue *src = NULL;
  const char *err = NULL;
  FmtBuf res;
  Diag diag;
  if (!mcp_check_allowed_keys(args, "source", NULL)) {
    mcp_reply_tool_err_cstr(arena, out, id, "unknown argument");
    return;
  }
  if (!mcp_req_string(args, "source", MCP_LINE_MAX, &src, &err)) {
    mcp_reply_tool_err_cstr(arena, out, id, err);
    return;
  }
  diag_init(&diag);
  if (fmt_source(arena, "<mcp>", src->text, src->len, &res, &diag)) {
    if (res.failed) {
      mcp_reply_error(arena, out, id, -32603, "out of memory");
      return;
    }
    mcp_reply_tool_text(arena, out, id, res.data != NULL ? res.data : "", res.len, 0);
  } else {
    CheckCounts zero = {0u, 0u, 0u};
    CheckLoc loc = {0u, 0u};
    FmtBuf err_buf;
    size_t elen;
    check_json_loc_from_msg("<mcp>", diag.msg, &loc);
    fmt_buf_init(&err_buf, arena);
    check_json_line(&err_buf, 0, &zero, &diag, &loc);
    if (err_buf.failed) {
      mcp_reply_error(arena, out, id, -32603, "out of memory");
      return;
    }
    elen = err_buf.len;
    if (elen > 0u && err_buf.data[elen - 1u] == '\n') elen--;
    mcp_reply_tool_text(arena, out, id, err_buf.data != NULL ? err_buf.data : "", elen, 1);
  }
}

static void mcp_run_query_tool(const McpConfig *cfg, Arena *arena, const JsonValue *id,
                               const char *form, const char *arg, FmtBuf *out) {
  const char *db_path = cfg->db_path != NULL ? cfg->db_path : "graft.db";
  sqlite3 *db = NULL;
  DbFault fault = DB_FAULT_CORRUPT;
  DbStatus ds;
  int need_domain;
  Machine domain;
  Diag diag;
  QueryEnv env;
  char *qbuf = NULL;
  size_t qlen = 0u;
  FILE *qout = NULL;
  int qrc;
  int close_rc;
  if (!query_form_known(form)) {
    mcp_reply_tool_err_cstr(arena, out, id, "unknown query form");
    return;
  }
  ds = db_open_fault(&db, db_path, DB_OPEN_READ, &fault);
  if (ds != DB_OK) {
    FmtBuf fbuf;
    fmt_buf_init(&fbuf, arena);
    fmt_buf_puts(&fbuf, "{\"fault\":\"query\",\"kind\":\"db\",\"hash\":\"\",\"name\":\"\",\"constraint\":");
    check_json_string(&fbuf, db_fault_text(fault));
    fmt_buf_put(&fbuf, "}", 1u);
    if (fbuf.failed) {
      mcp_reply_error(arena, out, id, -32603, "out of memory");
      return;
    }
    mcp_reply_tool_text(arena, out, id, fbuf.data != NULL ? fbuf.data : "", fbuf.len, 1);
    return;
  }
  diag_init(&diag);
  memset(&env, 0, sizeof env);
  env.out_limit = MCP_QUERY_OUT_MAX;
  need_domain = strcmp(form, "type") == 0 || strcmp(form, "find-by-signature") == 0;
  if (need_domain) {
    DeclList decls;
    memset(&decls, 0, sizeof decls);
    memset(&domain, 0, sizeof domain);
    if (!front_load(arena, "<mcp>", "", 0u, &decls, &diag)
        || !check_program(arena, &decls, &domain, &diag, cfg->mode)) {
      db_close(db);
      mcp_reply_error(arena, out, id, -32603, "failed to load domain");
      return;
    }
    env.arena = arena;
    env.domain = &domain;
    env.mode = cfg->mode;
    env.diag = &diag;
  }
  qout = open_memstream(&qbuf, &qlen);
  if (qout == NULL) {
    db_close(db);
    mcp_reply_error(arena, out, id, -32603, "out of memory");
    return;
  }
  qrc = query_run_env(db, &env, form, arg, qout);
  close_rc = fclose(qout);
  db_close(db);
  if (close_rc != 0) {
    free(qbuf);
    mcp_reply_error(arena, out, id, -32603, "internal error");
    return;
  }
  if (qlen > MCP_QUERY_OUT_MAX) {
    free(qbuf);
    mcp_reply_tool_err_cstr(arena, out, id, "output too large");
    return;
  }
  if (qrc == 2) {
    free(qbuf);
    mcp_reply_tool_err_cstr(arena, out, id, "unknown query form");
    return;
  }
  if (qlen > 0u && qbuf != NULL && qbuf[qlen - 1u] == '\n') {
    qlen--;
  }
  if (qrc != 0 && diag.set) {
    FmtBuf combined;
    fmt_buf_init(&combined, arena);
    if (qbuf != NULL && qlen > 0u) {
      fmt_buf_put(&combined, qbuf, qlen);
      fmt_buf_put(&combined, "\n", 1u);
    }
    fmt_buf_puts(&combined, diag.code != NULL ? diag.code : "ERROR");
    fmt_buf_puts(&combined, ": ");
    fmt_buf_puts(&combined, diag.msg);
    free(qbuf);
    if (combined.failed) {
      mcp_reply_error(arena, out, id, -32603, "out of memory");
      return;
    }
    mcp_reply_tool_text(arena, out, id, combined.data != NULL ? combined.data : "", combined.len, 1);
    return;
  }
  mcp_reply_tool_text(arena, out, id, qbuf != NULL ? qbuf : "", qlen, qrc != 0);
  free(qbuf);
}

static void mcp_tool_query(const McpConfig *cfg, Arena *arena, const JsonValue *id,
                           const JsonValue *args, FmtBuf *out) {
  const JsonValue *form = NULL;
  const JsonValue *arg = NULL;
  const char *err = NULL;
  if (!mcp_check_allowed_keys(args, "form", "arg")) {
    mcp_reply_tool_err_cstr(arena, out, id, "unknown argument");
    return;
  }
  if (!mcp_req_string(args, "form", MCP_LINE_MAX, &form, &err)) {
    mcp_reply_tool_err_cstr(arena, out, id, err);
    return;
  }
  if (!query_form_known(form->text)) {
    mcp_reply_tool_err_cstr(arena, out, id, "unknown query form");
    return;
  }
  if (jsonin_get(args, "arg") == NULL) {
    if (query_form_optional_arg(form->text)) {
      mcp_run_query_tool(cfg, arena, id, form->text, NULL, out);
      return;
    }
    mcp_reply_tool_err_cstr(arena, out, id, "missing required argument");
    return;
  }
  if (!mcp_req_string(args, "arg", MCP_LINE_MAX, &arg, &err)) {
    mcp_reply_tool_err_cstr(arena, out, id, err);
    return;
  }
  mcp_run_query_tool(cfg, arena, id, form->text, arg->text, out);
}

static void mcp_tool_hash_form(const McpConfig *cfg, Arena *arena, const JsonValue *id,
                               const JsonValue *args, const char *form, FmtBuf *out) {
  const JsonValue *hash = NULL;
  const char *err = NULL;
  if (!mcp_check_allowed_keys(args, "hash", NULL)) {
    mcp_reply_tool_err_cstr(arena, out, id, "unknown argument");
    return;
  }
  if (!mcp_req_string(args, "hash", MCP_LINE_MAX, &hash, &err)) {
    mcp_reply_tool_err_cstr(arena, out, id, err);
    return;
  }
  mcp_run_query_tool(cfg, arena, id, form, hash->text, out);
}

static void mcp_tool_find_sig(const McpConfig *cfg, Arena *arena, const JsonValue *id,
                              const JsonValue *args, FmtBuf *out) {
  const JsonValue *sig = NULL;
  const char *err = NULL;
  if (!mcp_check_allowed_keys(args, "signature", NULL)) {
    mcp_reply_tool_err_cstr(arena, out, id, "unknown argument");
    return;
  }
  if (!mcp_req_string(args, "signature", MCP_LINE_MAX, &sig, &err)) {
    mcp_reply_tool_err_cstr(arena, out, id, err);
    return;
  }
  mcp_run_query_tool(cfg, arena, id, "find-by-signature", sig->text, out);
}

static void mcp_handle_tools_call(const McpConfig *cfg, Arena *arena, const JsonValue *id,
                                  const JsonValue *params, FmtBuf *out) {
  const JsonValue *name;
  const JsonValue *args;
  if (params == NULL) {
    mcp_reply_error(arena, out, id, -32602, "missing params");
    return;
  }
  name = jsonin_get(params, "name");
  if (name == NULL || name->kind != JSON_STRING || jsonin_has_nul(name)) {
    mcp_reply_error(arena, out, id, -32602, "invalid tool name");
    return;
  }
  args = jsonin_get(params, "arguments");
  if (args != NULL && args->kind != JSON_OBJECT) {
    mcp_reply_error(arena, out, id, -32602, "arguments must be an object");
    return;
  }
  if (mcp_str_eq(name, "check")) {
    mcp_tool_check(cfg, arena, id, args, out);
  } else if (mcp_str_eq(name, "fmt")) {
    mcp_tool_fmt(arena, id, args, out);
  } else if (mcp_str_eq(name, "query")) {
    mcp_tool_query(cfg, arena, id, args, out);
  } else if (mcp_str_eq(name, "callers")) {
    mcp_tool_hash_form(cfg, arena, id, args, "callers", out);
  } else if (mcp_str_eq(name, "dependents")) {
    mcp_tool_hash_form(cfg, arena, id, args, "dependents", out);
  } else if (mcp_str_eq(name, "type")) {
    mcp_tool_hash_form(cfg, arena, id, args, "type", out);
  } else if (mcp_str_eq(name, "find_by_signature")) {
    mcp_tool_find_sig(cfg, arena, id, args, out);
  } else {
    mcp_reply_error(arena, out, id, -32602, "unknown tool");
  }
}

/* Processes one line. Sets *has_reply to 1 if OUT should be written. */
static void mcp_dispatch_line(const McpConfig *cfg, Arena *arena, const char *line, size_t len,
                              FmtBuf *out, int *has_reply) {
  const JsonValue *root = NULL;
  const JsonValue *jrpc;
  const JsonValue *method;
  const JsonValue *id;
  const JsonValue *params;
  JsonStatus st;
  *has_reply = 0;
  st = jsonin_parse(arena, line, len, &root);
  switch (st) {
    case JSONIN_OK:
      break;
    case JSONIN_SYNTAX:
      *has_reply = 1;
      mcp_reply_error(arena, out, NULL, -32700, "parse error");
      return;
    case JSONIN_DEPTH:
      *has_reply = 1;
      mcp_reply_error(arena, out, NULL, -32700, "json nesting exceeds 32");
      return;
    case JSONIN_UTF8:
      *has_reply = 1;
      mcp_reply_error(arena, out, NULL, -32700, "invalid utf-8 in json");
      return;
    case JSONIN_DUP_KEY:
      *has_reply = 1;
      mcp_reply_error(arena, out, NULL, -32700, "duplicate key in json object");
      return;
    case JSONIN_OOM:
      *has_reply = 1;
      mcp_reply_error(arena, out, NULL, -32603, "out of memory");
      return;
  }
  if (root->kind != JSON_OBJECT) {
    *has_reply = 1;
    mcp_reply_error(arena, out, NULL, -32600, "invalid request");
    return;
  }
  jrpc = jsonin_get(root, "jsonrpc");
  if (!mcp_str_eq(jrpc, "2.0")) {
    *has_reply = 1;
    mcp_reply_error(arena, out, NULL, -32600, "invalid jsonrpc version");
    return;
  }
  method = jsonin_get(root, "method");
  id = jsonin_get(root, "id");
  if (method == NULL && (jsonin_get(root, "result") != NULL || jsonin_get(root, "error") != NULL)) {
    return;
  }
  if (id != NULL && id->kind != JSON_STRING && id->kind != JSON_NUMBER) {
    *has_reply = 1;
    mcp_reply_error(arena, out, NULL, -32600, "invalid request id");
    return;
  }
  if (method == NULL || method->kind != JSON_STRING) {
    *has_reply = 1;
    mcp_reply_error(arena, out, id, -32600, "invalid method");
    return;
  }
  if (id == NULL) {
    /* Notification: never send a reply. */
    return;
  }
  *has_reply = 1;
  params = jsonin_get(root, "params");
  if (params != NULL && params->kind != JSON_OBJECT) {
    mcp_reply_error(arena, out, id, -32602, "params must be an object");
    return;
  }
  if (mcp_str_eq(method, "initialize")) {
    mcp_handle_initialize(arena, out, id, params);
  } else if (mcp_str_eq(method, "ping")) {
    mcp_reply_result_raw(arena, out, id, "{}");
  } else if (mcp_str_eq(method, "tools/list")) {
    mcp_reply_result_raw(arena, out, id, MCP_TOOLS_LIST_JSON);
  } else if (mcp_str_eq(method, "tools/call")) {
    mcp_handle_tools_call(cfg, arena, id, params, out);
  } else {
    mcp_reply_error(arena, out, id, -32601, "method not found");
  }
}

static int mcp_write_raw(FILE *out, const char *data, size_t len) {
  if (len > 0u && fwrite(data, 1u, len, out) != len) return 0;
  return fflush(out) == 0;
}

static int mcp_write_line(FILE *out, const FmtBuf *buf) {
  if (buf->failed) {
    return mcp_write_raw(out, MCP_ERR_INTERNAL_FALLBACK, sizeof MCP_ERR_INTERNAL_FALLBACK - 1u);
  }
  if (buf->len > 0u && fwrite(buf->data, 1u, buf->len, out) != buf->len) return 0;
  if (fputc('\n', out) == EOF) return 0;
  return fflush(out) == 0;
}

int mcp_serve(const McpConfig *cfg, FILE *in, FILE *out) {
  char *line_buf;
  if (cfg == NULL || in == NULL || out == NULL) return 2;
  line_buf = malloc(MCP_LINE_MAX + 1u);
  if (line_buf == NULL) return 2;
  for (;;) {
    size_t len = 0u;
    int too_long = 0;
    int eof_hit = 0;
    int ch;
    while ((ch = getc(in)) != EOF) {
      if (ch == '\n') break;
      if (too_long) continue;
      if (len >= MCP_LINE_MAX) {
        too_long = 1;
        continue;
      }
      line_buf[len++] = (char)ch;
    }
    if (ch == EOF) {
      if (ferror(in)) {
        free(line_buf);
        return 2;
      }
      eof_hit = 1;
    }
    if (too_long) {
      if (!mcp_write_raw(out, MCP_ERR_LINE_TOO_LONG, sizeof MCP_ERR_LINE_TOO_LONG - 1u)) {
        free(line_buf);
        return 2;
      }
      if (eof_hit) break;
      continue;
    }
    if (eof_hit && len == 0u) break;
    if (len > 0u && line_buf[len - 1u] == '\r') len--;
    if (len > 0u) {
      Arena arena;
      FmtBuf reply;
      int has_reply = 0;
      line_buf[len] = '\0';
      arena_init(&arena, MCP_ARENA_BYTES);
      fmt_buf_init(&reply, &arena);
      mcp_dispatch_line(cfg, &arena, line_buf, len, &reply, &has_reply);
      if (has_reply && !mcp_write_line(out, &reply)) {
        arena_release(&arena);
        free(line_buf);
        return 2;
      }
      arena_release(&arena);
    }
    if (eof_hit) break;
  }
  free(line_buf);
  return 0;
}
