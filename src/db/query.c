/* The read verb of langc (S3). See db/query.h. */
#include <limits.h>
#include <string.h>

#include "db/export.h"
#include "db/query.h"
#include "db/store.h"
#include "db/tree.h"
#include "front/front.h"
#include "front/lexer.h"

/* Name lookup by name alone or by namespace + name. */
#define QUERY_NAME_SQL \
  "SELECT n.namespace, n.name, n.hash, d.kind FROM names n JOIN defs d ON d.hash = n.hash" \
  " WHERE n.name = ?1 ORDER BY n.namespace, n.name, n.hash"
#define QUERY_NS_NAME_SQL \
  "SELECT n.namespace, n.name, n.hash, d.kind FROM names n JOIN defs d ON d.hash = n.hash" \
  " WHERE n.namespace = ?1 AND n.name = ?2 ORDER BY n.namespace, n.name, n.hash"

/* The defs row ?1 and its (namespace, name) entries sorted. */
#define QUERY_HASH_SQL \
  "SELECT d.hash, d.kind, d.type_hash," \
  " (SELECT json_group_array(json_object('namespace', n.namespace, 'name', n.name) ORDER BY n.namespace, n.name)" \
  "  FROM names n WHERE n.hash = d.hash)" \
  " FROM defs d WHERE d.hash = ?1"

/* Direct outgoing refs from ?1. */
#define QUERY_REFS_SQL \
  "SELECT coalesce(n.namespace, ''), coalesce(n.name, ''), r.to_hash" \
  " FROM refs r LEFT JOIN names n ON n.hash = r.to_hash" \
  " WHERE r.from_hash = ?1 ORDER BY 1, 2, 3"

/* Direct incoming callers of ?1. */
#define QUERY_CALLERS_SQL \
  "SELECT coalesce(n.namespace, ''), coalesce(n.name, ''), r.from_hash" \
  " FROM refs r LEFT JOIN names n ON n.hash = r.from_hash" \
  " WHERE r.to_hash = ?1 ORDER BY 1, 2, 3"

/* Transitive named dependents of ?1. */
#define QUERY_DEPENDENTS_SQL STORE_ALL_DEPENDENTS_SQL " ORDER BY n.namespace, n.name, n.hash"

/* Type hash of defs row ?1. */
#define QUERY_TYPE_SQL "SELECT type_hash FROM defs WHERE hash = ?1"

/* Named term or equiv defs whose type_hash is ?1 (uses index defs_type). */
#define QUERY_SIG_SQL \
  "SELECT n.namespace, n.name, d.hash FROM defs d CROSS JOIN names n ON n.hash = d.hash" \
  " WHERE d.kind IN ('term','equiv') AND d.type_hash = ?1 ORDER BY n.namespace, n.name, d.hash"

/* Transaction history: all rows, by name, or by ns:name. */
#define QUERY_HISTORY_ALL_SQL \
  "SELECT t.id, t.root_hash, t.repointed, t.new_hashes, t.counts FROM txlog t ORDER BY t.id"
#define QUERY_HISTORY_NAME_SQL \
  "SELECT t.id, t.root_hash, t.repointed, t.new_hashes, t.counts FROM txlog t" \
  " WHERE EXISTS (SELECT 1 FROM json_each(t.counts, '$.affected') j WHERE j.value = ?1) ORDER BY t.id"
#define QUERY_HISTORY_NS_NAME_SQL \
  "SELECT t.id, t.root_hash, t.repointed, t.new_hashes, t.counts FROM txlog t" \
  " WHERE json_extract(t.counts, '$.ns') = ?1" \
  " AND EXISTS (SELECT 1 FROM json_each(t.counts, '$.affected') j WHERE j.value = ?2) ORDER BY t.id"

#define QUERY_SIG_MAX_BYTES ((size_t)1 << 20)

typedef struct {
  const unsigned char *hash;
  const char *text;
  int text_len;
} QueryArg;

typedef void (*QueryRow)(sqlite3_stmt *st, sqlite3_str *buf);
typedef int (*QueryForm)(sqlite3 *db, const QueryEnv *env, const char *arg, FILE *out);

static void query_str_json(sqlite3_str *s, const char *text) {
  const unsigned char *c;
  sqlite3_str_appendchar(s, 1, '"');
  for (c = (const unsigned char *)(text == NULL ? "" : text); *c != '\0'; c++) {
    if (*c == '"' || *c == '\\') sqlite3_str_appendchar(s, 1, '\\');
    if (*c < 0x20u)
      sqlite3_str_appendf(s, "\\u%04x", (unsigned)*c);
    else
      sqlite3_str_appendchar(s, 1, (char)*c);
  }
  sqlite3_str_appendchar(s, 1, '"');
}

static void query_hex(sqlite3_str *buf, sqlite3_stmt *st, int col) {
  const unsigned char *b = sqlite3_column_blob(st, col);
  int n = b != NULL ? sqlite3_column_bytes(st, col) : 0;
  int i;
  sqlite3_str_appendchar(buf, 1, '"');
  for (i = 0; i < n; i++)
    sqlite3_str_appendf(buf, "%02x", b[i]);
  sqlite3_str_appendchar(buf, 1, '"');
}

static void query_text(sqlite3_str *buf, sqlite3_stmt *st, int col) {
  const unsigned char *t = sqlite3_column_text(st, col);
  query_str_json(buf, t != NULL ? (const char *)t : "");
}

static void query_raw(sqlite3_str *buf, sqlite3_stmt *st, int col) {
  const unsigned char *t = sqlite3_column_text(st, col);
  sqlite3_str_appendall(buf, t != NULL ? (const char *)t : "null");
}

static void query_name_row(sqlite3_stmt *st, sqlite3_str *buf) {
  sqlite3_str_appendall(buf, "{\"namespace\":");
  query_text(buf, st, 0);
  sqlite3_str_appendall(buf, ",\"name\":");
  query_text(buf, st, 1);
  sqlite3_str_appendall(buf, ",\"hash\":");
  query_hex(buf, st, 2);
  sqlite3_str_appendall(buf, ",\"kind\":");
  query_text(buf, st, 3);
  sqlite3_str_appendall(buf, "}\n");
}

static void query_def_row(sqlite3_stmt *st, sqlite3_str *buf) {
  sqlite3_str_appendall(buf, "{\"hash\":");
  query_hex(buf, st, 0);
  sqlite3_str_appendall(buf, ",\"kind\":");
  query_text(buf, st, 1);
  sqlite3_str_appendall(buf, ",\"type\":");
  query_hex(buf, st, 2);
  sqlite3_str_appendall(buf, ",\"names\":");
  query_raw(buf, st, 3);
  sqlite3_str_appendall(buf, "}\n");
}

static void query_pair_row(sqlite3_stmt *st, sqlite3_str *buf) {
  sqlite3_str_appendall(buf, "{\"namespace\":");
  query_text(buf, st, 0);
  sqlite3_str_appendall(buf, ",\"name\":");
  query_text(buf, st, 1);
  sqlite3_str_appendall(buf, ",\"hash\":");
  query_hex(buf, st, 2);
  sqlite3_str_appendall(buf, "}\n");
}

static void query_tx_row(sqlite3_stmt *st, sqlite3_str *buf) {
  sqlite3_str_appendf(buf, "{\"id\":%lld,\"root\":", (long long)sqlite3_column_int64(st, 0));
  query_hex(buf, st, 1);
  sqlite3_str_appendall(buf, ",\"repointed\":");
  query_raw(buf, st, 2);
  sqlite3_str_appendall(buf, ",\"new_hashes\":");
  query_raw(buf, st, 3);
  sqlite3_str_appendall(buf, ",\"counts\":");
  query_raw(buf, st, 4);
  sqlite3_str_appendall(buf, "}\n");
}

static int query_rows(sqlite3 *db, const char *sql, const QueryArg *args, int n,
                      QueryRow row, size_t out_limit, FILE *out, int *truncated_out) {
  sqlite3_stmt *st = NULL;
  int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
  int count = 0;
  int truncated = 0;
  size_t written = 0u;
  int k;
  if (truncated_out != NULL) *truncated_out = 0;
  for (k = 0; k < n && rc == SQLITE_OK; k++)
    rc = args[k].hash != NULL
        ? sqlite3_bind_blob(st, k + 1, args[k].hash, DB_HASH_BYTES, SQLITE_STATIC)
        : sqlite3_bind_text(st, k + 1, args[k].text, args[k].text_len, SQLITE_STATIC);
  for (rc = rc == SQLITE_OK ? sqlite3_step(st) : rc; rc == SQLITE_ROW; rc = sqlite3_step(st)) {
    if (row != NULL) {
      sqlite3_str *buf = sqlite3_str_new(db);
      int err;
      int row_len;
      char *line;
      if (buf == NULL) {
        rc = SQLITE_NOMEM;
        break;
      }
      row(st, buf);
      err = sqlite3_str_errcode(buf);
      row_len = sqlite3_str_length(buf);
      line = sqlite3_str_finish(buf);
      if (err != SQLITE_OK || line == NULL) {
        sqlite3_free(line);
        rc = err != SQLITE_OK ? err : SQLITE_NOMEM;
        break;
      }
      if (out_limit > 0u && ((size_t)row_len > out_limit || written > out_limit - (size_t)row_len)) {
        sqlite3_free(line);
        truncated = 1;
        break;
      }
      if (row_len > 0) fwrite(line, 1u, (size_t)row_len, out);
      written += (size_t)row_len;
      sqlite3_free(line);
    }
    count++;
  }
  if (!truncated && rc != SQLITE_DONE)
    store_fault_line(out, "query", NULL, "", db_fault_text(db_fault(rc)), STORE_KIND_DB);
  sqlite3_finalize(st);
  if (truncated_out != NULL) *truncated_out = truncated;
  return (truncated || rc == SQLITE_DONE) ? count : -1;
}

static int query_parse_hex(const char *text, unsigned char hash[DB_HASH_BYTES]) {
  static const char digits[] = "0123456789abcdef0123456789ABCDEF";
  size_t i;
  int ok;
  if (text == NULL) return 0;
  ok = strlen(text) == 2u * DB_HASH_BYTES;
  memset(hash, 0, DB_HASH_BYTES);
  for (i = 0; ok && i < 2u * DB_HASH_BYTES; i++) {
    const char *d = strchr(digits, text[i]);
    ok = text[i] != '\0' && d != NULL;
    if (ok) hash[i / 2u] = (unsigned char)((hash[i / 2u] << 4) | ((d - digits) % 16));
  }
  return ok;
}

static void query_hex_bytes(FILE *out, const unsigned char hash[DB_HASH_BYTES]) {
  size_t i;
  fputc('"', out);
  for (i = 0; i < DB_HASH_BYTES; i++) fprintf(out, "%02x", hash[i]);
  fputc('"', out);
}

static int query_hash_arg(sqlite3 *db, const char *text, unsigned char hash[DB_HASH_BYTES], FILE *out) {
  QueryArg arg = {hash, NULL, -1};
  int rows;
  if (!query_parse_hex(text, hash)) {
    store_fault_line(out, "query", NULL, "", "bad hash", STORE_KIND_DEFINITION);
    return 0;
  }
  rows = query_rows(db, "SELECT 1 FROM defs WHERE hash = ?1", &arg, 1, NULL, 0u, out, NULL);
  if (rows == 0) store_fault_line(out, "query", hash, "", "no def", STORE_KIND_DEFINITION);
  return rows > 0;
}

static int query_on_hash(sqlite3 *db, const QueryEnv *env, const char *arg,
                         const char *sql, QueryRow row, FILE *out) {
  unsigned char hash[DB_HASH_BYTES];
  QueryArg args[1] = {{hash, NULL, -1}};
  size_t limit = env != NULL ? env->out_limit : 0u;
  return query_hash_arg(db, arg, hash, out) && query_rows(db, sql, args, 1, row, limit, out, NULL) >= 0 ? 0 : 1;
}

static int query_split_ns(const char *arg, const char **ns_out, int *ns_len_out, const char **name_out) {
  const char *colon = arg != NULL ? strrchr(arg, ':') : NULL;
  size_t ns_len;
  if (colon == NULL || colon == arg || colon[1] == '\0') return 0;
  ns_len = (size_t)(colon - arg);
  if (ns_len > (size_t)INT_MAX) return 0;
  *ns_out = arg;
  *ns_len_out = (int)ns_len;
  *name_out = colon + 1;
  return 1;
}

static int query_name(sqlite3 *db, const QueryEnv *env, const char *arg, FILE *out) {
  const char *ns_part = NULL;
  int ns_len = 0;
  const char *name_part = NULL;
  size_t limit = env != NULL ? env->out_limit : 0u;
  int truncated = 0;
  int rows;
  if (query_split_ns(arg, &ns_part, &ns_len, &name_part)) {
    QueryArg args[2] = {{NULL, ns_part, ns_len}, {NULL, name_part, -1}};
    rows = query_rows(db, QUERY_NS_NAME_SQL, args, 2, query_name_row, limit, out, &truncated);
  } else {
    QueryArg args[1] = {{NULL, arg, -1}};
    rows = query_rows(db, QUERY_NAME_SQL, args, 1, query_name_row, limit, out, &truncated);
  }
  if (rows == 0 && !truncated) store_fault_line(out, "query", NULL, arg, "no name", STORE_KIND_DEFINITION);
  return (rows > 0 || (rows == 0 && truncated)) ? 0 : 1;
}

static int query_hash(sqlite3 *db, const QueryEnv *env, const char *arg, FILE *out) {
  return query_on_hash(db, env, arg, QUERY_HASH_SQL, query_def_row, out);
}

static int query_refs(sqlite3 *db, const QueryEnv *env, const char *arg, FILE *out) {
  return query_on_hash(db, env, arg, QUERY_REFS_SQL, query_pair_row, out);
}

static int query_callers(sqlite3 *db, const QueryEnv *env, const char *arg, FILE *out) {
  return query_on_hash(db, env, arg, QUERY_CALLERS_SQL, query_pair_row, out);
}

static int query_dependents(sqlite3 *db, const QueryEnv *env, const char *arg, FILE *out) {
  return query_on_hash(db, env, arg, QUERY_DEPENDENTS_SQL, query_pair_row, out);
}

static int query_history(sqlite3 *db, const QueryEnv *env, const char *arg, FILE *out) {
  size_t limit = env != NULL ? env->out_limit : 0u;
  if (arg == NULL) {
    return query_rows(db, QUERY_HISTORY_ALL_SQL, NULL, 0, query_tx_row, limit, out, NULL) >= 0 ? 0 : 1;
  }
  {
    const char *ns_part = NULL;
    int ns_len = 0;
    const char *name_part = NULL;
    if (query_split_ns(arg, &ns_part, &ns_len, &name_part)) {
      QueryArg args[2] = {{NULL, ns_part, ns_len}, {NULL, name_part, -1}};
      return query_rows(db, QUERY_HISTORY_NS_NAME_SQL, args, 2, query_tx_row, limit, out, NULL) >= 0 ? 0 : 1;
    }
  }
  {
    QueryArg args[1] = {{NULL, arg, -1}};
    return query_rows(db, QUERY_HISTORY_NAME_SQL, args, 1, query_tx_row, limit, out, NULL) >= 0 ? 0 : 1;
  }
}

static int query_type(sqlite3 *db, const QueryEnv *env, const char *arg, FILE *out) {
  unsigned char hash[DB_HASH_BYTES];
  unsigned char type_hash[DB_HASH_BYTES];
  sqlite3_stmt *st = NULL;
  const char *type_text = NULL;
  const char *shape = NULL;
  int rc;
  if (env == NULL || env->arena == NULL || env->domain == NULL) {
    store_fault_line(out, "query", NULL, "", "no domain", STORE_KIND_DEFINITION);
    return 1;
  }
  if (!query_hash_arg(db, arg, hash, out)) return 1;
  rc = sqlite3_prepare_v2(db, QUERY_TYPE_SQL, -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, hash, DB_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  if (rc != SQLITE_ROW) {
    sqlite3_finalize(st);
    if (rc == SQLITE_DONE)
      store_fault_line(out, "query", hash, "", "no def", STORE_KIND_DEFINITION);
    else
      store_fault_line(out, "query", NULL, "", db_fault_text(db_fault(rc)), STORE_KIND_DB);
    return 1;
  }
  if (sqlite3_column_type(st, 0) == SQLITE_NULL) {
    sqlite3_finalize(st);
    store_fault_line(out, "query", hash, "", "no type", STORE_KIND_DEFINITION);
    return 1;
  }
  {
    const void *blob = sqlite3_column_blob(st, 0);
    int len = sqlite3_column_bytes(st, 0);
    if (blob == NULL || len != DB_HASH_BYTES) {
      sqlite3_finalize(st);
      store_fault_line(out, "query", hash, "", "Corrupt", STORE_KIND_DB);
      return 1;
    }
    memcpy(type_hash, blob, DB_HASH_BYTES);
  }
  sqlite3_finalize(st);
  {
    DbFault ex_fault = DB_FAULT_OK;
    rc = export_type_text(db, env->domain, env->mode, env->arena, type_hash,
                          &type_text, &shape, &ex_fault);
    if (rc == 2) {
      store_fault_line(out, "query", hash, "", db_fault_text(ex_fault), STORE_KIND_DB);
      return 1;
    }
    if (rc != 0) {
      store_fault_line(out, "query", hash, "", shape != NULL ? shape : "no surface form", STORE_KIND_DEFINITION);
      return 1;
    }
  }
  fputs("{\"hash\":", out);
  query_hex_bytes(out, hash);
  fputs(",\"type\":", out);
  query_hex_bytes(out, type_hash);
  fputs(",\"type_text\":", out);
  store_json(out, type_text);
  fputs("}\n", out);
  return 0;
}

/* Guard g1 for find-by-signature: ARG must lex cleanly, be non-empty, have
 * balanced parens, and contain no `def` or `:=` token. */
static int query_sig_guard_tokens(Arena *arena, const char *arg, size_t arg_len, Diag *diag) {
  TokenList toks;
  size_t i;
  size_t depth = 0u;
  if (!lex_source(arena, "<signature>", arg, arg_len, &toks, diag)) return 0;
  if (toks.count <= 1u) return diag_fail(diag, "QUERY_SIG", NULL, "empty signature");
  for (i = 0; i < toks.count; i++) {
    TokKind k = toks.items[i].kind;
    if (k == TOK_LPAREN) {
      depth++;
    } else if (k == TOK_RPAREN) {
      if (depth == 0u) return diag_fail(diag, "QUERY_SIG", NULL, "unbalanced ')' in signature");
      depth--;
    } else if (k == TOK_KW_DEF || k == TOK_DEFINE) {
      return diag_fail(diag, "QUERY_SIG", NULL, "declaration token in signature");
    }
  }
  if (depth != 0u) return diag_fail(diag, "QUERY_SIG", NULL, "unbalanced '(' in signature");
  return 1;
}

static int query_sig_hash(const QueryEnv *env, const char *arg, unsigned char out_hash[DB_HASH_BYTES]) {
  static const char probe_name[] = "graftSigProbe";
  static const char prefix[] = "def graftSigProbe : (\n";
  static const char mid[] = "\n) -> (\n";
  static const char suffix[] = "\n) := fun graftSigX => graftSigX\n";
  Diag local_diag;
  Diag *diag = env->diag != NULL ? env->diag : &local_diag;
  size_t arg_len = arg != NULL ? strlen(arg) : 0u;
  size_t probe_len;
  char *probe;
  char *dst;
  DeclList decls;
  Machine probe_m;
  uint32_t i;
  uint32_t prog_count = 0u;
  uint32_t probe_idx = 0u;
  const Core *quoted;
  TreeRefs refs;
  TreeBuf buf_a;
  TreeBuf buf_b;
  int ok;
  if (env->diag == NULL) diag_init(&local_diag);
  if (arg_len > QUERY_SIG_MAX_BYTES) return diag_fail(diag, "QUERY_SIG", NULL, "signature exceeds 1 MiB");
  if (!query_sig_guard_tokens(env->arena, arg, arg_len, diag)) return 0;
  probe_len = (sizeof prefix - 1u) + arg_len + (sizeof mid - 1u) + arg_len + (sizeof suffix - 1u);
  probe = arena_alloc(env->arena, probe_len + 1u);
  if (probe == NULL) return diag_fail(diag, "OOM", NULL, "out of memory");
  dst = probe;
  memcpy(dst, prefix, sizeof prefix - 1u);
  dst += sizeof prefix - 1u;
  if (arg_len > 0u) memcpy(dst, arg, arg_len);
  dst += arg_len;
  memcpy(dst, mid, sizeof mid - 1u);
  dst += sizeof mid - 1u;
  if (arg_len > 0u) memcpy(dst, arg, arg_len);
  dst += arg_len;
  memcpy(dst, suffix, sizeof suffix - 1u);
  dst += sizeof suffix - 1u;
  *dst = '\0';
  if (!front_load(env->arena, "<signature>", probe, probe_len, &decls, diag)) return 0;
  if (!check_program(env->arena, &decls, &probe_m, diag, env->mode)) return 0;
  for (i = 0; i < probe_m.def_count; i++) {
    if (probe_m.defs[i].origin == ORIGIN_PROGRAM) {
      prog_count++;
      probe_idx = i;
    }
  }
  if (prog_count != 1u || strcmp(probe_m.defs[probe_idx].name, probe_name) != 0
      || probe_m.defs[probe_idx].type == NULL) {
    return diag_fail(diag, "QUERY_SIG", NULL, "signature probe invariant failed");
  }
  probe_m.fuel = EVAL_FUEL_STEPS;
  probe_m.depth = 0u;
  quoted = quote_value(&probe_m, 0u, probe_m.defs[probe_idx].type);
  if (quoted == NULL || quoted->kind != CORE_PI || quoted->a == NULL || quoted->b == NULL) {
    return diag_fail(diag, "QUERY_SIG", NULL, "signature probe type is not a function");
  }
  refs.m = &probe_m;
  refs.hashes = NULL;
  refs.known = NULL;
  refs.used = NULL;
  tree_buf_init(&buf_a);
  tree_buf_init(&buf_b);
  tree_encode(&buf_a, &refs, quoted->a);
  tree_encode(&buf_b, &refs, quoted->b);
  ok = !buf_a.failed && !buf_b.failed && buf_a.len == buf_b.len
      && (buf_a.len == 0u || memcmp(buf_a.bytes, buf_b.bytes, buf_a.len) == 0);
  if (ok) {
    store_type_hash(out_hash, &buf_a);
  } else {
    diag_fail(diag, "QUERY_SIG", NULL, "signature cannot be encoded");
  }
  tree_buf_free(&buf_a);
  tree_buf_free(&buf_b);
  return ok;
}

static int query_find_by_signature(sqlite3 *db, const QueryEnv *env, const char *arg, FILE *out) {
  unsigned char type_hash[DB_HASH_BYTES];
  QueryArg args[1] = {{type_hash, NULL, -1}};
  if (!query_parse_hex(arg, type_hash)) {
    if (env == NULL || env->arena == NULL) {
      store_fault_line(out, "query", NULL, "", "no domain", STORE_KIND_DEFINITION);
      return 1;
    }
    if (!query_sig_hash(env, arg, type_hash)) {
      store_fault_line(out, "query", NULL, "", "bad signature", STORE_KIND_DEFINITION);
      return 1;
    }
  }
  return query_rows(db, QUERY_SIG_SQL, args, 1, query_pair_row,
                    env != NULL ? env->out_limit : 0u, out, NULL) >= 0 ? 0 : 1;
}

static const struct {
  const char *word;
  QueryForm form;
  int optional_arg;
} QUERY_FORMS[] = {
  {"name", query_name, 0},
  {"hash", query_hash, 0},
  {"refs", query_refs, 0},
  {"callers", query_callers, 0},
  {"dependents", query_dependents, 0},
  {"type", query_type, 0},
  {"find-by-signature", query_find_by_signature, 0},
  {"history", query_history, 1},
};

static int query_find_index(const char *word) {
  size_t i;
  if (word == NULL) return -1;
  for (i = 0; i < sizeof QUERY_FORMS / sizeof QUERY_FORMS[0]; i++) {
    if (strcmp(QUERY_FORMS[i].word, word) == 0) return (int)i;
  }
  return -1;
}

int query_form_known(const char *form) {
  return query_find_index(form) >= 0;
}

int query_form_optional_arg(const char *form) {
  int idx = query_find_index(form);
  return idx >= 0 ? QUERY_FORMS[idx].optional_arg : 0;
}

int query_run_env(sqlite3 *db, const QueryEnv *env, const char *form,
                  const char *arg, FILE *out) {
  int idx = query_find_index(form);
  if (idx < 0) return 2;
  if (arg == NULL && !QUERY_FORMS[idx].optional_arg) return 2;
  return QUERY_FORMS[idx].form(db, env, arg, out);
}

int query_run(sqlite3 *db, const char *form, const char *arg, FILE *out) {
  return query_run_env(db, NULL, form, arg, out);
}
