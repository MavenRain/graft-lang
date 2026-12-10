/* The codebase writer and SHA-256 hasher (S3). See db/store.h. */
#include <stdlib.h>
#include <string.h>

#include "base/sha256.h"
#include "db/store.h"
#include "front/check.h"

#define STORE_TEXT_BYTES 256u

typedef struct {
  const unsigned char *blob;
  size_t len;
  const char *text;
} StoreArg;

typedef struct {
  sqlite3 *db;
  const char *verb;
  const char *ns;
  const unsigned char *checker_hash;
  sqlite3_str *affected;  /* JSON array of affected names */
  sqlite3_str *repointed; /* JSON array of {ns,name,old,new} objects */
  sqlite3_str *fresh;     /* JSON array of newly inserted term hashes */
  char *counts;           /* txlog counts JSON and stdout summary line */
  const char *rename_old;
  const char *rename_new;
  unsigned defs;
  unsigned types;
  unsigned refs;
  unsigned names;
  unsigned moved;
  unsigned rehashed;
  unsigned rechecked;
  unsigned vectors;
  int has_vectors;
  unsigned laws;
  int has_laws;
  unsigned char base_root[TREE_HASH_BYTES];
  const StoreTargetSnap *txn_targets;
  uint32_t txn_target_count;
  const StoreTxnDef *txn_defs;
  uint32_t txn_def_count;
  uint32_t txn_law_cost;
  unsigned char *txn_fresh;
  uint32_t txn_fresh_count;
  uint32_t txn_fresh_cap;
  StoreTxnRepoint *txn_repoints;
  uint32_t txn_repoint_count;
  uint32_t txn_repoint_cap;
  int dry_run;
  StoreTxnHook txn_hook;
  void *txn_hook_ctx;
  int faulted;
  int printed;
  StoreFaultKind fault_kind;
  int fault_has_hash;
  unsigned char fault_hash[TREE_HASH_BYTES];
  char fault_name[STORE_TEXT_BYTES];
  char fault_constraint[STORE_TEXT_BYTES];
} StoreRun;

typedef struct {
  unsigned char old[TREE_HASH_BYTES];
  unsigned char now[TREE_HASH_BYTES];
  char *name;
  int recheck;
  int done;
} StoreDep;

typedef struct {
  StoreDep *items;
  uint32_t count;
  uint32_t cap;
} StoreDeps;

typedef struct {
  unsigned char *hashes;
  uint32_t count;
  uint32_t cap;
} StoreSet;

typedef struct {
  StoreDeps c0;
  StoreDeps d;
  StoreSet keep;
} StorePlan;

/* Direct named dependents of hash ?1 inside namespace ?2. */
static const char STORE_DIRECT_SQL[] =
  "SELECT n.hash, n.name FROM names n"
  " WHERE n.namespace = ?2 AND n.hash IN (SELECT r.from_hash FROM refs r WHERE r.to_hash = ?1)"
  " ORDER BY n.name";

/* Transitive named dependents of hash ?1 inside namespace ?2, stepping only
 * through named hashes in namespace ?2. */
static const char STORE_NS_DEPENDENTS_SQL[] =
  "WITH RECURSIVE dep(h) AS ("
  "  SELECT r.from_hash FROM refs r JOIN names n ON n.hash = r.from_hash"
  "    WHERE r.to_hash = ?1 AND n.namespace = ?2"
  "  UNION"
  "  SELECT r.from_hash FROM refs r JOIN dep ON r.to_hash = dep.h"
  "    JOIN names n ON n.hash = r.from_hash WHERE n.namespace = ?2"
  ") SELECT DISTINCT n.hash, n.name FROM names n JOIN dep ON n.hash = dep.h"
  " WHERE n.namespace = ?2 ORDER BY n.name";

static const char STORE_REFS_SQL[] =
  "SELECT to_hash, NULL FROM refs WHERE from_hash = ?1 ORDER BY to_hash";
static const char STORE_NAMES_BY_HASH_SQL[] =
  "SELECT hash, name FROM names WHERE hash = ?1 AND namespace = ?2 ORDER BY name";
static const char STORE_TYPE_SQL[] =
  "SELECT type_hash FROM defs WHERE hash = ?1 AND kind IN ('term','equiv')";

void store_type_hash(unsigned char out[TREE_HASH_BYTES], const TreeBuf *type) {
  Sha256Ctx ctx;
  sha256_init_tag(&ctx, STORE_TAG_DEF);
  sha256_update(&ctx, type->bytes, type->len);
  sha256_final(&ctx, out);
}

void store_def_hash(unsigned char out[TREE_HASH_BYTES], const TreeBuf *term,
                    const unsigned char type_hash[TREE_HASH_BYTES]) {
  Sha256Ctx ctx;
  sha256_init_tag(&ctx, STORE_TAG_DEF);
  sha256_update(&ctx, term->bytes, term->len);
  sha256_update(&ctx, type_hash, TREE_HASH_BYTES);
  sha256_final(&ctx, out);
}

/* 1 when a quoted type contains a universe (Type k) anywhere, so changing the
 * definition body can change types in dependents that unfold or project it. */
static int store_has_univ(const Core *t) {
  uint32_t i;
  if (t == NULL) return 0;
  if (t->kind == CORE_UNIV) return 1;
  if (store_has_univ(t->a) || store_has_univ(t->b)) return 1;
  for (i = 0; i < t->argc; i++) {
    if (store_has_univ(t->args[i])) return 1;
  }
  return 0;
}

/* 1 when BODY (or a transitively referenced program def) uses ua or Glue. */
static int store_core_has_ua_glue(const Machine *m, const Core *c, unsigned depth) {
  uint32_t i;
  if (c == NULL || depth > 64u) return 0;
  if (c->kind == CORE_OP && c->op == OP_GLUE) return 1;
  if (c->kind == CORE_GLOBAL && c->index < m->def_count) {
    if (m->defs[c->index].origin != ORIGIN_PROGRAM)
      return strcmp(m->defs[c->index].name, "ua") == 0;
    return store_core_has_ua_glue(m, m->defs[c->index].body, depth + 1u);
  }
  if (store_core_has_ua_glue(m, c->a, depth + 1u)
      || store_core_has_ua_glue(m, c->b, depth + 1u))
    return 1;
  for (i = 0u; i < c->argc; i++) {
    if (store_core_has_ua_glue(m, c->args[i], depth + 1u)) return 1;
  }
  return 0;
}

/* 1 when T has the unfolded Equiv A B shape:
 * Sigma (f : A -> B) ((y : B) -> Sigma (c : Fiber) ((z : Fiber) -> Path Fiber c z))
 * where Fiber = Sigma (x : A) (Path B (f x) y). */
static int store_is_equiv_sigma(const Core *t) {
  const Core *contr;
  const Core *fib;
  const Core *contr_pi;
  if (t == NULL || t->kind != CORE_SIGMA || t->a == NULL || t->b == NULL) return 0;
  if (t->a->kind != CORE_PI || t->b->kind != CORE_PI || t->b->b == NULL) return 0;
  contr = t->b->b;
  if (contr->kind != CORE_SIGMA || contr->a == NULL || contr->b == NULL) return 0;
  fib = contr->a;
  if (fib->kind != CORE_SIGMA || fib->b == NULL || fib->b->kind != CORE_PATHP
      || fib->b->argc != 2u || fib->b->args[0] == NULL || fib->b->args[1] == NULL)
    return 0;
  if (fib->b->args[0]->kind != CORE_APP
      || fib->b->args[0]->a == NULL || fib->b->args[0]->b == NULL
      || fib->b->args[0]->a->kind != CORE_VAR || fib->b->args[0]->a->index != 2u
      || fib->b->args[0]->b->kind != CORE_VAR || fib->b->args[0]->b->index != 0u)
    return 0;
  if (fib->b->args[1]->kind != CORE_VAR || fib->b->args[1]->index != 1u) return 0;
  contr_pi = contr->b;
  if (contr_pi->kind != CORE_PI || contr_pi->a == NULL || contr_pi->a->kind != CORE_SIGMA
      || contr_pi->b == NULL || contr_pi->b->kind != CORE_PATHP
      || contr_pi->b->argc != 2u || contr_pi->b->args[0] == NULL || contr_pi->b->args[1] == NULL)
    return 0;
  if (contr_pi->b->args[0]->kind != CORE_VAR || contr_pi->b->args[0]->index != 1u) return 0;
  if (contr_pi->b->args[1]->kind != CORE_VAR || contr_pi->b->args[1]->index != 0u) return 0;
  return 1;
}

/* Classifies defs.kind = 'equiv' by checked type shape (Q-S6-2 (a)):
 * Path Code a b, Equiv A B, or a ua / Glue path between types. */
static int store_is_equiv_def(const Machine *m, const Core *quoted_type, const Core *body) {
  if (m == NULL || quoted_type == NULL) return 0;
  if (quoted_type->kind == CORE_PATHP && quoted_type->b != NULL) {
    if (quoted_type->b->kind == CORE_OP && quoted_type->b->op == OP_FAMILY
        && quoted_type->b->inst < m->family_count
        && strcmp(m->families[quoted_type->b->inst].name, "Code") == 0)
      return 1;
    if (quoted_type->b->kind == CORE_UNIV && store_core_has_ua_glue(m, body, 0u))
      return 1;
  }
  return store_is_equiv_sigma(quoted_type);
}

int store_hash_def(StoreDef *out, Machine *m, const TreeRefs *refs,
                   unsigned char *hashes, unsigned char *known, uint32_t i) {
  const Core *quoted_type;
  tree_buf_init(&out->term);
  tree_buf_init(&out->type);
  out->is_type_def = 0;
  out->is_equiv_def = 0;
  if (m->defs[i].body == NULL || m->defs[i].type == NULL) return 0;
  m->fuel = EVAL_FUEL_STEPS;
  m->depth = 0u;
  quoted_type = quote_value(m, 0u, m->defs[i].type);
  if (quoted_type == NULL) return 0;
  out->is_type_def = store_has_univ(quoted_type);
  out->is_equiv_def = store_is_equiv_def(m, quoted_type, m->defs[i].body);
  tree_encode(&out->term, refs, m->defs[i].body);
  tree_encode(&out->type, refs, quoted_type);
  if (out->term.failed || out->type.failed) return 0;
  store_type_hash(out->type_hash, &out->type);
  store_def_hash(hashes + (size_t)i * TREE_HASH_BYTES, &out->term, out->type_hash);
  known[i] = 1;
  return 1;
}

static void store_put_be64(Sha256Ctx *ctx, uint64_t value) {
  unsigned char b[8];
  unsigned i;
  for (i = 0; i < 8u; i++)
    b[i] = (unsigned char)(value >> (56u - 8u * i));
  sha256_update(ctx, b, 8u);
}

int store_root_hash(sqlite3 *db, unsigned char out[TREE_HASH_BYTES]) {
  sqlite3_stmt *st = NULL;
  Sha256Ctx ctx;
  int rc = sqlite3_prepare_v2(db, "SELECT namespace, name, hash FROM names ORDER BY namespace, name", -1, &st, NULL);
  if (rc != SQLITE_OK) return rc;
  sha256_init_tag(&ctx, STORE_TAG_ROOT);
  for (rc = sqlite3_step(st); rc == SQLITE_ROW; rc = sqlite3_step(st)) {
    const unsigned char *ns = sqlite3_column_text(st, 0);
    int ns_len = sqlite3_column_bytes(st, 0);
    const unsigned char *name = sqlite3_column_text(st, 1);
    int name_len = sqlite3_column_bytes(st, 1);
    const void *hash = sqlite3_column_blob(st, 2);
    int hash_len = sqlite3_column_bytes(st, 2);
    if (ns == NULL || name == NULL || hash == NULL || ns_len < 0 || name_len < 0 || hash_len != (int)TREE_HASH_BYTES) {
      sqlite3_finalize(st);
      return SQLITE_CORRUPT;
    }
    store_put_be64(&ctx, (uint64_t)ns_len);
    sha256_update(&ctx, ns, (size_t)ns_len);
    store_put_be64(&ctx, (uint64_t)name_len);
    sha256_update(&ctx, name, (size_t)name_len);
    sha256_update(&ctx, (const unsigned char *)hash, TREE_HASH_BYTES);
  }
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) return rc;
  sha256_final(&ctx, out);
  return SQLITE_OK;
}

int store_check_valid(sqlite3 *db, const unsigned char hash[TREE_HASH_BYTES],
                      const unsigned char checker_hash[TREE_HASH_BYTES], int *valid) {
  sqlite3_stmt *st = NULL;
  int rc;
  *valid = 0;
  rc = sqlite3_prepare_v2(db, "SELECT 1 FROM checks WHERE hash = ?1 AND checker_hash = ?2 AND kind = 'typed' AND verdict = 'ok'", -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 2, checker_hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  sqlite3_finalize(st);
  if (rc == SQLITE_ROW) {
    *valid = 1;
    return SQLITE_OK;
  }
  return rc == SQLITE_DONE ? SQLITE_OK : rc;
}

static StoreArg store_blob(const unsigned char *blob, size_t len) {
  StoreArg a;
  a.blob = blob;
  a.len = len;
  a.text = NULL;
  return a;
}

static StoreArg store_text(const char *text) {
  StoreArg a;
  a.blob = NULL;
  a.len = 0;
  a.text = text;
  return a;
}

static const char *store_kind_text(StoreFaultKind kind) {
  switch (kind) {
    case STORE_KIND_DEFINITION: return "definition";
    case STORE_KIND_TYPE: return "type constraint";
    case STORE_KIND_DB: return "db";
    case STORE_KIND_MODEL: return "model";
    case STORE_KIND_LAW: return "law";
    case STORE_KIND_TXN: return "txn";
  }
  return "db";
}

void store_json_bytes(FILE *out, const char *text, size_t len) {
  size_t i;
  fputc('"', out);
  for (i = 0u; text != NULL && i < len; i++) {
    unsigned char c = (unsigned char)text[i];
    if (c == '"' || c == '\\') fputc('\\', out);
    if (c < 0x20u)
      fprintf(out, "\\u%04x", (unsigned)c);
    else
      fputc(c, out);
  }
  fputc('"', out);
}

void store_json(FILE *out, const char *text) {
  store_json_bytes(out, text, text != NULL ? strlen(text) : 0u);
}

static void store_json_str(sqlite3_str *s, const char *text) {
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

void store_fault_line(FILE *out, const char *verb, const unsigned char *hash,
                      const char *name, const char *constraint, StoreFaultKind kind) {
  unsigned i;
  fputs("{\"fault\":", out);
  store_json(out, verb);
  fputs(",\"hash\":\"", out);
  for (i = 0; hash != NULL && i < TREE_HASH_BYTES; i++)
    fprintf(out, "%02x", hash[i]);
  fputs("\",\"name\":", out);
  store_json(out, name == NULL ? "" : name);
  fputs(",\"constraint\":", out);
  store_json(out, constraint == NULL ? "" : constraint);
  fputs(",\"kind\":", out);
  store_json(out, store_kind_text(kind));
  fputs("}\n", out);
}

static int store_fault(StoreRun *run, StoreFaultKind kind, const unsigned char *hash,
                       const char *name, const char *constraint) {
  if (run->faulted) return 0;
  run->faulted = 1;
  run->fault_kind = kind;
  run->fault_has_hash = hash != NULL;
  if (hash != NULL) memcpy(run->fault_hash, hash, TREE_HASH_BYTES);
  snprintf(run->fault_name, sizeof run->fault_name, "%s", name == NULL ? "" : name);
  snprintf(run->fault_constraint, sizeof run->fault_constraint, "%s", constraint == NULL ? "" : constraint);
  return 0;
}

static int store_db_fault(StoreRun *run, int sqlite_code, const unsigned char *hash, const char *name) {
  return store_fault(run, STORE_KIND_DB, hash, name, db_fault_text(db_fault(sqlite_code)));
}

static void store_print_fault(const StoreRun *run, FILE *out) {
  store_fault_line(out, run->verb, run->fault_has_hash ? run->fault_hash : NULL,
                   run->fault_name, run->fault_constraint, run->fault_kind);
}

/* Prepares SQL, binds ARGS, steps once. Gives SQLITE_ROW, SQLITE_DONE,
 * SQLITE_MISMATCH (column 0 is not a 32-byte blob) or the SQLite error code. */
static int store_step(sqlite3 *db, const char *sql, const StoreArg *args, int n,
                      unsigned char *blob_out) {
  sqlite3_stmt *stmt = NULL;
  int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
  int k;
  for (k = 0; k < n && rc == SQLITE_OK; k++)
    rc = args[k].text != NULL ? sqlite3_bind_text(stmt, k + 1, args[k].text, -1, SQLITE_STATIC)
         : args[k].blob != NULL ? sqlite3_bind_blob(stmt, k + 1, args[k].blob, (int)args[k].len, SQLITE_STATIC)
                                : sqlite3_bind_null(stmt, k + 1);
  if (rc == SQLITE_OK) rc = sqlite3_step(stmt);
  if (rc == SQLITE_ROW && blob_out != NULL) {
    if (sqlite3_column_bytes(stmt, 0) == (int)TREE_HASH_BYTES && sqlite3_column_blob(stmt, 0) != NULL)
      memcpy(blob_out, sqlite3_column_blob(stmt, 0), TREE_HASH_BYTES);
    else
      rc = SQLITE_MISMATCH;
  }
  sqlite3_finalize(stmt);
  return rc;
}

static int store_exec(StoreRun *run, const char *sql) {
  int rc = sqlite3_exec(run->db, sql, NULL, NULL, NULL);
  return rc == SQLITE_OK ? 1 : store_db_fault(run, rc, NULL, "");
}

static void store_hex(sqlite3_str *s, const unsigned char *hash) {
  unsigned i;
  for (i = 0; i < TREE_HASH_BYTES; i++)
    sqlite3_str_appendf(s, "%02x", hash[i]);
}

static void store_comma(sqlite3_str *s) {
  if (sqlite3_str_length(s) > 1) sqlite3_str_appendchar(s, 1, ',');
}

static void store_affected_item(StoreRun *run, const char *name) {
  store_comma(run->affected);
  store_json_str(run->affected, name);
}

static int store_repoint_item(StoreRun *run, const char *ns, const char *name,
                              const char *old_name,
                              const unsigned char old_hash[TREE_HASH_BYTES],
                              const unsigned char new_hash[TREE_HASH_BYTES]) {
  if (run->txn_repoint_count == run->txn_repoint_cap) {
    uint32_t ncap = run->txn_repoint_cap == 0u ? 8u : run->txn_repoint_cap * 2u;
    StoreTxnRepoint *grown = realloc(run->txn_repoints, (size_t)ncap * sizeof *grown);
    if (grown == NULL) return store_db_fault(run, SQLITE_NOMEM, new_hash, name);
    run->txn_repoints = grown;
    run->txn_repoint_cap = ncap;
  }
  {
    size_t nlen = strlen(name);
    char *copy = malloc(nlen + 1u);
    if (copy == NULL) return store_db_fault(run, SQLITE_NOMEM, new_hash, name);
    memcpy(copy, name, nlen + 1u);
    run->txn_repoints[run->txn_repoint_count].name = copy;
    memcpy(run->txn_repoints[run->txn_repoint_count].old_hash, old_hash, TREE_HASH_BYTES);
    memcpy(run->txn_repoints[run->txn_repoint_count].new_hash, new_hash, TREE_HASH_BYTES);
    run->txn_repoint_count++;
  }
  store_comma(run->repointed);
  sqlite3_str_appendall(run->repointed, "{\"ns\":");
  store_json_str(run->repointed, ns);
  sqlite3_str_appendall(run->repointed, ",\"name\":");
  store_json_str(run->repointed, name);
  if (old_name != NULL) {
    sqlite3_str_appendall(run->repointed, ",\"old_name\":");
    store_json_str(run->repointed, old_name);
  }
  sqlite3_str_appendall(run->repointed, ",\"old\":\"");
  store_hex(run->repointed, old_hash);
  sqlite3_str_appendall(run->repointed, "\",\"new\":\"");
  store_hex(run->repointed, new_hash);
  sqlite3_str_appendall(run->repointed, "\"}");
  return 1;
}

static int store_insert_def(StoreRun *run, const unsigned char *hash, const char *kind,
                            const TreeBuf *tree, const unsigned char *type_hash, const char *name) {
  StoreArg a[4];
  int rc;
  a[0] = store_blob(hash, TREE_HASH_BYTES);
  a[1] = store_text(kind);
  a[2] = store_blob(tree->bytes, tree->len);
  a[3] = store_blob(type_hash, TREE_HASH_BYTES);
  rc = store_step(run->db, "INSERT OR IGNORE INTO defs (hash, kind, tree, type_hash) VALUES (?1, ?2, ?3, ?4)", a, 4, NULL);
  if (rc != SQLITE_DONE) return store_db_fault(run, rc, hash, name);
  if (sqlite3_changes(run->db) == 0) return 1;
  if (strcmp(kind, "type") == 0) {
    run->types++;
    return 1;
  }
  if (run->txn_fresh_count == run->txn_fresh_cap) {
    uint32_t ncap = run->txn_fresh_cap == 0u ? 8u : run->txn_fresh_cap * 2u;
    unsigned char *grown = realloc(run->txn_fresh, (size_t)ncap * TREE_HASH_BYTES);
    if (grown == NULL) return store_db_fault(run, SQLITE_NOMEM, hash, name);
    run->txn_fresh = grown;
    run->txn_fresh_cap = ncap;
  }
  memcpy(run->txn_fresh + (size_t)run->txn_fresh_count * TREE_HASH_BYTES, hash, TREE_HASH_BYTES);
  run->txn_fresh_count++;
  run->defs++;
  store_comma(run->fresh);
  sqlite3_str_appendchar(run->fresh, 1, '"');
  store_hex(run->fresh, hash);
  sqlite3_str_appendchar(run->fresh, 1, '"');
  return 1;
}

static int store_check(StoreRun *run, const unsigned char *hash, const char *name) {
  StoreArg a[2];
  int rc;
  a[0] = store_blob(hash, TREE_HASH_BYTES);
  a[1] = store_blob(run->checker_hash, TREE_HASH_BYTES);
  rc = store_step(run->db, "INSERT OR IGNORE INTO checks (hash, checker_hash, kind, verdict, cost) VALUES (?1, ?2, 'typed', 'ok', 0)", a, 2, NULL);
  return rc == SQLITE_DONE ? 1 : store_db_fault(run, rc, hash, name);
}

static int store_law_check(StoreRun *run, const unsigned char *hash, uint32_t cost, const char *name) {
  sqlite3_stmt *stmt = NULL;
  int rc = sqlite3_prepare_v2(
      run->db,
      "INSERT OR REPLACE INTO checks (hash, checker_hash, kind, verdict, cost)"
      " VALUES (?1, ?2, 'law', 'ok', ?3)",
      -1, &stmt, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(stmt, 1, hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(stmt, 2, run->checker_hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 3, (sqlite3_int64)cost);
  if (rc == SQLITE_OK) rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  if (rc != SQLITE_DONE) return store_db_fault(run, rc, hash, name);
  run->laws++;
  return 1;
}

static int store_ref(StoreRun *run, const unsigned char *from, const unsigned char *to, const char *name) {
  StoreArg a[2];
  int rc;
  a[0] = store_blob(from, TREE_HASH_BYTES);
  a[1] = store_blob(to, TREE_HASH_BYTES);
  rc = store_step(run->db, "INSERT OR IGNORE INTO refs (from_hash, to_hash) VALUES (?1, ?2)", a, 2, NULL);
  if (rc != SQLITE_DONE) return store_db_fault(run, rc, from, name);
  run->refs += (unsigned)sqlite3_changes(run->db);
  return 1;
}

static int store_in_machine(const Machine *m, const char *name) {
  uint32_t i;
  for (i = 0; i < m->def_count; i++) {
    if (m->defs[i].origin == ORIGIN_PROGRAM && strcmp(m->defs[i].name, name) == 0) return 1;
  }
  return 0;
}

static int store_name(StoreRun *run, const unsigned char *hash, const char *name) {
  unsigned char old[TREE_HASH_BYTES];
  StoreArg a[3];
  int rc;
  a[0] = store_text(run->ns);
  a[1] = store_text(name);
  a[2] = store_blob(hash, TREE_HASH_BYTES);
  rc = store_step(run->db, "SELECT hash FROM names WHERE namespace = ?1 AND name = ?2", a, 2, old);
  if (rc == SQLITE_MISMATCH) return store_db_fault(run, SQLITE_CORRUPT, hash, name);
  if (rc == SQLITE_DONE) {
    rc = store_step(run->db, "INSERT INTO names (namespace, name, hash) VALUES (?1, ?2, ?3)", a, 3, NULL);
    if (rc != SQLITE_DONE) return store_db_fault(run, rc, hash, name);
    run->names++;
    store_affected_item(run, name);
    return 1;
  }
  if (rc != SQLITE_ROW) return store_db_fault(run, rc, hash, name);
  if (memcmp(old, hash, TREE_HASH_BYTES) == 0) return 1;
  rc = store_step(run->db, "UPDATE names SET hash = ?3 WHERE namespace = ?1 AND name = ?2", a, 3, NULL);
  if (rc != SQLITE_DONE) return store_db_fault(run, rc, hash, name);
  run->moved++;
  store_affected_item(run, name);
  return store_repoint_item(run, run->ns, name, NULL, old, hash);
}

static int store_one(StoreRun *run, Machine *m, const TreeRefs *refs,
                     unsigned char *hashes, unsigned char *known, unsigned char *used, uint32_t i) {
  const char *name = m->defs[i].name;
  const unsigned char *hash = hashes + (size_t)i * TREE_HASH_BYTES;
  StoreDef d;
  uint32_t j;
  int ok;
  memset(used, 0, m->def_count);
  ok = store_hash_def(&d, m, refs, hashes, known, i)
      ? 1
      : store_fault(run, STORE_KIND_DEFINITION, NULL, name, "no canonical bytes");
  ok = ok && store_insert_def(run, d.type_hash, "type", &d.type, NULL, name);
  ok = ok && store_insert_def(run, hash, d.is_equiv_def ? "equiv" : "term", &d.term, d.type_hash, name);
  ok = ok && store_check(run, hash, name);
  for (j = 0; ok && j < m->def_count; j++)
    ok = !used[j] || store_ref(run, hash, hashes + (size_t)j * TREE_HASH_BYTES, name);
  ok = ok && store_name(run, hash, name);
  tree_buf_free(&d.term);
  tree_buf_free(&d.type);
  return ok;
}

static char *store_array_finish(sqlite3_str **s) {
  char *text;
  sqlite3_str_appendchar(*s, 1, ']');
  text = sqlite3_str_finish(*s);
  *s = NULL;
  return text;
}

static char *store_counts_json(StoreRun *run, const char *affected) {
  sqlite3_str *s = sqlite3_str_new(run->db);
  if (s == NULL) return NULL;
  sqlite3_str_appendall(s, "{\"verb\":");
  store_json_str(s, run->verb);
  sqlite3_str_appendall(s, ",\"ns\":");
  store_json_str(s, run->ns);
  if (strcmp(run->verb, "rename") == 0) {
    sqlite3_str_appendf(s, ",\"names\":%u,\"old\":", run->names);
    store_json_str(s, run->rename_old);
    sqlite3_str_appendall(s, ",\"new\":");
    store_json_str(s, run->rename_new);
  } else {
    sqlite3_str_appendf(s, ",\"defs\":%u,\"types\":%u,\"refs\":%u,\"names\":%u,\"repointed\":%u,\"rehashed\":%u,\"rechecked\":%u",
                        run->defs, run->types, run->refs, run->names, run->moved, run->rehashed, run->rechecked);
    if (run->has_vectors)
      sqlite3_str_appendf(s, ",\"vectors\":%u", run->vectors);
    if (run->has_laws)
      sqlite3_str_appendf(s, ",\"laws\":%u", run->laws);
  }
  sqlite3_str_appendall(s, ",\"affected\":");
  sqlite3_str_appendall(s, affected);
  sqlite3_str_appendchar(s, 1, '}');
  return sqlite3_str_finish(s);
}

static int store_txlog(StoreRun *run) {
  unsigned char root[TREE_HASH_BYTES];
  char *affected = store_array_finish(&run->affected);
  char *repointed = store_array_finish(&run->repointed);
  char *fresh = store_array_finish(&run->fresh);
  StoreArg a[4];
  int rc = SQLITE_NOMEM;
  int hook_failed = 0;
  if (affected != NULL && repointed != NULL && fresh != NULL) {
    rc = store_root_hash(run->db, root);
    if (rc == SQLITE_OK) {
      run->counts = store_counts_json(run, affected);
      if (run->counts == NULL) {
        rc = SQLITE_NOMEM;
      } else {
        if (run->txn_hook != NULL) {
          StoreTxnSummary summary;
          StoreFaultKind fk = STORE_KIND_TXN;
          char fname[STORE_TEXT_BYTES];
          char fcon[STORE_TEXT_BYTES];
          memset(&summary, 0, sizeof summary);
          fname[0] = '\0';
          fcon[0] = '\0';
          summary.ns = run->ns;
          summary.checker_hash = run->checker_hash;
          summary.base_root = run->base_root;
          summary.post_root = root;
          summary.targets = run->txn_targets;
          summary.target_count = run->txn_target_count;
          summary.defs = run->txn_defs;
          summary.def_count = run->txn_def_count;
          summary.new_hashes = run->txn_fresh;
          summary.new_hash_count = run->txn_fresh_count;
          summary.repoints = run->txn_repoints;
          summary.repoint_count = run->txn_repoint_count;
          summary.defs_count = run->defs;
          summary.types_count = run->types;
          summary.refs_count = run->refs;
          summary.names_count = run->names;
          summary.repointed_count = run->moved;
          summary.rehashed_count = run->rehashed;
          summary.rechecked_count = run->rechecked;
          summary.laws_count = run->laws;
          summary.law_cost = run->txn_law_cost;
          summary.counts_json = run->counts;
          if (!run->txn_hook(run->txn_hook_ctx, &summary, &fk,
                             fname, sizeof fname, fcon, sizeof fcon)) {
            store_fault(run, fk, NULL, fname, fcon[0] != '\0' ? fcon : "claim mismatch");
            hook_failed = 1;
          }
        }
        if (!hook_failed) {
          if (run->dry_run) {
            rc = SQLITE_DONE;
          } else {
            a[0] = store_text(repointed);
            a[1] = store_text(fresh);
            a[2] = store_blob(root, TREE_HASH_BYTES);
            a[3] = store_text(run->counts);
            rc = store_step(run->db, "INSERT INTO txlog (repointed, new_hashes, root_hash, counts) VALUES (?1, ?2, ?3, ?4)", a, 4, NULL);
          }
        }
      }
    }
  }
  sqlite3_free(affected);
  sqlite3_free(repointed);
  sqlite3_free(fresh);
  if (hook_failed) return 0;
  return rc == SQLITE_DONE ? 1 : store_db_fault(run, rc, NULL, "");
}

static StoreDep *store_dep_find(const StoreDeps *l, const unsigned char *old) {
  uint32_t i;
  for (i = 0; i < l->count; i++) {
    if (memcmp(l->items[i].old, old, TREE_HASH_BYTES) == 0) return &l->items[i];
  }
  return NULL;
}

static StoreDep *store_dep_push(StoreDeps *l, const unsigned char *old, const char *name) {
  StoreDep *hit;
  if (l->count == l->cap) {
    uint32_t cap = l->cap == 0 ? 8u : l->cap * 2u;
    StoreDep *grown = realloc(l->items, (size_t)cap * sizeof *grown);
    if (grown == NULL) return NULL;
    l->items = grown;
    l->cap = cap;
  }
  hit = &l->items[l->count];
  memset(hit, 0, sizeof *hit);
  memcpy(hit->old, old, TREE_HASH_BYTES);
  hit->name = sqlite3_mprintf("%s", name);
  if (hit->name == NULL) return NULL;
  l->count++;
  return hit;
}

static StoreDep *store_dep_add(StoreDeps *l, const unsigned char *old, const char *name) {
  StoreDep *hit = store_dep_find(l, old);
  return hit != NULL ? hit : store_dep_push(l, old, name);
}

static void store_deps_free(StoreDeps *l) {
  uint32_t i;
  for (i = 0; i < l->count; i++)
    sqlite3_free(l->items[i].name);
  free(l->items);
  memset(l, 0, sizeof *l);
}

static int store_set_add(StoreSet *s, const unsigned char *hash) {
  uint32_t i;
  for (i = 0; i < s->count; i++) {
    if (memcmp(s->hashes + (size_t)i * TREE_HASH_BYTES, hash, TREE_HASH_BYTES) == 0) return 1;
  }
  if (s->count == s->cap) {
    uint32_t cap = s->cap == 0 ? 8u : s->cap * 2u;
    unsigned char *grown = realloc(s->hashes, (size_t)cap * TREE_HASH_BYTES);
    if (grown == NULL) return 0;
    s->hashes = grown;
    s->cap = cap;
  }
  memcpy(s->hashes + (size_t)s->count * TREE_HASH_BYTES, hash, TREE_HASH_BYTES);
  s->count++;
  return 1;
}

static int store_rows(StoreRun *run, const char *sql, const unsigned char *hash, StoreDeps *rows) {
  sqlite3_stmt *st = NULL;
  int rc;
  int grown = 1;
  memset(rows, 0, sizeof *rows);
  rc = sqlite3_prepare_v2(run->db, sql, -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK && sqlite3_bind_parameter_count(st) >= 2)
    rc = sqlite3_bind_text(st, 2, run->ns, -1, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  while (grown && rc == SQLITE_ROW) {
    const void *h = sqlite3_column_blob(st, 0);
    const unsigned char *text = sqlite3_column_text(st, 1);
    if (h == NULL || sqlite3_column_bytes(st, 0) != (int)TREE_HASH_BYTES) {
      sqlite3_finalize(st);
      return store_db_fault(run, SQLITE_CORRUPT, hash, "");
    }
    grown = store_dep_push(rows, h, text == NULL ? "" : (const char *)text) != NULL;
    if (grown) rc = sqlite3_step(st);
  }
  sqlite3_finalize(st);
  if (!grown) return store_db_fault(run, SQLITE_NOMEM, hash, "");
  return rc == SQLITE_DONE ? 1 : store_db_fault(run, rc, hash, "");
}

static unsigned store_outside_text(const Machine *m, const StoreDeps *rows,
                                   const StoreDeps *d, char text[STORE_TEXT_BYTES]) {
  size_t used = (size_t)snprintf(text, STORE_TEXT_BYTES, "type change with dependents:");
  unsigned count = 0;
  uint32_t k;
  for (k = 0; k < rows->count; k++) {
    const StoreDep *in_d = d == NULL ? NULL : store_dep_find(d, rows->items[k].old);
    if (store_in_machine(m, rows->items[k].name) || (d != NULL && (in_d == NULL || in_d->recheck))) continue;
    count++;
    if (used < STORE_TEXT_BYTES) used += (size_t)snprintf(text + used, STORE_TEXT_BYTES - used, " %s", rows->items[k].name);
  }
  return count;
}

/* Scans program definition I of M. If (ns, name) already points at another
 * hash OLD, records OLD in plan->c0. A type change with an outside dependent
 * refuses the add. Otherwise transitive outside dependents in ns go to plan->d. */
static int store_scan_one(StoreRun *run, Machine *m, const TreeRefs *refs,
                          unsigned char *hashes, unsigned char *known, StorePlan *plan, uint32_t i) {
  const char *name = m->defs[i].name;
  const unsigned char *hash = hashes + (size_t)i * TREE_HASH_BYTES;
  unsigned char old[TREE_HASH_BYTES];
  unsigned char old_type[TREE_HASH_BYTES];
  char text[STORE_TEXT_BYTES];
  StoreDeps rows;
  StoreDep *dep;
  StoreDef d;
  StoreArg a[2];
  uint32_t k;
  int rc;
  int is_type_def;
  int ok = store_hash_def(&d, m, refs, hashes, known, i)
      ? 1
      : store_fault(run, STORE_KIND_DEFINITION, NULL, name, "no canonical bytes");
  is_type_def = d.is_type_def;
  tree_buf_free(&d.term);
  tree_buf_free(&d.type);
  if (!ok) return 0;
  a[0] = store_text(run->ns);
  a[1] = store_text(name);
  rc = store_step(run->db, "SELECT hash FROM names WHERE namespace = ?1 AND name = ?2", a, 2, old);
  if (rc == SQLITE_DONE) return 1;
  if (rc != SQLITE_ROW) return store_db_fault(run, rc == SQLITE_MISMATCH ? SQLITE_CORRUPT : rc, hash, name);
  if (memcmp(old, hash, TREE_HASH_BYTES) == 0) return 1;
  a[0] = store_blob(old, TREE_HASH_BYTES);
  rc = store_step(run->db, STORE_TYPE_SQL, a, 1, old_type);
  if (rc != SQLITE_ROW) return store_db_fault(run, rc == SQLITE_DONE || rc == SQLITE_MISMATCH ? SQLITE_CORRUPT : rc, old, name);
  if (store_dep_add(&plan->c0, old, name) == NULL) return store_db_fault(run, SQLITE_NOMEM, hash, name);
  memset(&rows, 0, sizeof rows);
  ok = memcmp(old_type, d.type_hash, TREE_HASH_BYTES) == 0 || store_rows(run, STORE_DIRECT_SQL, old, &rows);
  ok = ok && (store_outside_text(m, &rows, NULL, text) == 0 || store_fault(run, STORE_KIND_TYPE, hash, name, text));
  store_deps_free(&rows);
  ok = ok && store_rows(run, STORE_NS_DEPENDENTS_SQL, old, &rows);
  for (k = 0; ok && k < rows.count; k++) {
    if (store_in_machine(m, rows.items[k].name)) continue;
    dep = store_dep_add(&plan->d, rows.items[k].old, rows.items[k].name);
    if (dep == NULL) {
      ok = store_db_fault(run, SQLITE_NOMEM, hash, name);
      break;
    }
    dep->recheck = dep->recheck || is_type_def;
  }
  store_deps_free(&rows);
  return ok;
}

static int store_load_term(StoreRun *run, const unsigned char *hash, const char *name,
                           unsigned char **bytes, size_t *len,
                           unsigned char type_hash[TREE_HASH_BYTES], int *is_equiv_out);

static int store_load_type(sqlite3 *db, const unsigned char *type_hash,
                           unsigned char **bytes, size_t *len, int *rc_out) {
  sqlite3_stmt *st = NULL;
  const void *blob;
  int blob_len;
  int rc;
  *bytes = NULL;
  *len = 0u;
  rc = sqlite3_prepare_v2(db, "SELECT tree FROM defs WHERE hash = ?1 AND kind = 'type'", -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, type_hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  if (rc != SQLITE_ROW) {
    sqlite3_finalize(st);
    if (rc_out != NULL) *rc_out = rc == SQLITE_DONE ? SQLITE_CORRUPT : rc;
    return 0;
  }
  blob = sqlite3_column_blob(st, 0);
  if (blob == NULL) {
    int err = sqlite3_errcode(db);
    sqlite3_finalize(st);
    if (rc_out != NULL) *rc_out = err == SQLITE_NOMEM ? SQLITE_NOMEM : SQLITE_CORRUPT;
    return 0;
  }
  blob_len = sqlite3_column_bytes(st, 0);
  if (blob_len <= 0) {
    sqlite3_finalize(st);
    if (rc_out != NULL) *rc_out = SQLITE_CORRUPT;
    return 0;
  }
  *bytes = malloc((size_t)blob_len + 1u);
  if (*bytes == NULL) {
    sqlite3_finalize(st);
    if (rc_out != NULL) *rc_out = SQLITE_NOMEM;
    return 0;
  }
  memcpy(*bytes, blob, (size_t)blob_len);
  *len = (size_t)blob_len;
  sqlite3_finalize(st);
  if (rc_out != NULL) *rc_out = SQLITE_OK;
  return 1;
}

#define STORE_ALIAS_SCAN_MAX_DEPTH 64u

typedef struct {
  sqlite3 *db;
  const unsigned char *mutated;
  size_t mutated_count;
  unsigned alias_depth;
  int sql_rc;
} StoreTypeScanCtx;

static int store_load_term_raw(sqlite3 *db, const unsigned char *hash,
                               unsigned char **bytes, size_t *len, int *rc_out) {
  sqlite3_stmt *st = NULL;
  const void *blob;
  int blob_len;
  int rc;
  *bytes = NULL;
  *len = 0u;
  rc = sqlite3_prepare_v2(db, "SELECT tree FROM defs WHERE hash = ?1 AND kind IN ('term','equiv')", -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  if (rc != SQLITE_ROW) {
    sqlite3_finalize(st);
    if (rc_out != NULL) *rc_out = rc == SQLITE_DONE ? SQLITE_CORRUPT : rc;
    return 0;
  }
  blob = sqlite3_column_blob(st, 0);
  if (blob == NULL) {
    int err = sqlite3_errcode(db);
    sqlite3_finalize(st);
    if (rc_out != NULL) *rc_out = err == SQLITE_NOMEM ? SQLITE_NOMEM : SQLITE_CORRUPT;
    return 0;
  }
  blob_len = sqlite3_column_bytes(st, 0);
  if (blob_len <= 0) {
    sqlite3_finalize(st);
    if (rc_out != NULL) *rc_out = SQLITE_CORRUPT;
    return 0;
  }
  *bytes = malloc((size_t)blob_len + 1u);
  if (*bytes == NULL) {
    sqlite3_finalize(st);
    if (rc_out != NULL) *rc_out = SQLITE_NOMEM;
    return 0;
  }
  memcpy(*bytes, blob, (size_t)blob_len);
  *len = (size_t)blob_len;
  sqlite3_finalize(st);
  if (rc_out != NULL) *rc_out = SQLITE_OK;
  return 1;
}

static int store_alias_type_simple(void *ctx, const unsigned char hash[TREE_HASH_BYTES]) {
  StoreTypeScanCtx *sc = ctx;
  unsigned char *bytes = NULL;
  size_t len = 0u;
  int rc = SQLITE_OK;
  int simple;
  if (sc->alias_depth >= STORE_ALIAS_SCAN_MAX_DEPTH) return 0;
  if (!store_load_term_raw(sc->db, hash, &bytes, &len, &rc)) {
    sc->sql_rc = rc;
    return -1;
  }
  sc->alias_depth++;
  simple = tree_is_simple_type_alias(bytes, len, sc->mutated, sc->mutated_count,
                                     store_alias_type_simple, sc);
  sc->alias_depth--;
  free(bytes);
  if (simple < 0 && sc->sql_rc == SQLITE_OK) sc->sql_rc = SQLITE_CORRUPT;
  return simple;
}

static int store_ref_type_simple(void *ctx, const unsigned char hash[TREE_HASH_BYTES]) {
  StoreTypeScanCtx *sc = ctx;
  unsigned char type_hash[TREE_HASH_BYTES];
  StoreArg a = store_blob(hash, TREE_HASH_BYTES);
  unsigned char *bytes = NULL;
  size_t len = 0u;
  int rc = store_step(sc->db, STORE_TYPE_SQL, &a, 1, type_hash);
  int simple;
  if (rc != SQLITE_ROW) {
    sc->sql_rc = (rc == SQLITE_DONE || rc == SQLITE_MISMATCH) ? SQLITE_CORRUPT : rc;
    return -1;
  }
  if (!store_load_type(sc->db, type_hash, &bytes, &len, &rc)) {
    sc->sql_rc = rc;
    return -1;
  }
  simple = tree_is_simple_type(bytes, len);
  free(bytes);
  if (simple < 0) sc->sql_rc = SQLITE_CORRUPT;
  return simple;
}

/* Soundness gate for zero-recheck same-type rehash: checks that DEP's stored
 * type, term, term-level DEF references, and unmutated type aliases in lambda
 * annotations stay inside the strictly non-dependent simply-typed fragment. */
static int store_dep_rehash_safe(StoreRun *run, const StoreDep *dep,
                                 const unsigned char *mutated, size_t mutated_count,
                                 int *safe) {
  unsigned char type_hash[TREE_HASH_BYTES];
  unsigned char *term_bytes = NULL;
  size_t term_len = 0u;
  unsigned char *type_bytes = NULL;
  size_t type_len = 0u;
  int sql_rc = SQLITE_OK;
  int simple_type;
  int simple_term;
  StoreTypeScanCtx sc;
  *safe = 0;
  if (!store_load_term(run, dep->old, dep->name, &term_bytes, &term_len, type_hash, NULL))
    return 0;
  if (!store_load_type(run->db, type_hash, &type_bytes, &type_len, &sql_rc)) {
    free(term_bytes);
    return store_db_fault(run, sql_rc, dep->old, dep->name);
  }
  simple_type = tree_is_simple_type(type_bytes, type_len);
  free(type_bytes);
  if (simple_type < 0) {
    free(term_bytes);
    return store_db_fault(run, SQLITE_CORRUPT, dep->old, dep->name);
  }
  if (simple_type == 0) {
    free(term_bytes);
    return 1;
  }
  sc.db = run->db;
  sc.mutated = mutated;
  sc.mutated_count = mutated_count;
  sc.alias_depth = 0u;
  sc.sql_rc = SQLITE_OK;
  simple_term = tree_is_simple_term(term_bytes, term_len, mutated, mutated_count,
                                    store_ref_type_simple, store_alias_type_simple, &sc);
  free(term_bytes);
  if (simple_term < 0) {
    return store_db_fault(run, sc.sql_rc != SQLITE_OK ? sc.sql_rc : SQLITE_CORRUPT,
                          dep->old, dep->name);
  }
  *safe = simple_term;
  return 1;
}

/* Marks any dependent in D that lacks a valid checks row for CHECKER_HASH or
 * lies outside the sound non-dependent rehash fragment as requiring a checker
 * call, then closes R downward over refs in D so recheck has all needed defs. */
static int store_classify(StoreRun *run, StorePlan *plan) {
  StoreDeps rows;
  unsigned char *mutated = NULL;
  size_t mutated_count = (size_t)plan->c0.count + (size_t)plan->d.count;
  uint32_t i;
  uint32_t k;
  int ok = 1;
  int grew = 1;
  if (mutated_count > 0u) {
    mutated = malloc(mutated_count * TREE_HASH_BYTES);
    if (mutated == NULL) return store_db_fault(run, SQLITE_NOMEM, NULL, "");
    for (i = 0; i < plan->c0.count; i++)
      memcpy(mutated + (size_t)i * TREE_HASH_BYTES, plan->c0.items[i].old, TREE_HASH_BYTES);
    for (i = 0; i < plan->d.count; i++)
      memcpy(mutated + ((size_t)plan->c0.count + (size_t)i) * TREE_HASH_BYTES,
             plan->d.items[i].old, TREE_HASH_BYTES);
  }
  for (i = 0; ok && i < plan->d.count; i++) {
    int valid = 1;
    int safe = 0;
    if (!plan->d.items[i].recheck) {
      int rc = store_check_valid(run->db, plan->d.items[i].old, run->checker_hash, &valid);
      if (rc != SQLITE_OK) {
        free(mutated);
        return store_db_fault(run, rc, plan->d.items[i].old, plan->d.items[i].name);
      }
      if (!valid) {
        plan->d.items[i].recheck = 1;
      } else {
        ok = store_dep_rehash_safe(run, &plan->d.items[i], mutated, mutated_count, &safe);
        if (ok && !safe) plan->d.items[i].recheck = 1;
      }
    }
  }
  free(mutated);
  while (ok && grew) {
    grew = 0;
    for (i = 0; ok && i < plan->d.count; i++) {
      if (!plan->d.items[i].recheck) continue;
      ok = store_rows(run, STORE_REFS_SQL, plan->d.items[i].old, &rows);
      for (k = 0; ok && k < rows.count; k++) {
        StoreDep *t = store_dep_find(&plan->d, rows.items[k].old);
        if (t == NULL || t->recheck) continue;
        t->recheck = 1;
        grew = 1;
      }
      store_deps_free(&rows);
    }
  }
  return ok;
}

/* Builds plan->keep: every recheck member of D plus stored context definitions
 * they reach through refs (not already in M). */
static int store_keep(StoreRun *run, const Machine *m, StorePlan *plan) {
  StoreDeps rows;
  StoreDeps named;
  uint32_t i;
  uint32_t k;
  int ok = 1;
  for (i = 0; ok && i < plan->d.count; i++) {
    if (plan->d.items[i].recheck && !store_set_add(&plan->keep, plan->d.items[i].old))
      return store_db_fault(run, SQLITE_NOMEM, NULL, "");
  }
  for (i = 0; ok && i < plan->keep.count; i++) {
    ok = store_rows(run, STORE_REFS_SQL, plan->keep.hashes + (size_t)i * TREE_HASH_BYTES, &rows);
    for (k = 0; ok && k < rows.count; k++) {
      uint32_t j;
      int any_in_m = 0;
      ok = store_rows(run, STORE_NAMES_BY_HASH_SQL, rows.items[k].old, &named);
      for (j = 0; ok && j < named.count; j++)
        any_in_m = any_in_m || store_in_machine(m, named.items[j].name);
      if (ok && named.count > 0 && !any_in_m) {
        if (!store_set_add(&plan->keep, rows.items[k].old))
          ok = store_db_fault(run, SQLITE_NOMEM, NULL, "");
      }
      store_deps_free(&named);
    }
    store_deps_free(&rows);
  }
  return ok;
}

static Machine *store_recheck(StoreRun *run, const StorePlan *plan, Machine *m,
                              StoreRecheck recheck, void *ctx, FILE *out) {
  const StoreDep *first = NULL;
  Machine *stored;
  uint32_t i;
  for (i = 0; i < plan->d.count && first == NULL; i++) {
    if (plan->d.items[i].recheck) first = &plan->d.items[i];
  }
  if (recheck == NULL) {
    store_fault(run, STORE_KIND_TYPE, first == NULL ? NULL : first->old,
                first == NULL ? "" : first->name, "repoint with dependents");
    return NULL;
  }
  stored = recheck(ctx, run->db, run->ns, m, plan->keep.hashes, plan->keep.count, out, &run->printed);
  if (stored == NULL)
    store_fault(run, STORE_KIND_DEFINITION, NULL, first == NULL ? "" : first->name, "re-check failed");
  return stored;
}

static int store_finals(StoreRun *run, const Machine *stored, const unsigned char *hashes,
                        StoreDeps *l, int all) {
  uint32_t i;
  uint32_t j;
  int ok = 1;
  for (i = 0; ok && i < l->count; i++) {
    StoreDep *dep = &l->items[i];
    if (!all && !dep->recheck) continue;
    for (j = 0; j < stored->def_count && !dep->done; j++) {
      if (stored->defs[j].origin != ORIGIN_PROGRAM || strcmp(stored->defs[j].name, dep->name) != 0) continue;
      memcpy(dep->now, hashes + (size_t)j * TREE_HASH_BYTES, TREE_HASH_BYTES);
      dep->done = 1;
    }
    if (!all) run->rechecked++;
    ok = dep->done || store_fault(run, STORE_KIND_DEFINITION, dep->old, dep->name, "re-check lost a definition");
  }
  return ok;
}

static int store_type_channel(StoreRun *run, const Machine *m, StorePlan *plan) {
  unsigned char old_type[TREE_HASH_BYTES];
  unsigned char new_type[TREE_HASH_BYTES];
  char text[STORE_TEXT_BYTES];
  StoreDeps rows;
  StoreArg a;
  uint32_t i;
  int ok = 1;
  for (i = 0; ok && i < plan->d.count; i++) {
    StoreDep *dep = &plan->d.items[i];
    int rc;
    if (!dep->recheck || memcmp(dep->old, dep->now, TREE_HASH_BYTES) == 0) continue;
    a = store_blob(dep->old, TREE_HASH_BYTES);
    rc = store_step(run->db, STORE_TYPE_SQL, &a, 1, old_type);
    if (rc != SQLITE_ROW)
      return store_db_fault(run, rc == SQLITE_DONE || rc == SQLITE_MISMATCH ? SQLITE_CORRUPT : rc, dep->old, dep->name);
    a = store_blob(dep->now, TREE_HASH_BYTES);
    rc = store_step(run->db, STORE_TYPE_SQL, &a, 1, new_type);
    if (rc != SQLITE_ROW)
      return store_db_fault(run, rc == SQLITE_DONE || rc == SQLITE_MISMATCH ? SQLITE_CORRUPT : rc, dep->now, dep->name);
    if (memcmp(old_type, new_type, TREE_HASH_BYTES) == 0) continue;
    ok = store_rows(run, STORE_DIRECT_SQL, dep->old, &rows);
    ok = ok && (store_outside_text(m, &rows, &plan->d, text) == 0
                || store_fault(run, STORE_KIND_TYPE, dep->now, dep->name, text));
    store_deps_free(&rows);
  }
  return ok;
}

static const unsigned char *store_final(const StorePlan *plan, const unsigned char *t) {
  const StoreDep *dep = store_dep_find(&plan->c0, t);
  if (dep == NULL) dep = store_dep_find(&plan->d, t);
  if (dep == NULL) return t;
  return dep->done ? dep->now : NULL;
}

static int store_load_term(StoreRun *run, const unsigned char *hash, const char *name,
                           unsigned char **bytes, size_t *len,
                           unsigned char type_hash[TREE_HASH_BYTES], int *is_equiv_out) {
  sqlite3_stmt *st = NULL;
  const void *th;
  const void *blob;
  const unsigned char *ktext;
  int blob_len;
  int rc;
  *bytes = NULL;
  *len = 0u;
  if (is_equiv_out != NULL) *is_equiv_out = 0;
  rc = sqlite3_prepare_v2(run->db, "SELECT tree, type_hash, kind FROM defs WHERE hash = ?1 AND kind IN ('term','equiv')", -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  if (rc != SQLITE_ROW) {
    sqlite3_finalize(st);
    return store_db_fault(run, rc == SQLITE_DONE ? SQLITE_CORRUPT : rc, hash, name);
  }
  th = sqlite3_column_blob(st, 1);
  if (th == NULL) {
    int err = sqlite3_errcode(run->db);
    sqlite3_finalize(st);
    return store_db_fault(run, err == SQLITE_NOMEM ? SQLITE_NOMEM : SQLITE_CORRUPT, hash, name);
  }
  if (sqlite3_column_bytes(st, 1) != (int)TREE_HASH_BYTES) {
    sqlite3_finalize(st);
    return store_db_fault(run, SQLITE_CORRUPT, hash, name);
  }
  blob = sqlite3_column_blob(st, 0);
  if (blob == NULL) {
    int err = sqlite3_errcode(run->db);
    sqlite3_finalize(st);
    return store_db_fault(run, err == SQLITE_NOMEM ? SQLITE_NOMEM : SQLITE_CORRUPT, hash, name);
  }
  blob_len = sqlite3_column_bytes(st, 0);
  if (blob_len <= 0) {
    sqlite3_finalize(st);
    return store_db_fault(run, SQLITE_CORRUPT, hash, name);
  }
  *bytes = malloc((size_t)blob_len + 1u);
  if (*bytes == NULL) {
    sqlite3_finalize(st);
    return store_db_fault(run, SQLITE_NOMEM, hash, name);
  }
  memcpy(*bytes, blob, (size_t)blob_len);
  memcpy(type_hash, th, TREE_HASH_BYTES);
  *len = (size_t)blob_len;
  ktext = sqlite3_column_text(st, 2);
  if (is_equiv_out != NULL)
    *is_equiv_out = ktext != NULL && strcmp((const char *)ktext, "equiv") == 0;
  sqlite3_finalize(st);
  return 1;
}

static int store_rehash_write(StoreRun *run, const StorePlan *plan,
                              StoreDep *dep, const StoreDeps *targets,
                              const TreeBuf *term, const unsigned char *type_hash,
                              int is_equiv) {
  unsigned char now[TREE_HASH_BYTES];
  StoreArg a[3];
  uint32_t k;
  int rc;
  int ok;
  store_def_hash(now, term, type_hash);
  ok = store_insert_def(run, now, is_equiv ? "equiv" : "term", term, type_hash, dep->name);
  for (k = 0; ok && k < targets->count; k++)
    ok = store_ref(run, now, store_final(plan, targets->items[k].old), dep->name);
  if (ok) {
    a[0] = store_blob(dep->old, TREE_HASH_BYTES);
    a[1] = store_blob(now, TREE_HASH_BYTES);
    a[2] = store_blob(run->checker_hash, TREE_HASH_BYTES);
    rc = store_step(run->db,
      "INSERT OR IGNORE INTO checks (hash, checker_hash, kind, verdict, cost)"
      " SELECT ?2, checker_hash, kind, verdict, cost FROM checks"
      " WHERE hash = ?1 AND checker_hash = ?3 AND kind = 'typed' AND verdict = 'ok'", a, 3, NULL);
    ok = rc == SQLITE_DONE || store_db_fault(run, rc, dep->old, dep->name);
  }
  if (!ok) return 0;
  memcpy(dep->now, now, TREE_HASH_BYTES);
  run->rehashed++;
  return 1;
}

static int store_rehash_one(StoreRun *run, const StorePlan *plan,
                            StoreDep *dep, const StoreDeps *targets) {
  unsigned char type_hash[TREE_HASH_BYTES];
  unsigned char *olds = malloc(((size_t)targets->count + 1u) * TREE_HASH_BYTES);
  unsigned char *news = malloc(((size_t)targets->count + 1u) * TREE_HASH_BYTES);
  unsigned char *bytes = NULL;
  TreeBuf term;
  size_t len = 0u;
  size_t pairs = 0u;
  size_t hits = 0u;
  uint32_t k;
  int is_equiv = 0;
  int ok = olds != NULL && news != NULL ? 1 : store_db_fault(run, SQLITE_NOMEM, dep->old, dep->name);
  tree_buf_init(&term);
  for (k = 0; ok && k < targets->count; k++) {
    const unsigned char *to = store_final(plan, targets->items[k].old);
    if (memcmp(to, targets->items[k].old, TREE_HASH_BYTES) == 0) continue;
    memcpy(olds + pairs * TREE_HASH_BYTES, targets->items[k].old, TREE_HASH_BYTES);
    memcpy(news + pairs * TREE_HASH_BYTES, to, TREE_HASH_BYTES);
    pairs++;
  }
  ok = ok && store_load_term(run, dep->old, dep->name, &bytes, &len, type_hash, &is_equiv);
  ok = ok && (pairs == 0u || tree_map_refs(&term, bytes, len, olds, news, pairs, &hits)
              || store_db_fault(run, SQLITE_CORRUPT, dep->old, dep->name));
  memcpy(dep->now, dep->old, TREE_HASH_BYTES);
  dep->done = 1;
  ok = ok && (hits == 0u || store_rehash_write(run, plan, dep, targets, &term, type_hash, is_equiv));
  tree_buf_free(&term);
  free(bytes);
  free(olds);
  free(news);
  return ok;
}

typedef struct {
  uint32_t dep_index;
  char *name;
} StoreSnapName;

typedef struct {
  StoreSnapName *items;
  uint32_t count;
  uint32_t cap;
} StoreSnapNames;

static int store_snap_push(StoreSnapNames *snap, uint32_t dep_index, const char *name) {
  char *copy;
  if (snap->count == snap->cap) {
    uint32_t cap = snap->cap == 0u ? 8u : snap->cap * 2u;
    StoreSnapName *grown = realloc(snap->items, (size_t)cap * sizeof *grown);
    if (grown == NULL) return 0;
    snap->items = grown;
    snap->cap = cap;
  }
  copy = sqlite3_mprintf("%s", name);
  if (copy == NULL) return 0;
  snap->items[snap->count].dep_index = dep_index;
  snap->items[snap->count].name = copy;
  snap->count++;
  return 1;
}

static void store_snap_free(StoreSnapNames *snap) {
  uint32_t i;
  for (i = 0; i < snap->count; i++)
    sqlite3_free(snap->items[i].name);
  free(snap->items);
  memset(snap, 0, sizeof *snap);
}

static int store_rehash(StoreRun *run, const Machine *stored, StorePlan *plan) {
  StoreDeps rows;
  StoreSnapNames snap;
  uint32_t i;
  uint32_t k;
  int ok = 1;
  int moved = 1;
  memset(&snap, 0, sizeof snap);
  /* Snapshot all non-stored names pointing to pending rehash hashes before
   * mutating names, so hash swaps or convergence cannot clobber earlier updates. */
  for (i = 0; ok && i < plan->d.count; i++) {
    if (plan->d.items[i].done) continue;
    ok = store_rows(run, STORE_NAMES_BY_HASH_SQL, plan->d.items[i].old, &rows);
    for (k = 0; ok && k < rows.count; k++) {
      const char *nname = rows.items[k].name;
      if (store_in_machine(stored, nname)) continue;
      if (!store_snap_push(&snap, i, nname)) {
        ok = store_db_fault(run, SQLITE_NOMEM, plan->d.items[i].old, nname);
        break;
      }
    }
    store_deps_free(&rows);
  }
  while (ok && moved) {
    moved = 0;
    for (i = 0; ok && i < plan->d.count; i++) {
      int ready;
      if (plan->d.items[i].done) continue;
      ok = store_rows(run, STORE_REFS_SQL, plan->d.items[i].old, &rows);
      ready = ok;
      for (k = 0; ready && k < rows.count; k++)
        ready = store_final(plan, rows.items[k].old) != NULL;
      ok = ok && (!ready || store_rehash_one(run, plan, &plan->d.items[i], &rows));
      moved = moved || ready;
      store_deps_free(&rows);
    }
  }
  for (i = 0; ok && i < plan->d.count; i++)
    ok = plan->d.items[i].done || store_db_fault(run, SQLITE_CORRUPT, plan->d.items[i].old, plan->d.items[i].name);
  for (i = 0; ok && i < snap.count; i++) {
    const StoreDep *dep = &plan->d.items[snap.items[i].dep_index];
    const char *nname = snap.items[i].name;
    StoreArg a[3];
    int rc;
    if (memcmp(dep->old, dep->now, TREE_HASH_BYTES) == 0) continue;
    a[0] = store_blob(dep->now, TREE_HASH_BYTES);
    a[1] = store_text(run->ns);
    a[2] = store_text(nname);
    rc = store_step(run->db, "UPDATE names SET hash = ?1 WHERE namespace = ?2 AND name = ?3", a, 3, NULL);
    ok = rc == SQLITE_DONE || store_db_fault(run, rc, dep->old, nname);
    if (ok) {
      run->moved++;
      store_affected_item(run, nname);
      ok = store_repoint_item(run, run->ns, nname, NULL, dep->old, dep->now);
    }
  }
  store_snap_free(&snap);
  return ok;
}

static int store_slots(StoreRun *run, Machine *m, TreeRefs *refs,
                       unsigned char **hashes, unsigned char **known, unsigned char **used) {
  size_t slots = m->def_count == 0 ? 1u : (size_t)m->def_count;
  free(*hashes);
  free(*known);
  free(*used);
  *hashes = calloc(slots, TREE_HASH_BYTES);
  *known = calloc(slots, 1u);
  *used = calloc(slots, 1u);
  refs->m = m;
  refs->hashes = *hashes;
  refs->known = *known;
  refs->used = *used;
  return *hashes != NULL && *known != NULL && *used != NULL ? 1 : store_db_fault(run, SQLITE_NOMEM, NULL, "");
}

static void store_run_init(StoreRun *run, sqlite3 *db, const char *verb,
                           const char *ns, const unsigned char *checker_hash) {
  memset(run, 0, sizeof *run);
  run->db = db;
  run->verb = verb;
  run->ns = ns;
  run->checker_hash = checker_hash;
  run->affected = sqlite3_str_new(db);
  run->repointed = sqlite3_str_new(db);
  run->fresh = sqlite3_str_new(db);
  sqlite3_str_appendchar(run->affected, 1, '[');
  sqlite3_str_appendchar(run->repointed, 1, '[');
  sqlite3_str_appendchar(run->fresh, 1, '[');
}

static int store_run_end(StoreRun *run, int ok, FILE *out) {
  uint32_t i;
  ok = ok && store_txlog(run);
  if (ok && !run->dry_run) ok = store_exec(run, "COMMIT");
  if (!ok || run->dry_run) sqlite3_exec(run->db, "ROLLBACK", NULL, NULL, NULL);
  if (ok)
    fprintf(out, "%s\n", run->counts);
  else if (!run->printed)
    store_print_fault(run, out);
  if (run->affected != NULL) sqlite3_free(sqlite3_str_finish(run->affected));
  if (run->repointed != NULL) sqlite3_free(sqlite3_str_finish(run->repointed));
  if (run->fresh != NULL) sqlite3_free(sqlite3_str_finish(run->fresh));
  for (i = 0u; i < run->txn_repoint_count; i++) free(run->txn_repoints[i].name);
  free(run->txn_repoints);
  free(run->txn_fresh);
  sqlite3_free(run->counts);
  run->counts = NULL;
  return ok ? 0 : 1;
}

int store_vector_put(sqlite3 *db, const unsigned char def_hash[TREE_HASH_BYTES],
                     const unsigned char model_hash[TREE_HASH_BYTES],
                     const unsigned char vec[STORE_VEC_BYTES]) {
  StoreArg a[3];
  int rc;
  if (db == NULL || def_hash == NULL || model_hash == NULL || vec == NULL)
    return SQLITE_MISUSE;
  a[0] = store_blob(def_hash, TREE_HASH_BYTES);
  a[1] = store_blob(model_hash, TREE_HASH_BYTES);
  a[2] = store_blob(vec, STORE_VEC_BYTES);
  rc = store_step(db, "INSERT OR REPLACE INTO vectors (def_hash, model_hash, vec) VALUES (?1, ?2, ?3)",
                  a, 3, NULL);
  return rc == SQLITE_DONE ? SQLITE_OK : rc;
}

int store_vector_get(sqlite3 *db, const unsigned char def_hash[TREE_HASH_BYTES],
                     const unsigned char model_hash[TREE_HASH_BYTES],
                     unsigned char vec_out[STORE_VEC_BYTES], int *found) {
  sqlite3_stmt *stmt = NULL;
  int rc;
  if (found != NULL) *found = 0;
  if (db == NULL || def_hash == NULL || model_hash == NULL || vec_out == NULL || found == NULL)
    return SQLITE_MISUSE;
  rc = sqlite3_prepare_v2(db, "SELECT vec FROM vectors WHERE def_hash = ?1 AND model_hash = ?2",
                          -1, &stmt, NULL);
  if (rc == SQLITE_OK)
    rc = sqlite3_bind_blob(stmt, 1, def_hash, TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK)
    rc = sqlite3_bind_blob(stmt, 2, model_hash, TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(stmt);
  if (rc == SQLITE_ROW) {
    if (sqlite3_column_type(stmt, 0) == SQLITE_BLOB
        && sqlite3_column_bytes(stmt, 0) == (int)STORE_VEC_BYTES
        && sqlite3_column_blob(stmt, 0) != NULL) {
      memcpy(vec_out, sqlite3_column_blob(stmt, 0), STORE_VEC_BYTES);
      *found = 1;
      rc = SQLITE_OK;
    } else {
      rc = SQLITE_CORRUPT;
    }
  } else if (rc == SQLITE_DONE) {
    *found = 0;
    rc = SQLITE_OK;
  }
  sqlite3_finalize(stmt);
  return rc;
}

int store_lookup_name(sqlite3 *db, const char *ns, const char *name,
                      unsigned char hash_out[TREE_HASH_BYTES], int *found) {
  StoreArg a[2];
  int rc;
  if (found != NULL) *found = 0;
  if (db == NULL || ns == NULL || name == NULL || hash_out == NULL || found == NULL)
    return SQLITE_MISUSE;
  a[0] = store_text(ns);
  a[1] = store_text(name);
  rc = store_step(db, "SELECT hash FROM names WHERE namespace = ?1 AND name = ?2", a, 2, hash_out);
  if (rc == SQLITE_ROW) {
    *found = 1;
    return SQLITE_OK;
  }
  if (rc == SQLITE_DONE) {
    *found = 0;
    return SQLITE_OK;
  }
  return rc == SQLITE_MISMATCH ? SQLITE_CORRUPT : rc;
}

static int64_t store_vec_blob_dot(const unsigned char a[STORE_VEC_BYTES],
                                  const unsigned char b[STORE_VEC_BYTES]) {
  int64_t sum = 0;
  uint32_t i;
  for (i = 0u; i < 768u; i++) {
    uint16_t ua = (uint16_t)a[2u * i] | ((uint16_t)a[2u * i + 1u] << 8u);
    uint16_t ub = (uint16_t)b[2u * i] | ((uint16_t)b[2u * i + 1u] << 8u);
    int32_t sa = ua >= 32768u ? (int32_t)ua - 65536 : (int32_t)ua;
    int32_t sb = ub >= 32768u ? (int32_t)ub - 65536 : (int32_t)ub;
    sum += (int64_t)sa * (int64_t)sb;
  }
  return sum;
}

static int store_topk_before(const StoreTopKItem *x, const StoreTopKItem *y) {
  int cmp;
  if (x->score != y->score) return x->score > y->score;
  cmp = memcmp(x->hash, y->hash, TREE_HASH_BYTES);
  if (cmp != 0) return cmp < 0;
  return strcmp(x->name, y->name) < 0;
}

void store_topk_free(StoreTopK *topk) {
  uint32_t i;
  if (topk == NULL) return;
  for (i = 0u; i < topk->count; i++) free(topk->items[i].name);
  free(topk->items);
  topk->items = NULL;
  topk->count = 0u;
}

int store_topk_vectors(sqlite3 *db, const char *ns,
                       const unsigned char model_hash[TREE_HASH_BYTES],
                       const unsigned char query_vec[STORE_VEC_BYTES],
                       uint32_t k, StoreTopK *out) {
  sqlite3_stmt *stmt = NULL;
  StoreTopKItem *items = NULL;
  uint32_t count = 0u;
  uint32_t cap = 0u;
  uint32_t i;
  int rc;
  if (out != NULL) {
    out->items = NULL;
    out->count = 0u;
  }
  if (db == NULL || ns == NULL || model_hash == NULL || query_vec == NULL || out == NULL)
    return SQLITE_MISUSE;
  rc = sqlite3_prepare_v2(
      db,
      "SELECT n.name, n.hash, v.vec FROM names n"
      " JOIN vectors v ON v.def_hash = n.hash"
      " WHERE n.namespace = ?1 AND v.model_hash = ?2"
      " ORDER BY n.name",
      -1, &stmt, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_text(stmt, 1, ns, -1, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(stmt, 2, model_hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
    const unsigned char *nm = sqlite3_column_text(stmt, 0);
    const void *hb = sqlite3_column_blob(stmt, 1);
    const void *vb = sqlite3_column_blob(stmt, 2);
    size_t nlen;
    char *copy;
    if (nm == NULL || hb == NULL || vb == NULL
        || sqlite3_column_bytes(stmt, 1) != (int)TREE_HASH_BYTES
        || sqlite3_column_bytes(stmt, 2) != (int)STORE_VEC_BYTES) {
      rc = SQLITE_CORRUPT;
      break;
    }
    if (count == cap) {
      uint32_t ncap = cap == 0u ? 16u : cap * 2u;
      StoreTopKItem *grown = realloc(items, (size_t)ncap * sizeof *grown);
      if (grown == NULL) {
        rc = SQLITE_NOMEM;
        break;
      }
      items = grown;
      cap = ncap;
    }
    nlen = (size_t)sqlite3_column_bytes(stmt, 0);
    copy = malloc(nlen + 1u);
    if (copy == NULL) {
      rc = SQLITE_NOMEM;
      break;
    }
    memcpy(copy, nm, nlen);
    copy[nlen] = '\0';
    items[count].name = copy;
    memcpy(items[count].hash, hb, TREE_HASH_BYTES);
    items[count].score = store_vec_blob_dot(query_vec, (const unsigned char *)vb);
    count++;
    rc = SQLITE_OK;
  }
  sqlite3_finalize(stmt);
  if (rc != SQLITE_DONE) {
    for (i = 0u; i < count; i++) free(items[i].name);
    free(items);
    return rc;
  }
  /* Deterministic M3/D2 insertion sort: score desc, hash asc, name asc. */
  for (i = 1u; i < count; i++) {
    StoreTopKItem cur = items[i];
    uint32_t j = i;
    while (j > 0u && store_topk_before(&cur, &items[j - 1u])) {
      items[j] = items[j - 1u];
      j--;
    }
    items[j] = cur;
  }
  if (count > k) {
    for (i = k; i < count; i++) free(items[i].name);
    count = k;
  }
  if (count == 0u) {
    free(items);
    items = NULL;
  }
  out->items = items;
  out->count = count;
  return SQLITE_OK;
}

int store_ns_dependents(sqlite3 *db, const char *ns,
                        const unsigned char *target_hashes, uint32_t target_count,
                        unsigned char **deps_out, uint32_t *count_out) {
  StoreSet set;
  uint32_t ti;
  int rc = SQLITE_OK;
  if (deps_out != NULL) *deps_out = NULL;
  if (count_out != NULL) *count_out = 0u;
  if (db == NULL || ns == NULL || deps_out == NULL || count_out == NULL)
    return SQLITE_MISUSE;
  memset(&set, 0, sizeof set);
  for (ti = 0u; rc == SQLITE_OK && ti < target_count; ti++) {
    sqlite3_stmt *stmt = NULL;
    rc = sqlite3_prepare_v2(db, STORE_NS_DEPENDENTS_SQL, -1, &stmt, NULL);
    if (rc == SQLITE_OK)
      rc = sqlite3_bind_blob(stmt, 1, target_hashes + (size_t)ti * TREE_HASH_BYTES,
                             (int)TREE_HASH_BYTES, SQLITE_STATIC);
    if (rc == SQLITE_OK)
      rc = sqlite3_bind_text(stmt, 2, ns, -1, SQLITE_STATIC);
    while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
      const void *hb = sqlite3_column_blob(stmt, 0);
      if (hb == NULL || sqlite3_column_bytes(stmt, 0) != (int)TREE_HASH_BYTES) {
        rc = SQLITE_CORRUPT;
        break;
      }
      if (!store_set_add(&set, (const unsigned char *)hb)) {
        rc = SQLITE_NOMEM;
        break;
      }
      rc = SQLITE_OK;
    }
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) rc = SQLITE_OK;
  }
  if (rc != SQLITE_OK) {
    free(set.hashes);
    return rc;
  }
  *deps_out = set.hashes;
  *count_out = set.count;
  return SQLITE_OK;
}

static int store_verify_targets(StoreRun *run, const StoreTargetSnap *targets,
                                uint32_t target_count) {
  uint32_t ti;
  for (ti = 0u; ti < target_count; ti++) {
    unsigned char cur[TREE_HASH_BYTES];
    int found = 0;
    int rc = store_lookup_name(run->db, run->ns, targets[ti].name, cur, &found);
    if (rc != SQLITE_OK)
      return store_db_fault(run, rc, targets[ti].hash, targets[ti].name);
    if (!found || memcmp(cur, targets[ti].hash, TREE_HASH_BYTES) != 0)
      return store_fault(run, STORE_KIND_DB, targets[ti].hash, targets[ti].name, "stale target");
  }
  return 1;
}

static int store_verify_root(StoreRun *run, const unsigned char *root_hash) {
  unsigned char current[TREE_HASH_BYTES];
  int rc = store_root_hash(run->db, current);
  if (rc != SQLITE_OK) return store_db_fault(run, rc, NULL, "");
  memcpy(run->base_root, current, TREE_HASH_BYTES);
  if (root_hash != NULL && memcmp(current, root_hash, TREE_HASH_BYTES) != 0)
    return store_fault(run, STORE_KIND_DB, NULL, "", "stale codebase");
  return 1;
}

static int store_commit_internal(sqlite3 *db, const char *verb, const char *ns, Machine *m,
                                 const unsigned char checker_hash[TREE_HASH_BYTES],
                                 const StoreVectors *vecs,
                                 const StoreRewriteOpts *opts,
                                 StoreRecheck recheck, void *ctx, FILE *out) {
  const StoreTargetSnap *targets = opts != NULL ? opts->targets : NULL;
  uint32_t target_count = opts != NULL ? opts->target_count : 0u;
  uint32_t law_cost = opts != NULL ? opts->law_cost : 0u;
  const unsigned char *root_hash = opts != NULL ? opts->root_hash : NULL;
  int check_root_first = opts != NULL ? opts->check_root_first : 0;
  unsigned char *hashes = NULL;
  unsigned char *known = NULL;
  unsigned char *used = NULL;
  Machine *stored = m;
  StorePlan plan;
  StoreRun run;
  TreeRefs refs;
  uint32_t i;
  int ok;
  int rc;
  memset(&plan, 0, sizeof plan);
  store_run_init(&run, db, verb, ns == NULL ? "" : ns, checker_hash);
  if (opts != NULL) {
    run.txn_targets = opts->targets;
    run.txn_target_count = opts->target_count;
    run.txn_defs = opts->txn_defs;
    run.txn_def_count = opts->txn_def_count;
    run.txn_law_cost = opts->law_cost;
    run.dry_run = opts->dry_run;
    run.txn_hook = opts->txn_hook;
    run.txn_hook_ctx = opts->txn_hook_ctx;
  }
  ok = ns != NULL && ns[0] != '\0' ? 1 : store_fault(&run, STORE_KIND_DEFINITION, NULL, "", "bad namespace");
  ok = ok && (checker_hash != NULL ? 1 : store_fault(&run, STORE_KIND_DEFINITION, NULL, "", "no checker hash"));
  ok = ok && store_slots(&run, m, &refs, &hashes, &known, &used);
  ok = ok && store_exec(&run, "BEGIN IMMEDIATE");
  if (ok && check_root_first) {
    ok = store_verify_root(&run, root_hash);
    if (ok && target_count > 0u) ok = store_verify_targets(&run, targets, target_count);
  } else {
    if (ok && target_count > 0u) ok = store_verify_targets(&run, targets, target_count);
    if (ok && (root_hash != NULL || run.txn_hook != NULL)) ok = store_verify_root(&run, root_hash);
  }
  for (i = 0; ok && i < m->def_count; i++)
    ok = m->defs[i].origin != ORIGIN_PROGRAM || store_scan_one(&run, m, &refs, hashes, known, &plan, i);
  ok = ok && store_classify(&run, &plan);
  ok = ok && store_keep(&run, m, &plan);
  if (ok && plan.keep.count != 0u) {
    stored = store_recheck(&run, &plan, m, recheck, ctx, out);
    ok = stored != NULL && store_slots(&run, stored, &refs, &hashes, &known, &used);
  }
  for (i = 0; ok && i < stored->def_count; i++)
    ok = stored->defs[i].origin != ORIGIN_PROGRAM || store_one(&run, stored, &refs, hashes, known, used, i);
  ok = ok && store_finals(&run, stored, hashes, &plan.c0, 1);
  ok = ok && store_finals(&run, stored, hashes, &plan.d, 0);
  ok = ok && store_type_channel(&run, m, &plan);
  ok = ok && store_rehash(&run, stored, &plan);
  if (ok && vecs != NULL) {
    uint32_t vi;
    run.has_vectors = 1;
    for (vi = 0u; ok && vi < vecs->count; vi++) {
      int vrc = store_vector_put(run.db, vecs->items[vi].def_hash,
                                 vecs->model_hash, vecs->items[vi].vec);
      if (vrc != SQLITE_OK)
        ok = store_db_fault(&run, vrc, vecs->items[vi].def_hash, "");
      else
        run.vectors++;
    }
  }
  if (ok && law_cost > 0u) {
    uint32_t ti;
    run.has_laws = 1;
    for (ti = 0u; ok && ti < target_count; ti++) {
      uint32_t j;
      for (j = 0u; j < stored->def_count; j++) {
        if (stored->defs[j].origin == ORIGIN_PROGRAM
            && strcmp(stored->defs[j].name, targets[ti].name) == 0) {
          ok = store_law_check(&run, hashes + (size_t)j * TREE_HASH_BYTES,
                               law_cost, targets[ti].name);
          break;
        }
      }
    }
    for (ti = 0u; ok && ti < plan.d.count; ti++) {
      if (plan.d.items[ti].done
          && memcmp(plan.d.items[ti].old, plan.d.items[ti].now, TREE_HASH_BYTES) != 0) {
        ok = store_law_check(&run, plan.d.items[ti].now, law_cost, plan.d.items[ti].name);
      }
    }
  }
  rc = store_run_end(&run, ok, out);
  store_deps_free(&plan.c0);
  store_deps_free(&plan.d);
  free(plan.keep.hashes);
  free(hashes);
  free(known);
  free(used);
  return rc;
}

int store_add_vectors(sqlite3 *db, const char *ns, Machine *m,
                      const unsigned char checker_hash[TREE_HASH_BYTES],
                      const StoreVectors *vecs,
                      StoreRecheck recheck, void *ctx, FILE *out) {
  return store_commit_internal(db, "add", ns, m, checker_hash, vecs,
                               NULL, recheck, ctx, out);
}

int store_rewrite(sqlite3 *db, const char *ns, Machine *m,
                  const unsigned char checker_hash[TREE_HASH_BYTES],
                  const StoreRewriteOpts *opts,
                  StoreRecheck recheck, void *ctx, FILE *out) {
  const StoreVectors *vecs = opts != NULL ? opts->vecs : NULL;
  const char *verb = (opts != NULL && opts->verb != NULL) ? opts->verb : "rewrite";
  return store_commit_internal(db, verb, ns, m, checker_hash, vecs,
                               opts, recheck, ctx, out);
}

int store_add(sqlite3 *db, const char *ns, Machine *m,
              const unsigned char checker_hash[TREE_HASH_BYTES],
              StoreRecheck recheck, void *ctx, FILE *out) {
  return store_add_vectors(db, ns, m, checker_hash, NULL, recheck, ctx, out);
}

static int store_name_hash(StoreRun *run, const char *name, unsigned char *hash, int *found) {
  StoreArg a[2];
  int rc;
  a[0] = store_text(run->ns);
  a[1] = store_text(name);
  rc = store_step(run->db, "SELECT hash FROM names WHERE namespace = ?1 AND name = ?2", a, 2, hash);
  *found = rc == SQLITE_ROW;
  return rc == SQLITE_ROW || rc == SQLITE_DONE
      ? 1
      : store_db_fault(run, rc == SQLITE_MISMATCH ? SQLITE_CORRUPT : rc, NULL, name);
}

int store_rename(sqlite3 *db, const char *ns, const char *old,
                 const char *new_name, StoreNameCheck check, void *ctx, FILE *out) {
  unsigned char hash[TREE_HASH_BYTES];
  unsigned char other[TREE_HASH_BYTES];
  StoreArg a[3];
  StoreRun run;
  int found = 0;
  int taken = 0;
  int ok;
  store_run_init(&run, db, "rename", ns == NULL ? "" : ns, NULL);
  run.rename_old = old == NULL ? "" : old;
  run.rename_new = new_name == NULL ? "" : new_name;
  ok = ns != NULL && ns[0] != '\0' ? 1 : store_fault(&run, STORE_KIND_DEFINITION, NULL, "", "bad namespace");
  ok = ok && (old != NULL && old[0] != '\0' ? 1 : store_fault(&run, STORE_KIND_DEFINITION, NULL, "", "no name"));
  ok = ok && (new_name != NULL && new_name[0] != '\0' ? 1 : store_fault(&run, STORE_KIND_DEFINITION, NULL, "", "bad name"));
  ok = ok && store_exec(&run, "BEGIN IMMEDIATE");
  ok = ok && store_name_hash(&run, old, hash, &found);
  ok = ok && (found || store_fault(&run, STORE_KIND_DEFINITION, NULL, old, "no name"));
  ok = ok && (strcmp(old, new_name) != 0 || store_fault(&run, STORE_KIND_DEFINITION, hash, new_name, "same name"));
  ok = ok && store_name_hash(&run, new_name, other, &taken);
  ok = ok && (!taken || store_fault(&run, STORE_KIND_DEFINITION, hash, new_name, "name taken"));
  ok = ok && (check == NULL || check(ctx, new_name) || store_fault(&run, STORE_KIND_DEFINITION, hash, new_name, "bad name"));
  if (ok) {
    int rc;
    a[0] = store_text(new_name);
    a[1] = store_text(ns);
    a[2] = store_text(old);
    rc = store_step(db, "UPDATE names SET name = ?1 WHERE namespace = ?2 AND name = ?3", a, 3, NULL);
    ok = rc == SQLITE_DONE || store_db_fault(&run, rc, hash, new_name);
  }
  if (ok) {
    run.names = 1;
    store_affected_item(&run, old);
    store_affected_item(&run, new_name);
    ok = store_repoint_item(&run, ns, new_name, old, hash, hash);
  }
  return store_run_end(&run, ok, out);
}
