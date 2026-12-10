/* MCP server and RFC 8259 JSON parser test tool (S10 U4, Q-S10-4 (a)).
 *
 * Modes:
 *   mcptool unit                      run jsonin parser unit table
 *   mcptool serve LANGC DB MISSING_DB run end-to-end stdio MCP tests
 */
#define _POSIX_C_SOURCE 200809L

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "jsonin.h"

#define MCPTOOL_ARENA_BYTES ((size_t)4 << 20)
#define MCPTOOL_BIG_LINE ((size_t)1 << 20)

static unsigned int g_fail = 0u;
static unsigned int g_requests = 0u;
static unsigned int g_tool_calls = 0u;
static unsigned int g_error_checks = 0u;

static void check_cond(int cond, const char *label) {
  if (!cond) {
    fprintf(stderr, "FAIL mcptool: %s\n", label);
    g_fail++;
  }
}

static int val_str_eq(const JsonValue *v, const char *s) {
  size_t n;
  if (v == NULL || v->kind != JSON_STRING || s == NULL) return 0;
  n = strlen(s);
  return v->len == n && (n == 0u || memcmp(v->text, s, n) == 0);
}

static int val_num_eq(const JsonValue *v, const char *s) {
  size_t n;
  if (v == NULL || v->kind != JSON_NUMBER || s == NULL) return 0;
  n = strlen(s);
  return v->len == n && (n == 0u || memcmp(v->text, s, n) == 0);
}

static int str_contains(const JsonValue *v, const char *needle) {
  if (v == NULL || v->kind != JSON_STRING || needle == NULL) return 0;
  return strstr(v->text, needle) != NULL;
}

static JsonStatus parse_cstr(Arena *arena, const char *s, const JsonValue **out) {
  return jsonin_parse(arena, s, strlen(s), out);
}

/* Unit mode: RFC 8259 jsonin parser table. */

static int run_unit(void) {
  static const struct {
    const char *label;
    const char *input;
    JsonKind kind;
    const char *text;
  } OK_CASES[] = {
    {"null", "null", JSON_NULL, NULL},
    {"false", "false", JSON_FALSE, NULL},
    {"true", "true", JSON_TRUE, NULL},
    {"ws-num", " \t\r\n 42 \n ", JSON_NUMBER, "42"},
    {"neg-zero", "-0", JSON_NUMBER, "-0"},
    {"frac-exp", "-123.45e-6", JSON_NUMBER, "-123.45e-6"},
    {"upper-exp", "1E+10", JSON_NUMBER, "1E+10"},
    {"empty-str", "\"\"", JSON_STRING, ""},
    {"simple-str", "\"hello\"", JSON_STRING, "hello"},
    {"escapes", "\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"", JSON_STRING, "\"\\/\b\f\n\r\t"},
    {"u-bmp", "\"\\u0041\\u00e9\\u20AC\"", JSON_STRING, "A\xC3\xA9\xE2\x82\xAC"},
    {"u-surrogate", "\"\\uD83D\\uDE00\"", JSON_STRING, "\xF0\x9F\x98\x80"},
    {"raw-utf8", "\"\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\"", JSON_STRING, "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"},
    {"empty-arr", "[]", JSON_ARRAY, NULL},
    {"empty-obj", "{}", JSON_OBJECT, NULL},
  };
  static const struct {
    const char *label;
    const char *input;
    JsonStatus want;
  } BAD_CASES[] = {
    {"empty", "", JSONIN_SYNTAX},
    {"ws-only", "   \t\r\n  ", JSONIN_SYNTAX},
    {"trailing-num", "1 2", JSONIN_SYNTAX},
    {"trailing-obj", "{}[]", JSONIN_SYNTAX},
    {"raw-lf", "\"a\nb\"", JSONIN_SYNTAX},
    {"raw-tab", "\"a\tb\"", JSONIN_SYNTAX},
    {"bad-esc", "\"\\q\"", JSONIN_SYNTAX},
    {"short-u", "\"\\u123\"", JSONIN_SYNTAX},
    {"bad-u-hex", "\"\\u123G\"", JSONIN_SYNTAX},
    {"unterm-str", "\"abc", JSONIN_SYNTAX},
    {"lead-zero", "01", JSONIN_SYNTAX},
    {"neg-lead-zero", "-01", JSONIN_SYNTAX},
    {"double-zero", "00", JSONIN_SYNTAX},
    {"lead-plus", "+1", JSONIN_SYNTAX},
    {"lead-dot", ".5", JSONIN_SYNTAX},
    {"trail-dot", "1.", JSONIN_SYNTAX},
    {"bad-exp1", "1e", JSONIN_SYNTAX},
    {"bad-exp2", "1e+", JSONIN_SYNTAX},
    {"bare-minus", "-", JSONIN_SYNTAX},
    {"nan-word", "NaN", JSONIN_SYNTAX},
    {"trail-comma-arr", "[1,]", JSONIN_SYNTAX},
    {"trail-comma-obj", "{\"a\":1,}", JSONIN_SYNTAX},
    {"non-str-key", "{1:2}", JSONIN_SYNTAX},
    {"missing-colon", "{\"a\" 1}", JSONIN_SYNTAX},
    {"overlong-2", "\"\xC0\xAF\"", JSONIN_UTF8},
    {"overlong-3", "\"\xE0\x80\xAF\"", JSONIN_UTF8},
    {"overlong-4", "\"\xF0\x80\x80\xAF\"", JSONIN_UTF8},
    {"raw-surrogate", "\"\xED\xA0\x80\"", JSONIN_UTF8},
    {"above-10ffff", "\"\xF4\x90\x80\x80\"", JSONIN_UTF8},
    {"invalid-lead", "\"\xF5\x80\x80\x80\"", JSONIN_UTF8},
    {"cut-2", "\"\xC3\"", JSONIN_UTF8},
    {"cut-3", "\"\xE2\x82\"", JSONIN_UTF8},
    {"cut-4", "\"\xF0\x9F\x98\"", JSONIN_UTF8},
    {"lone-cont", "\"\x80\"", JSONIN_UTF8},
    {"lone-hi-esc", "\"\\uD800\"", JSONIN_UTF8},
    {"lone-hi-next", "\"\\uD800a\"", JSONIN_UTF8},
    {"lone-hi-bmp", "\"\\uD800\\u0041\"", JSONIN_UTF8},
    {"lone-lo-esc", "\"\\uDC00\"", JSONIN_UTF8},
    {"rev-surrogate", "\"\\uDC00\\uD800\"", JSONIN_UTF8},
    {"dup-key", "{\"a\":1,\"a\":2}", JSONIN_DUP_KEY},
    {"dup-key-esc", "{\"a\":1,\"\\u0061\":2}", JSONIN_DUP_KEY},
    {"dup-key-nul", "{\"a\\u0000x\":1,\"a\\u0000x\":2}", JSONIN_DUP_KEY},
  };
  Arena arena;
  size_t i;
  const JsonValue *v = NULL;
  JsonStatus st;

  arena_init(&arena, MCPTOOL_ARENA_BYTES);
  for (i = 0u; i < sizeof OK_CASES / sizeof OK_CASES[0]; i++) {
    st = parse_cstr(&arena, OK_CASES[i].input, &v);
    check_cond(st == JSONIN_OK && v != NULL && v->kind == OK_CASES[i].kind, OK_CASES[i].label);
    if (st == JSONIN_OK && v != NULL && OK_CASES[i].text != NULL) {
      size_t want_len = strlen(OK_CASES[i].text);
      check_cond(v->len == want_len && memcmp(v->text, OK_CASES[i].text, want_len) == 0, OK_CASES[i].label);
    }
  }
  for (i = 0u; i < sizeof BAD_CASES / sizeof BAD_CASES[0]; i++) {
    st = parse_cstr(&arena, BAD_CASES[i].input, &v);
    check_cond(st == BAD_CASES[i].want, BAD_CASES[i].label);
  }

  /* Raw NUL byte in string is refused as syntax (< 0x20). */
  {
    const char raw_nul[5] = {'"', 'a', '\0', 'b', '"'};
    st = jsonin_parse(&arena, raw_nul, 5u, &v);
    check_cond(st == JSONIN_SYNTAX, "raw-nul-in-string");
  }

  /* Escaped \u0000 is accepted and detected by jsonin_has_nul. */
  st = parse_cstr(&arena, "\"a\\u0000b\"", &v);
  check_cond(st == JSONIN_OK && v != NULL && v->kind == JSON_STRING && v->len == 3u
             && v->text[0] == 'a' && v->text[1] == '\0' && v->text[2] == 'b'
             && jsonin_has_nul(v) == 1, "escaped-nul");

  st = parse_cstr(&arena, "\"abc\"", &v);
  check_cond(st == JSONIN_OK && jsonin_has_nul(v) == 0, "no-nul");

  /* Distinct keys with embedded NUL do not collide, and jsonin_get respects length. */
  st = parse_cstr(&arena, "{\"a\\u0000x\":1,\"a\\u0000y\":2,\"a\":3}", &v);
  check_cond(st == JSONIN_OK && v != NULL && v->count == 3u
             && val_num_eq(jsonin_get(v, "a"), "3")
             && jsonin_get(v, "missing") == NULL, "obj-nul-keys");
  check_cond(jsonin_get(NULL, "a") == NULL, "get-null");

  /* Depth 32 accepted, depth 33 refused (arrays and objects). */
  {
    char d32[66];
    char d33[68];
    memset(d32, '[', 32u);
    memset(d32 + 32u, ']', 32u);
    d32[64] = '\0';
    st = parse_cstr(&arena, d32, &v);
    check_cond(st == JSONIN_OK, "depth-32-arr");

    memset(d33, '[', 33u);
    memset(d33 + 33u, ']', 33u);
    d33[66] = '\0';
    st = parse_cstr(&arena, d33, &v);
    check_cond(st == JSONIN_DEPTH, "depth-33-arr");
  }
  {
    char o32[256];
    char o33[256];
    size_t p = 0u;
    for (i = 0u; i < 32u; i++) {
      memcpy(o32 + p, "{\"a\":", 5u);
      p += 5u;
    }
    o32[p++] = '1';
    for (i = 0u; i < 32u; i++) o32[p++] = '}';
    o32[p] = '\0';
    st = parse_cstr(&arena, o32, &v);
    check_cond(st == JSONIN_OK, "depth-32-obj");

    p = 0u;
    for (i = 0u; i < 33u; i++) {
      memcpy(o33 + p, "{\"a\":", 5u);
      p += 5u;
    }
    o33[p++] = '1';
    for (i = 0u; i < 33u; i++) o33[p++] = '}';
    o33[p] = '\0';
    st = parse_cstr(&arena, o33, &v);
    check_cond(st == JSONIN_DEPTH, "depth-33-obj");
  }

  /* Large object (> 16 keys) exercises hash-table duplicate-key detection. */
  {
    char *big_obj = malloc(8192u);
    check_cond(big_obj != NULL, "alloc-big-obj");
    if (big_obj != NULL) {
      size_t p = 0u;
      int n;
      big_obj[p++] = '{';
      for (i = 0u; i < 256u; i++) {
        n = snprintf(big_obj + p, 8192u - p, "%s\"k%u\":%u", i == 0u ? "" : ",", (unsigned)i, (unsigned)i);
        if (n > 0) p += (size_t)n;
      }
      big_obj[p++] = '}';
      big_obj[p] = '\0';
      st = jsonin_parse(&arena, big_obj, p, &v);
      check_cond(st == JSONIN_OK && v != NULL && v->kind == JSON_OBJECT && v->count == 256u
                 && val_num_eq(jsonin_get(v, "k0"), "0")
                 && val_num_eq(jsonin_get(v, "k255"), "255"), "large-obj-ok");
      p--;
      n = snprintf(big_obj + p, 8192u - p, ",\"k0\":999}");
      if (n > 0) p += (size_t)n;
      st = jsonin_parse(&arena, big_obj, p, &v);
      check_cond(st == JSONIN_DUP_KEY, "large-obj-dup-first");
      p = 0u;
      big_obj[p++] = '{';
      for (i = 0u; i < 256u; i++) {
        n = snprintf(big_obj + p, 8192u - p, "%s\"k%u\":%u", i == 0u ? "" : ",", (unsigned)i, (unsigned)i);
        if (n > 0) p += (size_t)n;
      }
      n = snprintf(big_obj + p, 8192u - p, ",\"k255\":999}");
      if (n > 0) p += (size_t)n;
      st = jsonin_parse(&arena, big_obj, p, &v);
      check_cond(st == JSONIN_DUP_KEY, "large-obj-dup-last");
      free(big_obj);
    }
  }

  /* OOM refusal on tight arena. */
  {
    Arena tiny;
    arena_init(&tiny, 16u);
    st = parse_cstr(&tiny, "{\"a\":\"hello world\",\"b\":[1,2,3]}", &v);
    check_cond(st == JSONIN_OOM, "oom-refusal");
    arena_release(&tiny);
  }

  arena_release(&arena);
  if (g_fail == 0u) puts("mcptool unit: ok");
  return g_fail == 0u ? 0 : 1;
}

/* Serve mode: stdio subprocess harness. */

typedef struct {
  pid_t pid;
  FILE *to_srv;
  FILE *from_srv;
} McpProc;

static int proc_start(McpProc *p, char *langc, char *db_path) {
  int in_pipe[2];
  int out_pipe[2];
  pid_t pid;
  memset(p, 0, sizeof *p);
  if (pipe(in_pipe) != 0) return 0;
  if (pipe(out_pipe) != 0) {
    close(in_pipe[0]);
    close(in_pipe[1]);
    return 0;
  }
  pid = fork();
  if (pid < 0) {
    close(in_pipe[0]);
    close(in_pipe[1]);
    close(out_pipe[0]);
    close(out_pipe[1]);
    return 0;
  }
  if (pid == 0) {
    char flag_db[] = "--db";
    char cmd_mcp[] = "mcp";
    char *argv[5];
    dup2(in_pipe[0], STDIN_FILENO);
    dup2(out_pipe[1], STDOUT_FILENO);
    close(in_pipe[0]);
    close(in_pipe[1]);
    close(out_pipe[0]);
    close(out_pipe[1]);
    argv[0] = langc;
    argv[1] = flag_db;
    argv[2] = db_path;
    argv[3] = cmd_mcp;
    argv[4] = NULL;
    execv(langc, argv);
    _exit(127);
  }
  close(in_pipe[0]);
  close(out_pipe[1]);
  p->pid = pid;
  p->to_srv = fdopen(in_pipe[1], "wb");
  p->from_srv = fdopen(out_pipe[0], "rb");
  if (p->to_srv == NULL || p->from_srv == NULL) {
    if (p->to_srv != NULL) fclose(p->to_srv); else close(in_pipe[1]);
    if (p->from_srv != NULL) fclose(p->from_srv); else close(out_pipe[0]);
    waitpid(pid, NULL, 0);
    return 0;
  }
  return 1;
}

static int proc_close_wait(McpProc *p, int *exit_code) {
  int status = 0;
  if (p->to_srv != NULL) {
    fclose(p->to_srv);
    p->to_srv = NULL;
  }
  if (p->from_srv != NULL) {
    fclose(p->from_srv);
    p->from_srv = NULL;
  }
  if (waitpid(p->pid, &status, 0) < 0) return 0;
  if (!WIFEXITED(status)) return 0;
  *exit_code = WEXITSTATUS(status);
  return 1;
}

/* Reads one newline-terminated line into ARENA. Returns 1 on line, 0 on EOF. */
static int read_reply_line(FILE *f, Arena *arena, const char **out_line, size_t *out_len) {
  size_t cap = 4096u;
  size_t len = 0u;
  char *buf = malloc(cap);
  int ch;
  char *copy;
  if (buf == NULL) return 0;
  while ((ch = getc(f)) != EOF) {
    if (ch == '\n') break;
    if (len + 1u >= cap) {
      char *grown;
      cap *= 2u;
      grown = realloc(buf, cap);
      if (grown == NULL) {
        free(buf);
        return 0;
      }
      buf = grown;
    }
    buf[len++] = (char)ch;
  }
  if (ch == EOF && len == 0u) {
    free(buf);
    return 0;
  }
  copy = arena_strndup(arena, buf, len);
  free(buf);
  if (copy == NULL) return 0;
  *out_line = copy;
  *out_len = len;
  return 1;
}

static const JsonValue *send_recv(McpProc *p, Arena *arena, const char *req, const char *label) {
  const char *line = NULL;
  size_t len = 0u;
  const JsonValue *root = NULL;
  size_t rlen = strlen(req);
  g_requests++;
  if (fwrite(req, 1u, rlen, p->to_srv) != rlen || fputc('\n', p->to_srv) == EOF || fflush(p->to_srv) != 0) {
    check_cond(0, label);
    return NULL;
  }
  if (!read_reply_line(p->from_srv, arena, &line, &len)) {
    check_cond(0, label);
    return NULL;
  }
  if (jsonin_parse(arena, line, len, &root) != JSONIN_OK || root == NULL || root->kind != JSON_OBJECT) {
    fprintf(stderr, "FAIL mcptool (%s): bad reply json: %s\n", label, line);
    g_fail++;
    return NULL;
  }
  check_cond(val_str_eq(jsonin_get(root, "jsonrpc"), "2.0"), label);
  return root;
}

static const JsonValue *expect_tool_result(const JsonValue *reply, int want_err, const char *label) {
  const JsonValue *res;
  const JsonValue *content;
  const JsonValue *item;
  const JsonValue *is_err;
  const JsonValue *text;
  g_tool_calls++;
  if (want_err) g_error_checks++;
  if (reply == NULL) return NULL;
  res = jsonin_get(reply, "result");
  if (res == NULL || res->kind != JSON_OBJECT) {
    check_cond(0, label);
    return NULL;
  }
  is_err = jsonin_get(res, "isError");
  check_cond(is_err != NULL && is_err->kind == (want_err ? JSON_TRUE : JSON_FALSE), label);
  content = jsonin_get(res, "content");
  if (content == NULL || content->kind != JSON_ARRAY || content->count != 1u || content->first == NULL) {
    check_cond(0, label);
    return NULL;
  }
  item = content->first;
  check_cond(item->kind == JSON_OBJECT && val_str_eq(jsonin_get(item, "type"), "text"), label);
  text = jsonin_get(item, "text");
  check_cond(text != NULL && text->kind == JSON_STRING, label);
  return text;
}

static void expect_proto_error(const JsonValue *reply, const char *want_code, const char *label) {
  const JsonValue *err;
  g_error_checks++;
  if (reply == NULL) return;
  err = jsonin_get(reply, "error");
  check_cond(err != NULL && err->kind == JSON_OBJECT
             && val_num_eq(jsonin_get(err, "code"), want_code)
             && jsonin_get(err, "message") != NULL
             && jsonin_get(err, "message")->kind == JSON_STRING, label);
}

static int run_serve(char *langc, char *db_path, char *missing_db) {
  McpProc srv;
  Arena arena;
  const JsonValue *r;
  const JsonValue *txt;
  char h_bit[65];
  char h_a1[65];
  char th_bit[65];
  char req_buf[1024];
  int exit_code = -1;

  memset(h_bit, 0, sizeof h_bit);
  memset(h_a1, 0, sizeof h_a1);
  memset(th_bit, 0, sizeof th_bit);

  arena_init(&arena, MCPTOOL_ARENA_BYTES);
  if (!proc_start(&srv, langc, db_path)) {
    fprintf(stderr, "FAIL mcptool: cannot start %s\n", langc);
    arena_release(&arena);
    return 1;
  }

  /* 1. Stateless: ping and tool call work before initialize. */
  r = send_recv(&srv, &arena, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}", "ping-pre-init");
  check_cond(r != NULL && val_num_eq(jsonin_get(r, "id"), "1")
             && jsonin_get(r, "result") != NULL && jsonin_get(r, "result")->kind == JSON_OBJECT, "ping-pre-init");

  /* Embedded NUL in string request id is JSON-escaped cleanly. */
  r = send_recv(&srv, &arena, "{\"jsonrpc\":\"2.0\",\"id\":\"a\\u0000b\",\"method\":\"ping\"}", "ping-nul-id");
  {
    const JsonValue *rid = r != NULL ? jsonin_get(r, "id") : NULL;
    check_cond(rid != NULL && rid->kind == JSON_STRING && rid->len == 3u
               && rid->text[0] == 'a' && rid->text[1] == '\0' && rid->text[2] == 'b', "ping-nul-id");
  }

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":\"pre\",\"method\":\"tools/call\","
                "\"params\":{\"name\":\"check\",\"arguments\":{\"source\":\"def v : Size := sz0\"}}}",
                "check-pre-init");
  txt = expect_tool_result(r, 0, "check-pre-init");
  check_cond(str_contains(txt, "\"schema\":\"graft-check-v1\"") && str_contains(txt, "\"ok\":true"), "check-pre-init-ok");

  /* 2. Lifecycle: 4 supported protocolVersion values + fallback. */
  {
    static const struct {
      const char *req_ver;
      const char *want_ver;
      const char *label;
    } VERS[] = {
      {"2025-11-25", "2025-11-25", "init-2025-11-25"},
      {"2025-06-18", "2025-06-18", "init-2025-06-18"},
      {"2025-03-26", "2025-03-26", "init-2025-03-26"},
      {"2024-11-05", "2024-11-05", "init-2024-11-05"},
      {"2099-01-01", "2025-11-25", "init-fallback"},
    };
    size_t i;
    for (i = 0u; i < sizeof VERS / sizeof VERS[0]; i++) {
      const JsonValue *res;
      const JsonValue *caps;
      const JsonValue *tools;
      const JsonValue *info;
      snprintf(req_buf, sizeof req_buf,
               "{\"jsonrpc\":\"2.0\",\"id\":\"v%u\",\"method\":\"initialize\","
               "\"params\":{\"protocolVersion\":\"%s\",\"capabilities\":{},\"clientInfo\":{\"name\":\"t\",\"version\":\"1\"}}}",
               (unsigned)i, VERS[i].req_ver);
      r = send_recv(&srv, &arena, req_buf, VERS[i].label);
      res = r != NULL ? jsonin_get(r, "result") : NULL;
      caps = jsonin_get(res, "capabilities");
      tools = jsonin_get(caps, "tools");
      info = jsonin_get(res, "serverInfo");
      check_cond(res != NULL
                 && val_str_eq(jsonin_get(res, "protocolVersion"), VERS[i].want_ver)
                 && jsonin_get(tools, "listChanged") != NULL
                 && jsonin_get(tools, "listChanged")->kind == JSON_FALSE
                 && val_str_eq(jsonin_get(info, "name"), "graft-langc")
                 && val_str_eq(jsonin_get(info, "version"), "0.12.0"),
                 VERS[i].label);
    }
  }

  /* 3. Empty lines, notifications, and client responses produce NO reply. */
  fputs("\n\r\n", srv.to_srv);
  fputs("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n", srv.to_srv);
  fputs("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/other\",\"params\":{\"a\":1}}\n", srv.to_srv);
  fputs("{\"jsonrpc\":\"2.0\",\"id\":999,\"result\":{}}\n", srv.to_srv);
  fflush(srv.to_srv);
  r = send_recv(&srv, &arena, "{\"jsonrpc\":\"2.0\",\"id\":\"after-notif\",\"method\":\"ping\"}", "after-notif-ping");
  check_cond(r != NULL && val_str_eq(jsonin_get(r, "id"), "after-notif")
             && jsonin_get(r, "result") != NULL, "notif-no-reply");

  /* 4. tools/list exact order, 7 names, schemas, readOnlyHint, no nextCursor. */
  r = send_recv(&srv, &arena, "{\"jsonrpc\":\"2.0\",\"id\":10,\"method\":\"tools/list\",\"params\":{\"cursor\":\"ignored\"}}", "tools-list");
  {
    static const char *const NAMES[7] = {
      "check", "fmt", "query", "callers", "dependents", "type", "find_by_signature"
    };
    const JsonValue *res = r != NULL ? jsonin_get(r, "result") : NULL;
    const JsonValue *tools = jsonin_get(res, "tools");
    const JsonValue *item;
    size_t i = 0u;
    check_cond(res != NULL && jsonin_get(res, "nextCursor") == NULL
               && tools != NULL && tools->kind == JSON_ARRAY && tools->count == 7u, "tools-list-count");
    for (item = tools != NULL ? tools->first : NULL; item != NULL && i < 7u; item = item->next, i++) {
      const JsonValue *ann = jsonin_get(item, "annotations");
      const JsonValue *sch = jsonin_get(item, "inputSchema");
      check_cond(val_str_eq(jsonin_get(item, "name"), NAMES[i])
                 && jsonin_get(item, "description") != NULL
                 && ann != NULL && jsonin_get(ann, "readOnlyHint") != NULL
                 && jsonin_get(ann, "readOnlyHint")->kind == JSON_TRUE
                 && sch != NULL && jsonin_get(sch, "additionalProperties") != NULL
                 && jsonin_get(sch, "additionalProperties")->kind == JSON_FALSE,
                 NAMES[i]);
    }
  }

  /* 5. All 7 tools OK. */
  /* check (kit true accepts kit List; guest false refuses with REFUSE_CELL) */
  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"check\",\"arguments\":{\"source\":\"def xs : List Nat := nil\",\"kit\":true}}}",
                "tool-check-kit-ok");
  txt = expect_tool_result(r, 0, "tool-check-kit-ok");
  check_cond(txt != NULL && str_contains(txt, "\"schema\":\"graft-check-v1\"")
             && str_contains(txt, "\"ok\":true")
             && (txt->len == 0u || txt->text[txt->len - 1u] != '\n'), "tool-check-kit-text");

  /* fmt ok */
  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":12,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"fmt\",\"arguments\":{\"source\":\"def  v : Nat :=  1\\n\"}}}",
                "tool-fmt-ok");
  txt = expect_tool_result(r, 0, "tool-fmt-ok");
  check_cond(val_str_eq(txt, "def v : Nat :=\n  1\n"), "tool-fmt-ok-text");

  /* query ok: lookup Bit and a1 hashes + history with omitted arg */
  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":13,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"query\",\"arguments\":{\"form\":\"name\",\"arg\":\"Bit\"}}}",
                "tool-query-bit");
  txt = expect_tool_result(r, 0, "tool-query-bit");
  if (txt != NULL) {
    const JsonValue *parsed = NULL;
    const JsonValue *hv;
    if (jsonin_parse(&arena, txt->text, txt->len, &parsed) == JSONIN_OK
        && (hv = jsonin_get(parsed, "hash")) != NULL && hv->kind == JSON_STRING && hv->len == 64u) {
      memcpy(h_bit, hv->text, 64u);
    }
  }
  check_cond(strlen(h_bit) == 64u, "tool-query-bit-hash");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":14,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"query\",\"arguments\":{\"form\":\"name\",\"arg\":\"a1\"}}}",
                "tool-query-a1");
  txt = expect_tool_result(r, 0, "tool-query-a1");
  if (txt != NULL) {
    const JsonValue *parsed = NULL;
    const JsonValue *hv;
    if (jsonin_parse(&arena, txt->text, txt->len, &parsed) == JSONIN_OK
        && (hv = jsonin_get(parsed, "hash")) != NULL && hv->kind == JSON_STRING && hv->len == 64u) {
      memcpy(h_a1, hv->text, 64u);
    }
  }
  check_cond(strlen(h_a1) == 64u, "tool-query-a1-hash");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":140,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"query\",\"arguments\":{\"form\":\"history\"}}}",
                "tool-query-history-no-arg");
  txt = expect_tool_result(r, 0, "tool-query-history-no-arg");
  check_cond(str_contains(txt, "\"root\":"), "tool-query-history-text");

  /* callers ok */
  snprintf(req_buf, sizeof req_buf,
           "{\"jsonrpc\":\"2.0\",\"id\":15,\"method\":\"tools/call\","
           "\"params\":{\"name\":\"callers\",\"arguments\":{\"hash\":\"%s\"}}}", h_bit);
  r = send_recv(&srv, &arena, req_buf, "tool-callers-ok");
  txt = expect_tool_result(r, 0, "tool-callers-ok");
  check_cond(str_contains(txt, "\"name\":\"pick\"") && str_contains(txt, "\"name\":\"swap\""), "tool-callers-text");

  /* dependents ok */
  snprintf(req_buf, sizeof req_buf,
           "{\"jsonrpc\":\"2.0\",\"id\":16,\"method\":\"tools/call\","
           "\"params\":{\"name\":\"dependents\",\"arguments\":{\"hash\":\"%s\"}}}", h_a1);
  r = send_recv(&srv, &arena, req_buf, "tool-dependents-ok");
  txt = expect_tool_result(r, 0, "tool-dependents-ok");
  check_cond(str_contains(txt, "\"name\":\"a2\"") && str_contains(txt, "\"name\":\"a3\"")
             && str_contains(txt, "\"name\":\"f2\""), "tool-dependents-text");

  /* type ok */
  snprintf(req_buf, sizeof req_buf,
           "{\"jsonrpc\":\"2.0\",\"id\":17,\"method\":\"tools/call\","
           "\"params\":{\"name\":\"type\",\"arguments\":{\"hash\":\"%s\"}}}", h_bit);
  r = send_recv(&srv, &arena, req_buf, "tool-type-ok");
  txt = expect_tool_result(r, 0, "tool-type-ok");
  if (txt != NULL) {
    const JsonValue *parsed = NULL;
    const JsonValue *tv;
    if (jsonin_parse(&arena, txt->text, txt->len, &parsed) == JSONIN_OK) {
      check_cond(val_str_eq(jsonin_get(parsed, "type_text"), "Type 0"), "tool-type-text");
      tv = jsonin_get(parsed, "type");
      if (tv != NULL && tv->kind == JSON_STRING && tv->len == 64u) memcpy(th_bit, tv->text, 64u);
    } else {
      check_cond(0, "tool-type-json");
    }
  }
  check_cond(strlen(th_bit) == 64u, "tool-type-hash");

  /* find_by_signature ok (text and hex match) */
  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":18,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"find_by_signature\",\"arguments\":{\"signature\":\"Type 0\"}}}",
                "tool-fbs-text-ok");
  txt = expect_tool_result(r, 0, "tool-fbs-text-ok");
  {
    const JsonValue *txt_hex;
    snprintf(req_buf, sizeof req_buf,
             "{\"jsonrpc\":\"2.0\",\"id\":19,\"method\":\"tools/call\","
             "\"params\":{\"name\":\"find_by_signature\",\"arguments\":{\"signature\":\"%s\"}}}", th_bit);
    r = send_recv(&srv, &arena, req_buf, "tool-fbs-hex-ok");
    txt_hex = expect_tool_result(r, 0, "tool-fbs-hex-ok");
    check_cond(txt != NULL && txt_hex != NULL && txt->len == txt_hex->len
               && memcmp(txt->text, txt_hex->text, txt->len) == 0
               && str_contains(txt, "\"name\":\"Bit\""), "tool-fbs-equal");
  }

  /* 6. Refusal (isError: true) for each of the 7 tools + arg validation. */
  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":20,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"check\",\"arguments\":{\"source\":\"def bad : Size := termKind\"}}}",
                "tool-check-refuse");
  txt = expect_tool_result(r, 1, "tool-check-refuse");
  check_cond(str_contains(txt, "\"ok\":false") && str_contains(txt, "TYPE_MISMATCH")
             && str_contains(txt, "\"line\":1,\"col\":1"), "tool-check-refuse-text");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":21,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"check\",\"arguments\":{\"source\":\"def v : Size := sz0\",\"extra\":1}}}",
                "tool-check-extra-arg");
  expect_tool_result(r, 1, "tool-check-extra-arg");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":22,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"check\",\"arguments\":{\"source\":\"a\\u0000b\"}}}",
                "tool-check-nul");
  txt = expect_tool_result(r, 1, "tool-check-nul");
  check_cond(str_contains(txt, "string argument contains NUL"), "tool-check-nul-msg");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":220,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"query\",\"arguments\":{\"form\":\"name\",\"arg\":\"Bit\\u0000smuggle\"}}}",
                "tool-query-nul-smuggle");
  txt = expect_tool_result(r, 1, "tool-query-nul-smuggle");
  check_cond(str_contains(txt, "string argument contains NUL"), "tool-query-nul-smuggle-msg");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":221,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"query\",\"arguments\":{\"form\":\"name\"}}}",
                "tool-query-missing-arg");
  txt = expect_tool_result(r, 1, "tool-query-missing-arg");
  check_cond(str_contains(txt, "missing required argument"), "tool-query-missing-arg-msg");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":23,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"fmt\",\"arguments\":{\"source\":\"def := 1\"}}}",
                "tool-fmt-refuse");
  txt = expect_tool_result(r, 1, "tool-fmt-refuse");
  check_cond(str_contains(txt, "PARSE_EXPECT") && str_contains(txt, "\"line\":1,\"col\":5"), "tool-fmt-refuse-text");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":24,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"query\",\"arguments\":{\"form\":\"bogus\",\"arg\":\"x\"}}}",
                "tool-query-refuse");
  txt = expect_tool_result(r, 1, "tool-query-refuse");
  check_cond(val_str_eq(txt, "unknown query form"), "tool-query-refuse-text");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":25,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"callers\",\"arguments\":{\"hash\":\"bad\"}}}",
                "tool-callers-refuse");
  txt = expect_tool_result(r, 1, "tool-callers-refuse");
  check_cond(str_contains(txt, "bad hash"), "tool-callers-refuse-text");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":26,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"dependents\",\"arguments\":{\"hash\":\"0000000000000000000000000000000000000000000000000000000000000000\"}}}",
                "tool-dependents-refuse");
  txt = expect_tool_result(r, 1, "tool-dependents-refuse");
  check_cond(str_contains(txt, "no def"), "tool-dependents-refuse-text");

  snprintf(req_buf, sizeof req_buf,
           "{\"jsonrpc\":\"2.0\",\"id\":27,\"method\":\"tools/call\","
           "\"params\":{\"name\":\"type\",\"arguments\":{\"hash\":\"%s\"}}}", th_bit);
  r = send_recv(&srv, &arena, req_buf, "tool-type-refuse");
  txt = expect_tool_result(r, 1, "tool-type-refuse");
  check_cond(str_contains(txt, "no type"), "tool-type-refuse-text");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":28,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"find_by_signature\",\"arguments\":{\"signature\":\"Nat) -> (Nat\"}}}",
                "tool-fbs-refuse");
  txt = expect_tool_result(r, 1, "tool-fbs-refuse");
  check_cond(str_contains(txt, "bad signature") && str_contains(txt, "QUERY_SIG"), "tool-fbs-refuse-text");

  /* 7. Protocol errors: -32700, -32600, -32601, -32602, unknown tool, depth 33. */
  r = send_recv(&srv, &arena, "{not json", "err-32700-syntax");
  expect_proto_error(r, "-32700", "err-32700-syntax");

  r = send_recv(&srv, &arena, "{\"jsonrpc\":\"2.0\",\"id\":1,\"id\":2,\"method\":\"ping\"}", "err-32700-dupkey");
  expect_proto_error(r, "-32700", "err-32700-dupkey");

  {
    char d33_req[256];
    size_t p = 0u;
    size_t i;
    const char *hdr = "{\"jsonrpc\":\"2.0\",\"id\":29,\"method\":\"ping\",\"params\":{\"a\":";
    size_t hlen = strlen(hdr);
    memcpy(d33_req, hdr, hlen);
    p = hlen;
    for (i = 0u; i < 31u; i++) d33_req[p++] = '[';
    for (i = 0u; i < 31u; i++) d33_req[p++] = ']';
    memcpy(d33_req + p, "}}", 3u);
    r = send_recv(&srv, &arena, d33_req, "err-32700-depth33");
    expect_proto_error(r, "-32700", "err-32700-depth33");
  }

  r = send_recv(&srv, &arena, "[{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}]", "err-32600-batch");
  expect_proto_error(r, "-32600", "err-32600-batch");

  r = send_recv(&srv, &arena, "{\"jsonrpc\":\"1.0\",\"id\":1,\"method\":\"ping\"}", "err-32600-version");
  expect_proto_error(r, "-32600", "err-32600-version");

  r = send_recv(&srv, &arena, "{\"jsonrpc\":\"2.0\",\"id\":null,\"method\":\"ping\"}", "err-32600-null-id");
  expect_proto_error(r, "-32600", "err-32600-null-id");

  r = send_recv(&srv, &arena, "{\"jsonrpc\":\"2.0\",\"id\":30,\"method\":\"no/such/method\"}", "err-32601-method");
  expect_proto_error(r, "-32601", "err-32601-method");
  check_cond(r != NULL && val_num_eq(jsonin_get(r, "id"), "30"), "err-32601-id");

  r = send_recv(&srv, &arena, "{\"jsonrpc\":\"2.0\",\"id\":31,\"method\":\"ping\",\"params\":[]}", "err-32602-params");
  expect_proto_error(r, "-32602", "err-32602-params");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":32,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"check\",\"arguments\":123}}",
                "err-32602-args-type");
  expect_proto_error(r, "-32602", "err-32602-args-type");

  r = send_recv(&srv, &arena,
                "{\"jsonrpc\":\"2.0\",\"id\":33,\"method\":\"tools/call\","
                "\"params\":{\"name\":\"unknown_tool\",\"arguments\":{}}}",
                "err-32602-unknown-tool");
  expect_proto_error(r, "-32602", "err-32602-unknown-tool");

  /* 8. Oversized line ((1 << 20) + 1 bytes), then a good ping on the same pipe. */
  {
    size_t big_len = MCPTOOL_BIG_LINE + 1u;
    char *big = malloc(big_len + 1u);
    const char *line = NULL;
    size_t len = 0u;
    const JsonValue *big_r = NULL;
    check_cond(big != NULL, "alloc-big");
    if (big != NULL) {
      memset(big, 'a', big_len);
      big[big_len] = '\n';
      g_requests++;
      check_cond(fwrite(big, 1u, big_len + 1u, srv.to_srv) == big_len + 1u && fflush(srv.to_srv) == 0, "write-big");
      free(big);
      check_cond(read_reply_line(srv.from_srv, &arena, &line, &len), "read-big-reply");
      check_cond(line != NULL && jsonin_parse(&arena, line, len, &big_r) == JSONIN_OK, "parse-big-reply");
      expect_proto_error(big_r, "-32600", "err-32600-oversize");
      check_cond(big_r != NULL && jsonin_get(big_r, "id") != NULL
                 && jsonin_get(big_r, "id")->kind == JSON_NULL, "err-32600-oversize-id");
    }
    r = send_recv(&srv, &arena, "{\"jsonrpc\":\"2.0\",\"id\":\"after-big\",\"method\":\"ping\"}", "ping-after-big");
    check_cond(r != NULL && val_str_eq(jsonin_get(r, "id"), "after-big")
               && jsonin_get(r, "result") != NULL, "ping-after-big-ok");
  }

  /* 9. Last line without trailing newline, then EOF -> exit status 0. */
  {
    const char *last = "{\"jsonrpc\":\"2.0\",\"id\":\"eof-no-nl\",\"method\":\"ping\"}";
    const char *line = NULL;
    size_t len = 0u;
    const JsonValue *last_r = NULL;
    g_requests++;
    check_cond(fwrite(last, 1u, strlen(last), srv.to_srv) == strlen(last) && fflush(srv.to_srv) == 0, "write-no-nl");
    fclose(srv.to_srv);
    srv.to_srv = NULL;
    check_cond(read_reply_line(srv.from_srv, &arena, &line, &len), "read-no-nl-reply");
    check_cond(line != NULL && jsonin_parse(&arena, line, len, &last_r) == JSONIN_OK
               && val_str_eq(jsonin_get(last_r, "id"), "eof-no-nl")
               && jsonin_get(last_r, "result") != NULL, "no-nl-reply-ok");
    check_cond(!read_reply_line(srv.from_srv, &arena, &line, &len), "expect-eof");
    check_cond(proc_close_wait(&srv, &exit_code) && exit_code == 0, "srv1-exit-0");
  }

  /* 10. Missing DB returns isError: true and does NOT create the file. */
  check_cond(access(missing_db, F_OK) != 0, "missing-db-absent-before");
  if (!proc_start(&srv, langc, missing_db)) {
    check_cond(0, "start-missing-db-srv");
  } else {
    r = send_recv(&srv, &arena,
                  "{\"jsonrpc\":\"2.0\",\"id\":40,\"method\":\"tools/call\","
                  "\"params\":{\"name\":\"query\",\"arguments\":{\"form\":\"name\",\"arg\":\"Bit\"}}}",
                  "missing-db-query");
    txt = expect_tool_result(r, 1, "missing-db-query");
    check_cond(str_contains(txt, "\"fault\":\"query\"") && str_contains(txt, "\"kind\":\"db\""), "missing-db-text");
    check_cond(proc_close_wait(&srv, &exit_code) && exit_code == 0, "srv2-exit-0");
  }
  check_cond(access(missing_db, F_OK) != 0, "missing-db-absent-after");

  /* 11. Broken stdout pipe (SIGPIPE ignored) returns exit status 2 cleanly. */
  if (!proc_start(&srv, langc, db_path)) {
    check_cond(0, "start-sigpipe-srv");
  } else {
    const char *req = "{\"jsonrpc\":\"2.0\",\"id\":41,\"method\":\"ping\"}\n";
    fclose(srv.from_srv);
    srv.from_srv = NULL;
    fwrite(req, 1u, strlen(req), srv.to_srv);
    fflush(srv.to_srv);
    check_cond(proc_close_wait(&srv, &exit_code) && exit_code == 2, "srv-sigpipe-exit-2");
  }

  arena_release(&arena);
  printf("mcp: %u requests / %u tool calls / %u error checks\n", g_requests, g_tool_calls, g_error_checks);
  return g_fail == 0u ? 0 : 1;
}

int main(int argc, char **argv) {
  alarm(120u);
  signal(SIGPIPE, SIG_IGN);
  if (argc == 2 && strcmp(argv[1], "unit") == 0) {
    return run_unit();
  }
  if (argc == 5 && strcmp(argv[1], "serve") == 0) {
    return run_serve(argv[2], argv[3], argv[4]);
  }
  fprintf(stderr, "usage: mcptool unit | mcptool serve LANGC DB MISSING_DB\n");
  return 2;
}
