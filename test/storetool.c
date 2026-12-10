/* Test helper for the S3 codebase store, SHA-256 vectors and negative controls.
 * Usage:
 *   storetool kat
 *   storetool sqlite-version
 *   storetool hash FILE
 *   storetool fk DB
 *   storetool open DB read|write
 *   storetool full DB
 *   storetool hold DB MS
 *   storetool tx DB NS OLD NEW
 *   storetool block-txlog DB NS FILE
 *   storetool checker-swap DB NS FILE HEX64
 *   storetool check-valid DB HASH64 CHECKER64
 *   storetool dump DB
 * Exit 2 on usage errors. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/sha256.h"
#include "checker_hash.h"
#include "db/db.h"
#include "db/export.h"
#include "db/query.h"
#include "db/store.h"
#include "db/tree.h"
#include "front/check.h"
#include "front/front.h"
#include "sqlite3.h"

static void hex_word(const unsigned char digest[SHA256_DIGEST]) {
  unsigned i;
  for (i = 0; i < SHA256_DIGEST; i++)
    printf("%02x", digest[i]);
}

static void hex_print(const unsigned char digest[SHA256_DIGEST]) {
  hex_word(digest);
  putchar('\n');
}

static int parse_hex64(const char *s, unsigned char out[SHA256_DIGEST]) {
  static const char digits[] = "0123456789abcdef0123456789ABCDEF";
  size_t i;
  if (s == NULL || strlen(s) != 2u * SHA256_DIGEST) return 0;
  memset(out, 0, SHA256_DIGEST);
  for (i = 0; i < 2u * SHA256_DIGEST; i++) {
    const char *d = strchr(digits, s[i]);
    if (d == NULL) return 0;
    out[i / 2u] = (unsigned char)((out[i / 2u] << 4) | ((d - digits) % 16));
  }
  return 1;
}

static int read_all(const char *path, char **out, size_t *len) {
  FILE *f = fopen(path, "rb");
  char *text;
  size_t n;
  if (f == NULL) return 0;
  text = malloc(SOURCE_MAX_BYTES + 1u);
  if (text == NULL) {
    fclose(f);
    return 0;
  }
  n = fread(text, 1, SOURCE_MAX_BYTES + 1u, f);
  fclose(f);
  if (n > SOURCE_MAX_BYTES) {
    free(text);
    return 0;
  }
  text[n] = '\0';
  *out = text;
  *len = n;
  return 1;
}

static int run_kat(void) {
  static const unsigned char empty_want[SHA256_DIGEST] = {
    0xe3, 0xb0, 0xc4, 0x42, 0x98, 0xfc, 0x1c, 0x14,
    0x9a, 0xfb, 0xf4, 0xc8, 0x99, 0x6f, 0xb9, 0x24,
    0x27, 0xae, 0x41, 0xe4, 0x64, 0x9b, 0x93, 0x4c,
    0xa4, 0x95, 0x99, 0x1b, 0x78, 0x52, 0xb8, 0x55
  };
  static const unsigned char abc_want[SHA256_DIGEST] = {
    0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
    0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
    0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
    0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
  };
  static const unsigned char msg448_want[SHA256_DIGEST] = {
    0x24, 0x8d, 0x6a, 0x61, 0xd2, 0x06, 0x38, 0xb8,
    0xe5, 0xc0, 0x26, 0x93, 0x0c, 0x3e, 0x60, 0x39,
    0xa3, 0x3c, 0xe4, 0x59, 0x64, 0xff, 0x21, 0x67,
    0xf6, 0xec, 0xed, 0xd4, 0x19, 0xdb, 0x06, 0xc1
  };
  static const char msg448[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  unsigned char got[SHA256_DIGEST];
  unsigned char streamed[SHA256_DIGEST];
  unsigned char root_tag[SHA256_DIGEST];
  unsigned char empty_root[SHA256_DIGEST];
  Sha256Ctx ctx;
  sqlite3 *db = NULL;
  sha256((const unsigned char *)"", 0u, got);
  if (memcmp(got, empty_want, SHA256_DIGEST) != 0) {
    fputs("FAIL sha256 empty\n", stderr);
    return 1;
  }
  sha256((const unsigned char *)"abc", 3u, got);
  if (memcmp(got, abc_want, SHA256_DIGEST) != 0) {
    fputs("FAIL sha256 abc\n", stderr);
    return 1;
  }
  sha256((const unsigned char *)msg448, sizeof msg448 - 1u, streamed);
  if (memcmp(streamed, msg448_want, SHA256_DIGEST) != 0) {
    fputs("FAIL sha256 448-bit\n", stderr);
    return 1;
  }
  sha256_init(&ctx);
  sha256_update(&ctx, (const unsigned char *)msg448, 17u);
  sha256_update(&ctx, (const unsigned char *)msg448 + 17u, 23u);
  sha256_update(&ctx, (const unsigned char *)msg448 + 40u, (sizeof msg448 - 1u) - 40u);
  sha256_final(&ctx, streamed);
  if (memcmp(streamed, msg448_want, SHA256_DIGEST) != 0) {
    fputs("FAIL sha256 streaming\n", stderr);
    return 1;
  }
  /* Empty codebase has a defined root hash: SHA-256("graft-lang/root/v1\0"). */
  sha256_init_tag(&ctx, STORE_TAG_ROOT);
  sha256_final(&ctx, root_tag);
  if (db_open(&db, ":memory:", DB_OPEN_WRITE) != DB_OK) {
    fputs("FAIL empty db open\n", stderr);
    return 1;
  }
  if (store_root_hash(db, empty_root) != SQLITE_OK || memcmp(empty_root, root_tag, SHA256_DIGEST) != 0) {
    db_close(db);
    fputs("FAIL empty root hash\n", stderr);
    return 1;
  }
  db_close(db);
  hex_print(got);
  return 0;
}

static int run_hash(const char *path) {
  Arena arena;
  DeclList decls;
  Machine m;
  Diag diag;
  char *text = NULL;
  size_t len = 0;
  int rc = 1;
  if (!read_all(path, &text, &len)) {
    fprintf(stderr, "storetool: cannot read %s\n", path);
    return 1;
  }
  arena_init(&arena, (size_t)128 << 20);
  diag_init(&diag);
  if (front_load(&arena, path, text, len, &decls, &diag)
      && check_program(&arena, &decls, &m, &diag, CHECK_GUEST)) {
    size_t slots = m.def_count == 0 ? 1u : (size_t)m.def_count;
    unsigned char *hashes = calloc(slots, TREE_HASH_BYTES);
    unsigned char *known = calloc(slots, 1u);
    TreeRefs refs = {&m, hashes, known, NULL};
    uint32_t i;
    rc = hashes != NULL && known != NULL ? 0 : 1;
    for (i = 0; i < m.def_count && rc == 0; i++) {
      if (m.defs[i].origin != ORIGIN_PROGRAM) continue;
      StoreDef d;
      if (store_hash_def(&d, &m, &refs, hashes, known, i)) {
        hex_word(hashes + (size_t)i * TREE_HASH_BYTES);
        putchar(' ');
        hex_word(d.type_hash);
        printf(" %s\n", m.defs[i].name);
      } else {
        fprintf(stderr, "storetool: %s: no canonical bytes\n", m.defs[i].name);
        rc = 1;
      }
      tree_buf_free(&d.term);
      tree_buf_free(&d.type);
    }
    free(hashes);
    free(known);
  } else {
    diag_print(&diag, stderr);
  }
  arena_release(&arena);
  free(text);
  return rc;
}

static int exec_blob2(sqlite3 *db, const char *sql, const unsigned char *a, int alen,
                      const unsigned char *b, int blen) {
  sqlite3_stmt *st = NULL;
  int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, a, alen, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 2, b, blen, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  if (rc != SQLITE_DONE) rc = sqlite3_extended_errcode(db);
  sqlite3_finalize(st);
  return rc;
}

static int run_fk(const char *path) {
  static const unsigned char h1[DB_HASH_BYTES] = {0x01};
  static const unsigned char h2[DB_HASH_BYTES] = {0x02};
  static const unsigned char h3[DB_HASH_BYTES] = {0x03};
  unsigned char vec_ok[1536];
  sqlite3 *db = NULL;
  sqlite3_stmt *st = NULL;
  int rc;
  if (db_open(&db, path, DB_OPEN_WRITE) != DB_OK) {
    fprintf(stderr, "storetool: fk: open failed\n");
    return 1;
  }
  printf("foreign_keys %d\n", db_foreign_keys(db));
  /* 31-byte hash rejected by CHECK. */
  rc = exec_blob2(db, "INSERT INTO defs (hash, kind, tree, type_hash) VALUES (?1, 'term', ?2, NULL)", h1, 31, h1, 4);
  if (rc != SQLITE_CONSTRAINT_CHECK) {
    printf("short-hash unexpected %d\n", rc);
    db_close(db);
    return 1;
  }
  /* Valid 'equiv' row accepted. */
  rc = exec_blob2(db, "INSERT INTO defs (hash, kind, tree, type_hash) VALUES (?1, 'equiv', ?2, NULL)", h3, DB_HASH_BYTES, h3, 4);
  if (rc != SQLITE_DONE) {
    printf("equiv unexpected %d\n", rc);
    db_close(db);
    return 1;
  }
  /* Valid 'term' row, then dangling FK ref rejected. */
  rc = exec_blob2(db, "INSERT OR IGNORE INTO defs (hash, kind, tree, type_hash) VALUES (?1, 'term', ?2, NULL)", h1, DB_HASH_BYTES, h1, 4);
  if (rc != SQLITE_DONE) {
    printf("def unexpected %d\n", rc);
    db_close(db);
    return 1;
  }
  rc = exec_blob2(db, "INSERT INTO refs (from_hash, to_hash) VALUES (?1, ?2)", h1, DB_HASH_BYTES, h2, DB_HASH_BYTES);
  if (rc != SQLITE_CONSTRAINT_FOREIGNKEY) {
    printf("fk unexpected %d\n", rc);
    db_close(db);
    return 1;
  }
  /* Wrong vector length (1535) rejected; 1536-byte vector accepted. */
  memset(vec_ok, 0, sizeof vec_ok);
  rc = sqlite3_prepare_v2(db, "INSERT INTO vectors (def_hash, model_hash, vec) VALUES (?1, ?2, ?3)", -1, &st, NULL);
  if (rc == SQLITE_OK) {
    sqlite3_bind_blob(st, 1, h1, DB_HASH_BYTES, SQLITE_STATIC);
    sqlite3_bind_blob(st, 2, h2, DB_HASH_BYTES, SQLITE_STATIC);
    sqlite3_bind_blob(st, 3, vec_ok, 1535, SQLITE_STATIC);
    rc = sqlite3_step(st);
    if (rc != SQLITE_DONE) rc = sqlite3_extended_errcode(db);
  }
  sqlite3_finalize(st);
  if (rc != SQLITE_CONSTRAINT_CHECK) {
    printf("vec-bad unexpected %d\n", rc);
    db_close(db);
    return 1;
  }
  rc = sqlite3_prepare_v2(db, "INSERT INTO vectors (def_hash, model_hash, vec) VALUES (?1, ?2, ?3)", -1, &st, NULL);
  if (rc == SQLITE_OK) {
    sqlite3_bind_blob(st, 1, h1, DB_HASH_BYTES, SQLITE_STATIC);
    sqlite3_bind_blob(st, 2, h2, DB_HASH_BYTES, SQLITE_STATIC);
    sqlite3_bind_blob(st, 3, vec_ok, 1536, SQLITE_STATIC);
    rc = sqlite3_step(st);
  }
  sqlite3_finalize(st);
  db_close(db);
  if (rc != SQLITE_DONE) {
    printf("vec-ok unexpected %d\n", rc);
    return 1;
  }
  puts("fk refused");
  return 0;
}

static int run_open(const char *path, const char *mode_text) {
  sqlite3 *db = NULL;
  DbFault fault = DB_FAULT_CORRUPT;
  DbMode mode;
  DbStatus st;
  if (strcmp(mode_text, "read") == 0) mode = DB_OPEN_READ;
  else if (strcmp(mode_text, "write") == 0) mode = DB_OPEN_WRITE;
  else return 2;
  st = db_open_fault(&db, path, mode, &fault);
  printf("open %s %s\n", db_status_text(st), db_fault_text(fault));
  if (db != NULL) db_close(db);
  return st == DB_OK ? 0 : 1;
}

static int run_full(const char *path) {
  sqlite3 *db = NULL;
  unsigned char h[DB_HASH_BYTES];
  unsigned char blob[4096];
  int rc = SQLITE_OK;
  unsigned i;
  if (db_open(&db, path, DB_OPEN_WRITE) != DB_OK) return 1;
  if (sqlite3_exec(db, "PRAGMA max_page_count = 16", NULL, NULL, NULL) != SQLITE_OK) {
    db_close(db);
    return 1;
  }
  memset(blob, 0x5a, sizeof blob);
  for (i = 0; i < 64u; i++) {
    memset(h, 0, sizeof h);
    h[0] = (unsigned char)i;
    rc = exec_blob2(db, "INSERT INTO defs (hash, kind, tree, type_hash) VALUES (?1, 'term', ?2, NULL)",
                    h, DB_HASH_BYTES, blob, (int)sizeof blob);
    if (rc != SQLITE_DONE) break;
  }
  db_close(db);
  printf("full %s\n", db_fault_text(db_fault(rc)));
  return db_fault(rc) == DB_FAULT_FULL ? 0 : 1;
}

static int run_hold(const char *path, const char *ms_text) {
  sqlite3 *db = NULL;
  char *end = NULL;
  long ms = strtol(ms_text, &end, 10);
  int ok;
  if (end == ms_text || *end != '\0' || ms < 0 || ms > 60000) return 2;
  if (db_open(&db, path, DB_OPEN_WRITE) != DB_OK) return 1;
  ok = sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK;
  if (ok) {
    puts("held");
    fflush(stdout);
    sqlite3_sleep((int)ms);
  }
  ok = ok && sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK;
  db_close(db);
  if (ok) puts("released");
  return ok ? 0 : 1;
}

static int run_tx(const char *path, const char *ns, const char *old_name, const char *new_name) {
  sqlite3 *db = NULL;
  int r1;
  int r2;
  int before;
  int after;
  if (db_open(&db, path, DB_OPEN_WRITE) != DB_OK) return 1;
  r1 = store_rename(db, ns, "nosuch_name_xyz", "x", NULL, NULL, stdout);
  printf("tx refused rc %d\n", r1);
  before = sqlite3_total_changes(db);
  r2 = store_rename(db, ns, old_name, new_name, NULL, NULL, stdout);
  after = sqlite3_total_changes(db);
  printf("tx after rc %d changes %d\n", r2, after - before);
  db_close(db);
  return r1 == 1 && r2 == 0 && (after - before) == 2 ? 0 : 1;
}

typedef struct {
  Arena *arena;
  const char *path;
  const char *text;
  size_t len;
  CheckMode mode;
  Machine m2;
  Diag diag;
  int calls;
} SwapCtx;

static Machine *swap_recheck(void *ctx, sqlite3 *db, const char *ns, const Machine *m,
                             const unsigned char *keep, uint32_t keep_count,
                             FILE *out, int *printed_flag) {
  SwapCtx *c = ctx;
  char *printed = NULL;
  size_t printed_len = 0;
  char *joined;
  size_t joined_len;
  DeclList decls;
  int rc;
  c->calls++;
  rc = export_text(db, m, c->mode, c->arena, ns, keep, keep_count, "add", &printed, &printed_len, out);
  if (rc == 1) {
    if (printed_flag != NULL) *printed_flag = 1;
    return NULL;
  }
  joined = rc == 0 ? arena_alloc(c->arena, c->len + printed_len + 2u) : NULL;
  if (joined == NULL) {
    free(printed);
    return NULL;
  }
  joined_len = c->len + 1u + printed_len;
  memcpy(joined, c->text, c->len);
  joined[c->len] = '\n';
  if (printed_len != 0u) memcpy(joined + c->len + 1u, printed, printed_len);
  joined[joined_len] = '\0';
  free(printed);
  diag_init(&c->diag);
  if (front_load(c->arena, c->path, joined, joined_len, &decls, &c->diag)
      && check_program(c->arena, &decls, &c->m2, &c->diag, c->mode)) {
    return &c->m2;
  }
  return NULL;
}

static int run_add_custom(const char *db_path, const char *ns, const char *file_path,
                          const unsigned char checker[SHA256_DIGEST], int block_txlog) {
  char *text = NULL;
  size_t len = 0;
  Arena arena;
  DeclList decls;
  Machine m;
  Diag diag;
  sqlite3 *db = NULL;
  SwapCtx ctx;
  int rc = 1;
  if (!read_all(file_path, &text, &len)) return 1;
  arena_init(&arena, (size_t)128 << 20);
  diag_init(&diag);
  if (front_load(&arena, file_path, text, len, &decls, &diag)
      && check_program(&arena, &decls, &m, &diag, CHECK_GUEST)
      && db_open(&db, db_path, DB_OPEN_WRITE) == DB_OK) {
    if (block_txlog) {
      sqlite3_exec(db,
        "CREATE TEMP TRIGGER block_txlog BEFORE INSERT ON main.txlog"
        " BEGIN SELECT RAISE(ABORT, 'blocked'); END;", NULL, NULL, NULL);
    }
    memset(&ctx, 0, sizeof ctx);
    ctx.arena = &arena;
    ctx.path = file_path;
    ctx.text = text;
    ctx.len = len;
    ctx.mode = CHECK_GUEST;
    rc = store_add(db, ns, &m, checker, swap_recheck, &ctx, stdout);
    if (!block_txlog) printf("recheck_calls %d\n", ctx.calls);
    db_close(db);
  }
  arena_release(&arena);
  free(text);
  return rc;
}

static int run_rewrite_block(const char *db_path, const char *ns,
                             const char *target_name, const char *file_path) {
  char *text = NULL;
  size_t len = 0u;
  Arena arena;
  DeclList decls;
  Machine m;
  Diag diag;
  sqlite3 *db = NULL;
  SwapCtx ctx;
  StoreTargetSnap snap;
  StoreRewriteOpts opts;
  int found = 0;
  int rc = 1;
  if (!read_all(file_path, &text, &len)) return 1;
  arena_init(&arena, (size_t)128 << 20);
  diag_init(&diag);
  if (front_load(&arena, file_path, text, len, &decls, &diag)
      && check_program(&arena, &decls, &m, &diag, CHECK_GUEST)
      && db_open(&db, db_path, DB_OPEN_WRITE) == DB_OK) {
    if (store_lookup_name(db, ns, target_name, snap.hash, &found) == SQLITE_OK && found) {
      sqlite3_exec(db,
        "CREATE TEMP TRIGGER block_txlog BEFORE INSERT ON main.txlog"
        " BEGIN SELECT RAISE(ABORT, 'blocked'); END;", NULL, NULL, NULL);
      snap.name = target_name;
      memset(&opts, 0, sizeof opts);
      opts.targets = &snap;
      opts.target_count = 1u;
      opts.law_cost = 1u;
      memset(&ctx, 0, sizeof ctx);
      ctx.arena = &arena;
      ctx.path = file_path;
      ctx.text = text;
      ctx.len = len;
      ctx.mode = CHECK_GUEST;
      rc = store_rewrite(db, ns, &m, CHECKER_HASH, &opts, swap_recheck, &ctx, stdout);
    }
    db_close(db);
  }
  arena_release(&arena);
  free(text);
  return rc;
}

static int run_seed_vec(const char *db_path, const char *ns, const char *name,
                        const char *tpl_path, const char *axis_s, const char *val_s) {
  static const char DEFAULT_MODEL_ID[] = "hf.co/brandtcormorant/CodeRankEmbed-Q8_0-GGUF:Q8_0";
  char *tpl_bytes = NULL;
  size_t tpl_len = 0u;
  unsigned char model_hash[SHA256_DIGEST];
  unsigned char def_hash[TREE_HASH_BYTES];
  unsigned char vec[STORE_VEC_BYTES];
  Sha256Ctx sha;
  sqlite3 *db = NULL;
  long axis;
  long val;
  char *end1 = NULL;
  char *end2 = NULL;
  int found = 0;
  int rc;
  axis = strtol(axis_s, &end1, 10);
  val = strtol(val_s, &end2, 10);
  if (end1 == axis_s || *end1 != '\0' || end2 == val_s || *end2 != '\0'
      || axis < 0 || axis >= 768 || val < -32767 || val > 32767)
    return 2;
  if (!read_all(tpl_path, &tpl_bytes, &tpl_len)) return 1;
  sha256_init_tag(&sha, "graft-lang/model-hash/v1");
  sha256_update(&sha, (const unsigned char *)DEFAULT_MODEL_ID, strlen(DEFAULT_MODEL_ID) + 1u);
  if (tpl_len > 0u) sha256_update(&sha, (const unsigned char *)tpl_bytes, tpl_len);
  sha256_final(&sha, model_hash);
  free(tpl_bytes);
  if (db_open(&db, db_path, DB_OPEN_WRITE) != DB_OK) return 1;
  rc = store_lookup_name(db, ns, name, def_hash, &found);
  if (rc != SQLITE_OK || !found) {
    db_close(db);
    return 1;
  }
  memset(vec, 0, sizeof vec);
  {
    uint16_t u = (uint16_t)(int16_t)val;
    vec[2u * (uint32_t)axis] = (unsigned char)(u & 0xffu);
    vec[2u * (uint32_t)axis + 1u] = (unsigned char)((u >> 8u) & 0xffu);
  }
  rc = store_vector_put(db, def_hash, model_hash, vec);
  db_close(db);
  return rc == SQLITE_OK ? 0 : 1;
}

static int run_check_valid(const char *db_path, const char *h_hex, const char *c_hex) {
  unsigned char h[SHA256_DIGEST];
  unsigned char c[SHA256_DIGEST];
  sqlite3 *db = NULL;
  int valid = 0;
  if (!parse_hex64(h_hex, h) || !parse_hex64(c_hex, c)) return 2;
  if (db_open(&db, db_path, DB_OPEN_READ) != DB_OK) return 1;
  if (store_check_valid(db, h, c, &valid) != SQLITE_OK) {
    db_close(db);
    return 1;
  }
  db_close(db);
  printf("valid %d\n", valid);
  return 0;
}

static int dump_hex(sqlite3_stmt *st, int col) {
  const void *b;
  int n;
  if (sqlite3_column_type(st, col) != SQLITE_BLOB) return 0;
  b = sqlite3_column_blob(st, col);
  n = sqlite3_column_bytes(st, col);
  if (b == NULL || n != DB_HASH_BYTES) return 0;
  hex_word((const unsigned char *)b);
  return 1;
}

static int dump_text(sqlite3_stmt *st, int col, const char **out) {
  const unsigned char *t;
  if (sqlite3_column_type(st, col) != SQLITE_TEXT) return 0;
  t = sqlite3_column_text(st, col);
  if (t == NULL) return 0;
  *out = (const char *)t;
  return 1;
}

static int dump_finish(sqlite3_stmt **st, int step_rc, const char *label) {
  int fin = sqlite3_finalize(*st);
  *st = NULL;
  if (step_rc != SQLITE_DONE || fin != SQLITE_OK) {
    fprintf(stderr, "storetool dump: %s failed (step=%d fin=%d)\n", label, step_rc, fin);
    return 0;
  }
  return 1;
}

static int run_dump(const char *db_path) {
  sqlite3 *db = NULL;
  sqlite3_stmt *st = NULL;
  const char *s1 = NULL;
  const char *s2 = NULL;
  int rc;
  if (db_open(&db, db_path, DB_OPEN_READ) != DB_OK) return 1;
  rc = sqlite3_prepare_v2(db, "SELECT hash, kind, type_hash FROM defs ORDER BY hash", -1, &st, NULL);
  if (rc != SQLITE_OK) goto fail;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    printf("def ");
    if (!dump_hex(st, 0) || !dump_text(st, 1, &s1)) goto fail;
    printf(" %s ", s1);
    if (sqlite3_column_type(st, 2) == SQLITE_NULL) fputs("null", stdout);
    else if (!dump_hex(st, 2)) goto fail;
    putchar('\n');
  }
  if (!dump_finish(&st, rc, "defs")) goto fail;
  rc = sqlite3_prepare_v2(db, "SELECT from_hash, to_hash FROM refs ORDER BY from_hash, to_hash", -1, &st, NULL);
  if (rc != SQLITE_OK) goto fail;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    printf("ref ");
    if (!dump_hex(st, 0)) goto fail;
    putchar(' ');
    if (!dump_hex(st, 1)) goto fail;
    putchar('\n');
  }
  if (!dump_finish(&st, rc, "refs")) goto fail;
  rc = sqlite3_prepare_v2(db, "SELECT namespace, name, hash FROM names ORDER BY namespace, name", -1, &st, NULL);
  if (rc != SQLITE_OK) goto fail;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    if (!dump_text(st, 0, &s1) || !dump_text(st, 1, &s2)) goto fail;
    printf("name %s %s ", s1, s2);
    if (!dump_hex(st, 2)) goto fail;
    putchar('\n');
  }
  if (!dump_finish(&st, rc, "names")) goto fail;
  rc = sqlite3_prepare_v2(db, "SELECT hash, checker_hash, kind, verdict FROM checks ORDER BY hash, checker_hash, kind", -1, &st, NULL);
  if (rc != SQLITE_OK) goto fail;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    printf("check ");
    if (!dump_hex(st, 0)) goto fail;
    putchar(' ');
    if (!dump_hex(st, 1) || !dump_text(st, 2, &s1) || !dump_text(st, 3, &s2)) goto fail;
    printf(" %s %s\n", s1, s2);
  }
  if (!dump_finish(&st, rc, "checks")) goto fail;
  rc = sqlite3_prepare_v2(db, "SELECT id, root_hash, counts FROM txlog ORDER BY id", -1, &st, NULL);
  if (rc != SQLITE_OK) goto fail;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
    if (sqlite3_column_type(st, 0) != SQLITE_INTEGER) goto fail;
    printf("tx %lld ", (long long)sqlite3_column_int64(st, 0));
    if (!dump_hex(st, 1) || !dump_text(st, 2, &s1)) goto fail;
    printf(" %s\n", s1);
  }
  if (!dump_finish(&st, rc, "txlog")) goto fail;
  db_close(db);
  return 0;
fail:
  if (st != NULL) sqlite3_finalize(st);
  fprintf(stderr, "storetool dump: error on %s\n", db_path);
  db_close(db);
  return 1;
}

static int run_make_uv2(const char *path) {
  sqlite3 *db = NULL;
  int ok = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) == SQLITE_OK
      && sqlite3_exec(db, "PRAGMA user_version = 2", NULL, NULL, NULL) == SQLITE_OK;
  sqlite3_close(db);
  return ok ? 0 : 1;
}

static int check_src_add(sqlite3 *db, const char *ns, const char *src, CheckMode mode,
                         int *recheck_calls, FILE *out) {
  Arena arena;
  DeclList decls;
  Machine m;
  Diag diag;
  SwapCtx ctx;
  int rc = 1;
  arena_init(&arena, (size_t)64 << 20);
  diag_init(&diag);
  if (front_load(&arena, "<test>", src, strlen(src), &decls, &diag)
      && check_program(&arena, &decls, &m, &diag, mode)) {
    memset(&ctx, 0, sizeof ctx);
    ctx.arena = &arena;
    ctx.path = "<test>";
    ctx.text = src;
    ctx.len = strlen(src);
    ctx.mode = mode;
    rc = store_add(db, ns, &m, CHECKER_HASH, swap_recheck, &ctx, out);
    if (recheck_calls != NULL) *recheck_calls = ctx.calls;
  }
  arena_release(&arena);
  return rc;
}

static int fetch_name_hash(sqlite3 *db, const char *ns, const char *name,
                           unsigned char out[TREE_HASH_BYTES]) {
  sqlite3_stmt *st = NULL;
  int ok = sqlite3_prepare_v2(db, "SELECT hash FROM names WHERE namespace = ?1 AND name = ?2", -1, &st, NULL) == SQLITE_OK
      && sqlite3_bind_text(st, 1, ns, -1, SQLITE_STATIC) == SQLITE_OK
      && sqlite3_bind_text(st, 2, name, -1, SQLITE_STATIC) == SQLITE_OK
      && sqlite3_step(st) == SQLITE_ROW
      && sqlite3_column_blob(st, 0) != NULL
      && sqlite3_column_bytes(st, 0) == (int)TREE_HASH_BYTES;
  if (ok) memcpy(out, sqlite3_column_blob(st, 0), TREE_HASH_BYTES);
  sqlite3_finalize(st);
  return ok;
}

/* Regression suite for S3 strict-review findings (CT-1..5, DB-STORE-1..9, EQ-1..10, CLI-3/8). */
static int run_review(const char *dir) {
  char path[512];
  FILE *sink = fopen("/dev/null", "wb");
  int ok = sink != NULL;
  if (!ok) return 1;

  /* 1. CT-1, CT-2, CT-5: NULL root rejected, overlong LEB128 and bad PATHP/PAPP rejected. */
  {
    TreeBuf tb;
    static const unsigned char overlong_var[] = {0x01, 0x80, 0x00};
    static const unsigned char bad_pathp[] = {0x0d, 0x0e, 0x0e, 0x00};
    static const unsigned char bad_papp[] = {0x0c, 0x0e, 0x0e, 0x02, 0x00, 0x00};
    TreeRefs refs = {NULL, NULL, NULL, NULL};
    tree_buf_init(&tb);
    tree_encode(&tb, &refs, NULL);
    ok = ok && tb.failed;
    tree_buf_free(&tb);
    ok = ok && !tree_map_refs(NULL, overlong_var, sizeof overlong_var, NULL, NULL, 0, NULL);
    ok = ok && !tree_map_refs(NULL, bad_pathp, sizeof bad_pathp, NULL, NULL, 0, NULL);
    ok = ok && !tree_map_refs(NULL, bad_papp, sizeof bad_papp, NULL, NULL, 0, NULL);
    if (!ok) fprintf(stderr, "review fail: tree ct1/ct5\n");
  }

  /* 2. CT-3 & CT-4: OP_ELIM on Unit vs Sum and OP_FOLD_NAT vs OP_FOLD_LIST have distinct bytes. */
  if (ok) {
    Arena arena;
    DeclList decls;
    Machine m;
    Diag diag;
    const char *src =
      "def eUnit : Unit -> Unit := fun (u : Unit) => elim (fun (_ : Unit) => Unit) unit u\n"
      "def eSum : Sum Unit Unit -> Unit := fun (s : Sum Unit Unit) => elim (fun (_ : Sum Unit Unit) => Unit) (fun (_ : Unit) => unit) (fun (_ : Unit) => unit) s\n"
      "def fNat : Nat -> Nat := fun (n : Nat) => fold (fun (x : Nat) => x) 0 n\n"
      "def fList : List Nat -> Nat := fun (xs : List Nat) => fold (fun (_ : Nat) (x : Nat) => x) 0 xs\n";
    uint32_t i;
    uint32_t idx[4] = {0, 0, 0, 0};
    unsigned found = 0;
    arena_init(&arena, (size_t)64 << 20);
    diag_init(&diag);
    ok = front_load(&arena, "<ct>", src, strlen(src), &decls, &diag)
        && check_program(&arena, &decls, &m, &diag, CHECK_KIT);
    for (i = 0; ok && i < m.def_count; i++) {
      if (m.defs[i].origin != ORIGIN_PROGRAM) continue;
      if (strcmp(m.defs[i].name, "eUnit") == 0) { idx[0] = i; found |= 1u; }
      if (strcmp(m.defs[i].name, "eSum") == 0) { idx[1] = i; found |= 2u; }
      if (strcmp(m.defs[i].name, "fNat") == 0) { idx[2] = i; found |= 4u; }
      if (strcmp(m.defs[i].name, "fList") == 0) { idx[3] = i; found |= 8u; }
    }
    ok = ok && found == 15u;
    if (ok) {
      TreeRefs refs = {&m, NULL, NULL, NULL};
      TreeBuf b0, b1, b2, b3;
      tree_buf_init(&b0); tree_buf_init(&b1); tree_buf_init(&b2); tree_buf_init(&b3);
      tree_encode(&b0, &refs, m.defs[idx[0]].body);
      tree_encode(&b1, &refs, m.defs[idx[1]].body);
      tree_encode(&b2, &refs, m.defs[idx[2]].body);
      tree_encode(&b3, &refs, m.defs[idx[3]].body);
      ok = !b0.failed && !b1.failed && !b2.failed && !b3.failed
          && (b0.len != b1.len || memcmp(b0.bytes, b1.bytes, b0.len) != 0)
          && (b2.len != b3.len || memcmp(b2.bytes, b3.bytes, b2.len) != 0);
      tree_buf_free(&b0); tree_buf_free(&b1); tree_buf_free(&b2); tree_buf_free(&b3);
    }
    arena_release(&arena);
    if (!ok) fprintf(stderr, "review fail: tree ct3/ct4\n");
  }

  /* 3. DB-STORE-1: same-type update must recheck Path, Pos, AddFits, and unchanged dependent type-alias dependents. */
  if (ok) {
    sqlite3 *db = NULL;
    int calls = 0;
    const char *v1 =
      "def Bit : Type 0 := Sum Unit Unit\n"
      "def b0 : Bit := inl unit\n"
      "def p : Path Bit (inl unit) (inl unit) := fun (i : I) => b0\n";
    const char *v2 =
      "def Bit : Type 0 := Sum Unit Unit\n"
      "def b0 : Bit := inr unit\n";
    const char *idx1 =
      "def s : Size := sz0\n"
      "def x : Pos (szS sz0) := posFirst s\n";
    const char *idx2 =
      "def s : Size := szS sz0\n";
    const char *fit1 =
      "def n : Nat := 1\n"
      "def safeAdd : Nat := natAdd n 18446744073709551614 fits\n";
    const char *fit2 =
      "def n : Nat := 2\n";
    const char *al_path1 =
      "def Bit : Type 0 := Sum Unit Unit\n"
      "def T : Type 0 := (b : Bit) -> Path Bit b (inl unit) -> Unit\n"
      "def Q : Type 0 := Path Bit (inl unit) (inl unit)\n"
      "def c : Bit := inl unit\n"
      "def bad : Unit := (fun (x : T -> Q -> Unit) => unit) (fun (f : T) => fun (p : Q) => f c p)\n";
    const char *al_path2 =
      "def Bit : Type 0 := Sum Unit Unit\n"
      "def c : Bit := inr unit\n";
    const char *al_fit1 =
      "def T : Type 0 := (k : Nat) -> AddFits k 18446744073709551614 -> Nat\n"
      "def Q : Type 0 := AddFits 1 18446744073709551614\n"
      "def n : Nat := 1\n"
      "def bad : Unit := (fun (x : T -> Q -> Nat) => unit) (fun (f : T) => fun (w : Q) => f n w)\n";
    const char *al_fit2 =
      "def n : Nat := 2\n";
    snprintf(path, sizeof path, "%s/rev-sound.db", dir);
    remove(path);
    ok = db_open(&db, path, DB_OPEN_WRITE) == DB_OK
        && check_src_add(db, "pns", v1, CHECK_GUEST, &calls, sink) == 0
        && check_src_add(db, "pns", v2, CHECK_GUEST, &calls, sink) == 1
        && calls == 1
        && check_src_add(db, "ins", idx1, CHECK_GUEST, &calls, sink) == 0
        && check_src_add(db, "ins", idx2, CHECK_GUEST, &calls, sink) == 1
        && calls == 1
        && check_src_add(db, "fns", fit1, CHECK_KIT, &calls, sink) == 0
        && check_src_add(db, "fns", fit2, CHECK_KIT, &calls, sink) == 1
        && calls == 1
        && check_src_add(db, "apns", al_path1, CHECK_GUEST, &calls, sink) == 0
        && check_src_add(db, "apns", al_path2, CHECK_GUEST, &calls, sink) == 1
        && calls == 1
        && check_src_add(db, "afns", al_fit1, CHECK_KIT, &calls, sink) == 0
        && check_src_add(db, "afns", al_fit2, CHECK_KIT, &calls, sink) == 1
        && calls == 1;
    db_close(db);
    if (!ok) fprintf(stderr, "review fail: db-store-1 soundness\n");
  }

  /* 4. DB-STORE-2 & DB-STORE-3: hash-swap rehash does not clobber names, and non-typed checks are not copied. */
  if (ok) {
    sqlite3 *db = NULL;
    int calls = 0;
    unsigned char u1_before[TREE_HASH_BYTES], u2_before[TREE_HASH_BYTES];
    unsigned char u1_after[TREE_HASH_BYTES], u2_after[TREE_HASH_BYTES];
    sqlite3_stmt *st = NULL;
    int extra_checks = -1;
    const char *s1 =
      "def Bit : Type 0 := Sum Unit Unit\n"
      "def f1 : Bit -> Bit := fun (b : Bit) => b\n"
      "def f2 : Bit -> Bit := fun (b : Bit) => either (fun (u : Unit) => inr unit) (fun (u : Unit) => inl unit) b\n"
      "def u1 : Bit -> Bit := fun (b : Bit) => f1 b\n"
      "def u2 : Bit -> Bit := fun (b : Bit) => f2 b\n";
    const char *s2 =
      "def Bit : Type 0 := Sum Unit Unit\n"
      "def f1 : Bit -> Bit := fun (b : Bit) => either (fun (u : Unit) => inr unit) (fun (u : Unit) => inl unit) b\n"
      "def f2 : Bit -> Bit := fun (b : Bit) => b\n";
    snprintf(path, sizeof path, "%s/rev-swap.db", dir);
    remove(path);
    ok = db_open(&db, path, DB_OPEN_WRITE) == DB_OK
        && check_src_add(db, "sw", s1, CHECK_GUEST, &calls, sink) == 0
        && fetch_name_hash(db, "sw", "u1", u1_before)
        && fetch_name_hash(db, "sw", "u2", u2_before)
        && memcmp(u1_before, u2_before, TREE_HASH_BYTES) != 0;
    if (ok) {
      ok = sqlite3_prepare_v2(db, "INSERT INTO checks (hash, checker_hash, kind, verdict, cost) VALUES (?1, ?2, 'test', 'ok', 5)", -1, &st, NULL) == SQLITE_OK
          && sqlite3_bind_blob(st, 1, u1_before, (int)TREE_HASH_BYTES, SQLITE_STATIC) == SQLITE_OK
          && sqlite3_bind_blob(st, 2, CHECKER_HASH, (int)TREE_HASH_BYTES, SQLITE_STATIC) == SQLITE_OK
          && sqlite3_step(st) == SQLITE_DONE;
      sqlite3_finalize(st);
      st = NULL;
    }
    ok = ok && check_src_add(db, "sw", s2, CHECK_GUEST, &calls, sink) == 0
        && calls == 0
        && fetch_name_hash(db, "sw", "u1", u1_after)
        && fetch_name_hash(db, "sw", "u2", u2_after)
        && memcmp(u1_after, u2_before, TREE_HASH_BYTES) == 0
        && memcmp(u2_after, u1_before, TREE_HASH_BYTES) == 0;
    if (ok) {
      ok = sqlite3_prepare_v2(db, "SELECT count(*) FROM checks WHERE hash = ?1 AND kind != 'typed'", -1, &st, NULL) == SQLITE_OK
          && sqlite3_bind_blob(st, 1, u1_after, (int)TREE_HASH_BYTES, SQLITE_STATIC) == SQLITE_OK
          && sqlite3_step(st) == SQLITE_ROW;
      if (ok) extra_checks = sqlite3_column_int(st, 0);
      sqlite3_finalize(st);
      ok = ok && extra_checks == 0;
    }
    db_close(db);
    if (!ok) fprintf(stderr, "review fail: db-store-2/3 swap/checks\n");
  }

  /* 5. DB-STORE-4 & EQ-5: aliases sharing a hash during active recheck do not trigger REFUSE_NAME or NAME_UNKNOWN. */
  if (ok) {
    sqlite3 *db = NULL;
    int calls = 0;
    const char *a1 =
      "def T : Type 0 := Sum Unit Unit\n"
      "def f : Unit -> Unit := fun (u : Unit) => u\n"
      "def aa : Unit := unit\n"
      "def bb : Unit := unit\n"
      "def use : T -> Unit := fun (x : T) => f (either (fun (_ : Unit) => aa) (fun (_ : Unit) => bb) x)\n";
    const char *a2 =
      "def f : Unit -> Unit := fun (u : Unit) => (fun (z : Unit) => z) u\n"
      "def bb : Unit := unit\n";
    const char *a3 =
      "def T : Type 0 := Unit\n"
      "def bb : Unit := unit\n";
    unsigned char alt[SHA256_DIGEST];
    memset(alt, 0x22, sizeof alt);
    snprintf(path, sizeof path, "%s/rev-alias.db", dir);
    remove(path);
    ok = db_open(&db, path, DB_OPEN_WRITE) == DB_OK
        && check_src_add(db, "al", a1, CHECK_GUEST, &calls, sink) == 0;
    /* Update f under a different checker_hash with bb in file and aa outside sharing hash: forces active recheck (calls == 1). */
    if (ok) {
      Arena arena;
      DeclList decls;
      Machine m;
      Diag diag;
      SwapCtx ctx;
      arena_init(&arena, (size_t)64 << 20);
      diag_init(&diag);
      ok = front_load(&arena, "<al>", a2, strlen(a2), &decls, &diag)
          && check_program(&arena, &decls, &m, &diag, CHECK_GUEST);
      if (ok) {
        memset(&ctx, 0, sizeof ctx);
        ctx.arena = &arena; ctx.path = "<al>"; ctx.text = a2; ctx.len = strlen(a2);
        ctx.mode = CHECK_GUEST;
        ok = store_add(db, "al", &m, alt, swap_recheck, &ctx, sink) == 0 && ctx.calls == 1;
      }
      arena_release(&arena);
    }
    /* Breaking type-alias update while bb is in file and aa is outside alias: must fail in recheck on "use" with TYPE_MISMATCH. */
    if (ok) {
      Arena arena;
      DeclList decls;
      Machine m;
      Diag diag;
      SwapCtx ctx;
      arena_init(&arena, (size_t)64 << 20);
      diag_init(&diag);
      ok = front_load(&arena, "<al>", a3, strlen(a3), &decls, &diag)
          && check_program(&arena, &decls, &m, &diag, CHECK_GUEST);
      if (ok) {
        memset(&ctx, 0, sizeof ctx);
        ctx.arena = &arena; ctx.path = "<al>"; ctx.text = a3; ctx.len = strlen(a3);
        ctx.mode = CHECK_GUEST;
        ok = store_add(db, "al", &m, alt, swap_recheck, &ctx, sink) == 1
            && ctx.calls == 1
            && ctx.diag.code != NULL && strcmp(ctx.diag.code, "TYPE_MISMATCH") == 0
            && strcmp(ctx.diag.def, "use") == 0;
      }
      arena_release(&arena);
    }
    db_close(db);
    if (!ok) fprintf(stderr, "review fail: db-store-4/eq-5 alias recheck\n");
  }

  /* 6. DB-STORE-7 & DB-STORE-8: store_rename NULL/empty args and pre-existing user_version 0 DB rejection. */
  if (ok) {
    sqlite3 *db = NULL;
    DbFault f = DB_FAULT_OK;
    snprintf(path, sizeof path, "%s/rev-uv0.db", dir);
    remove(path);
    ok = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) == SQLITE_OK
        && sqlite3_exec(db, "CREATE TABLE foreign_junk (x INT)", NULL, NULL, NULL) == SQLITE_OK;
    sqlite3_close(db);
    db = NULL;
    ok = ok && db_open_fault(&db, path, DB_OPEN_WRITE, &f) == DB_ERR_SCHEMA && f == DB_FAULT_CORRUPT && db == NULL;
    snprintf(path, sizeof path, "%s/rev-ren-null.db", dir);
    remove(path);
    ok = ok && db_open(&db, path, DB_OPEN_WRITE) == DB_OK
        && store_rename(db, "ns", NULL, "b", NULL, NULL, sink) == 1
        && store_rename(db, "ns", "a", NULL, NULL, NULL, sink) == 1
        && store_rename(db, "ns", "a", "", NULL, NULL, sink) == 1;
    db_close(db);
    if (!ok) fprintf(stderr, "review fail: db-store-7/8\n");
  }

  /* 7. EQ-1, EQ-2, EQ-6, EQ-7, EQ-8, EQ-9: export round-trip of Prod/Option/PLAM@/x0..w0 + deep blob rejection. */
  if (ok) {
    sqlite3 *db = NULL;
    Arena arena;
    DeclList decls;
    Machine dom;
    Diag diag;
    char *exported = NULL;
    size_t exported_len = 0;
    const char *src =
      "def x0 : Unit := unit\n"
      "def y0 : Unit := unit\n"
      "def z0 : Unit := unit\n"
      "def w0 : Unit := unit\n"
      "def po : Prod Unit (Option Unit) := pair unit (some unit)\n"
      "def pAt : Unit := (fun (i : I) => unit) @ i0\n"
      "def useFresh : Unit -> Unit := fun (u : Unit) => u\n"
      "def hc : Path Unit unit unit := fun (j : I) => hcomp Unit (~j \\/ j) (fun (i : I) => [ ~j -> unit, j -> unit ]) unit\n";
    unsigned char deep_blob[TREE_MAX_DEPTH + 16u];
    unsigned char deep_hash[TREE_HASH_BYTES];
    const char *type_text = NULL;
    const char *shape = NULL;
    DbFault ex_f = DB_FAULT_OK;
    sqlite3_stmt *st = NULL;
    snprintf(path, sizeof path, "%s/rev-eq.db", dir);
    remove(path);
    arena_init(&arena, (size_t)64 << 20);
    diag_init(&diag);
    ok = db_open(&db, path, DB_OPEN_WRITE) == DB_OK
        && check_src_add(db, "ns:colon", src, CHECK_GUEST, NULL, sink) == 0
        && front_load(&arena, "<dom>", "", 0u, &decls, &diag)
        && check_program(&arena, &decls, &dom, &diag, CHECK_GUEST)
        && export_text(db, &dom, CHECK_GUEST, &arena, "ns:colon", NULL, 0u, "export", &exported, &exported_len, sink) == 0
        && exported != NULL && exported_len > 0u;
    /* Re-add exported text into fresh DB and compare po/pAt/hc hashes. */
    if (ok) {
      sqlite3 *db2 = NULL;
      char path2[512];
      unsigned char h1[TREE_HASH_BYTES], h2[TREE_HASH_BYTES];
      snprintf(path2, sizeof path2, "%s/rev-eq2.db", dir);
      remove(path2);
      ok = db_open(&db2, path2, DB_OPEN_WRITE) == DB_OK
          && check_src_add(db2, "ns:colon", exported, CHECK_GUEST, NULL, sink) == 0
          && fetch_name_hash(db, "ns:colon", "po", h1) && fetch_name_hash(db2, "ns:colon", "po", h2)
          && memcmp(h1, h2, TREE_HASH_BYTES) == 0
          && fetch_name_hash(db, "ns:colon", "pAt", h1) && fetch_name_hash(db2, "ns:colon", "pAt", h2)
          && memcmp(h1, h2, TREE_HASH_BYTES) == 0
          && fetch_name_hash(db, "ns:colon", "hc", h1) && fetch_name_hash(db2, "ns:colon", "hc", h2)
          && memcmp(h1, h2, TREE_HASH_BYTES) == 0;
      db_close(db2);
    }
    free(exported);
    /* EQ-9 & query NEW-2: query name with colon in namespace ("ns:colon:po") and small out_limit truncation. */
    if (ok) {
      QueryEnv qenv = {&arena, &dom, CHECK_GUEST, NULL, 0u};
      QueryEnv qsmall = {&arena, &dom, CHECK_GUEST, NULL, 16u};
      ok = query_run_env(db, &qenv, "name", "ns:colon:po", sink) == 0
          && query_run_env(db, &qsmall, "name", "ns:colon:po", sink) == 0;
    }
    /* EQ-6 & EQ-8: deep > TREE_MAX_DEPTH and malformed PAPP/PATHP/PLAM/PI blobs fail with rc == 2 and DB_FAULT_CORRUPT. */
    if (ok) {
      static const unsigned char bad_papp[] = {0x0c, 0x0e, 0x0e, 0x02, 0x00, 0x00};
      static const unsigned char bad_pathp[] = {0x0d, 0x0e, 0x0e, 0x00};
      static const unsigned char bad_plam[] = {0x0b, 0x0e, 0x0e};
      static const unsigned char bad_pi[] = {0x07, 0x00, 0x00};
      const unsigned char *bads[4] = {bad_papp, bad_pathp, bad_plam, bad_pi};
      size_t bad_lens[4] = {sizeof bad_papp, sizeof bad_pathp, sizeof bad_plam, sizeof bad_pi};
      size_t bi;
      memset(deep_blob, 0x10, sizeof deep_blob - 1u); /* TREE_TAG_INEG chain */
      deep_blob[sizeof deep_blob - 1u] = 0x0e;         /* TREE_TAG_IZERO */
      memset(deep_hash, 0x99, sizeof deep_hash);
      ok = sqlite3_prepare_v2(db, "INSERT INTO defs (hash, kind, tree, type_hash) VALUES (?1, 'type', ?2, NULL)", -1, &st, NULL) == SQLITE_OK
          && sqlite3_bind_blob(st, 1, deep_hash, (int)TREE_HASH_BYTES, SQLITE_STATIC) == SQLITE_OK
          && sqlite3_bind_blob(st, 2, deep_blob, (int)sizeof deep_blob, SQLITE_STATIC) == SQLITE_OK
          && sqlite3_step(st) == SQLITE_DONE;
      sqlite3_finalize(st);
      ok = ok && export_type_text(db, &dom, CHECK_GUEST, &arena, deep_hash, &type_text, &shape, &ex_f) == 2
          && ex_f == DB_FAULT_CORRUPT;
      for (bi = 0; ok && bi < 4u; bi++) {
        unsigned char bh[TREE_HASH_BYTES];
        memset(bh, (int)(0xa0u + bi), sizeof bh);
        ex_f = DB_FAULT_OK;
        ok = sqlite3_prepare_v2(db, "INSERT INTO defs (hash, kind, tree, type_hash) VALUES (?1, 'type', ?2, NULL)", -1, &st, NULL) == SQLITE_OK
            && sqlite3_bind_blob(st, 1, bh, (int)TREE_HASH_BYTES, SQLITE_STATIC) == SQLITE_OK
            && sqlite3_bind_blob(st, 2, bads[bi], (int)bad_lens[bi], SQLITE_STATIC) == SQLITE_OK
            && sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
        ok = ok && export_type_text(db, &dom, CHECK_GUEST, &arena, bh, &type_text, &shape, &ex_f) == 2
            && ex_f == DB_FAULT_CORRUPT;
      }
    }
    arena_release(&arena);
    db_close(db);
    if (!ok) fprintf(stderr, "review fail: eq-1/2/6/7/8/9\n");
  }

  /* S6: host top-k exact M3/D2 tie-break order (score desc, hash asc, truncate k). */
  if (ok) {
    char dbp[512];
    sqlite3 *db = NULL;
    unsigned char mh[TREE_HASH_BYTES];
    unsigned char h_low[TREE_HASH_BYTES];
    unsigned char h_mid[TREE_HASH_BYTES];
    unsigned char h_hi[TREE_HASH_BYTES];
    unsigned char v_same[STORE_VEC_BYTES];
    unsigned char v_best[STORE_VEC_BYTES];
    unsigned char v_q[STORE_VEC_BYTES];
    unsigned char dummy[4] = {0x01, 0x02, 0x03, 0x04};
    StoreTopK topk;
    memset(mh, 0x33, sizeof mh);
    memset(h_low, 0x10, sizeof h_low);
    memset(h_mid, 0x50, sizeof h_mid);
    memset(h_hi, 0x90, sizeof h_hi);
    memset(v_same, 0, sizeof v_same);
    memset(v_best, 0, sizeof v_best);
    memset(v_q, 0, sizeof v_q);
    /* Lane 0: q=100, same=10 (score 1000), best=50 (score 5000). */
    v_q[0] = 100u;
    v_same[0] = 10u;
    v_best[0] = 50u;
    snprintf(dbp, sizeof dbp, "%s/rev-s6-topk.db", dir);
    remove(dbp);
    ok = db_open(&db, dbp, DB_OPEN_WRITE) == DB_OK;
    ok = ok && exec_blob2(db, "INSERT INTO defs (hash, kind, tree, type_hash) VALUES (?1, 'term', ?2, NULL)", h_hi, TREE_HASH_BYTES, dummy, 4) == SQLITE_DONE;
    ok = ok && exec_blob2(db, "INSERT INTO defs (hash, kind, tree, type_hash) VALUES (?1, 'term', ?2, NULL)", h_low, TREE_HASH_BYTES, dummy, 4) == SQLITE_DONE;
    ok = ok && exec_blob2(db, "INSERT INTO defs (hash, kind, tree, type_hash) VALUES (?1, 'term', ?2, NULL)", h_mid, TREE_HASH_BYTES, dummy, 4) == SQLITE_DONE;
    {
      sqlite3_stmt *st = NULL;
      const char *nms[3] = {"z_tie_low", "a_tie_hi", "m_best"};
      const unsigned char *hs[3] = {h_low, h_hi, h_mid};
      const unsigned char *vs[3] = {v_same, v_same, v_best};
      int ti;
      for (ti = 0; ok && ti < 3; ti++) {
        ok = sqlite3_prepare_v2(db, "INSERT INTO names (namespace, name, hash) VALUES ('tk', ?1, ?2)", -1, &st, NULL) == SQLITE_OK
            && sqlite3_bind_text(st, 1, nms[ti], -1, SQLITE_STATIC) == SQLITE_OK
            && sqlite3_bind_blob(st, 2, hs[ti], (int)TREE_HASH_BYTES, SQLITE_STATIC) == SQLITE_OK
            && sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
        st = NULL;
        ok = ok && store_vector_put(db, hs[ti], mh, vs[ti]) == SQLITE_OK;
      }
    }
    memset(&topk, 0, sizeof topk);
    ok = ok && store_topk_vectors(db, "tk", mh, v_q, 2u, &topk) == SQLITE_OK
        && topk.count == 2u
        && strcmp(topk.items[0].name, "m_best") == 0 && topk.items[0].score == 5000
        && strcmp(topk.items[1].name, "z_tie_low") == 0 && topk.items[1].score == 1000
        && memcmp(topk.items[1].hash, h_low, TREE_HASH_BYTES) == 0;
    store_topk_free(&topk);
    db_close(db);
    if (!ok) fprintf(stderr, "review fail: s6 topk order\n");
  }

  fclose(sink);
  if (ok) puts("review regressions ok");
  return ok ? 0 : 1;
}

int main(int argc, char **argv) {
  if (argc == 2 && strcmp(argv[1], "kat") == 0) return run_kat();
  if (argc == 2 && strcmp(argv[1], "sqlite-version") == 0) {
    puts(sqlite3_libversion());
    return 0;
  }
  if (argc == 3 && strcmp(argv[1], "hash") == 0) return run_hash(argv[2]);
  if (argc == 3 && strcmp(argv[1], "fk") == 0) return run_fk(argv[2]);
  if (argc == 4 && strcmp(argv[1], "open") == 0) return run_open(argv[2], argv[3]);
  if (argc == 3 && strcmp(argv[1], "full") == 0) return run_full(argv[2]);
  if (argc == 3 && strcmp(argv[1], "make-uv2") == 0) return run_make_uv2(argv[2]);
  if (argc == 4 && strcmp(argv[1], "hold") == 0) return run_hold(argv[2], argv[3]);
  if (argc == 6 && strcmp(argv[1], "tx") == 0) return run_tx(argv[2], argv[3], argv[4], argv[5]);
  if (argc == 5 && strcmp(argv[1], "block-txlog") == 0)
    return run_add_custom(argv[2], argv[3], argv[4], CHECKER_HASH, 1);
  if (argc == 6 && strcmp(argv[1], "rewrite-block") == 0)
    return run_rewrite_block(argv[2], argv[3], argv[4], argv[5]);
  if (argc == 8 && strcmp(argv[1], "seed-vec") == 0)
    return run_seed_vec(argv[2], argv[3], argv[4], argv[5], argv[6], argv[7]);
  if (argc == 6 && strcmp(argv[1], "checker-swap") == 0) {
    unsigned char custom[SHA256_DIGEST];
    if (!parse_hex64(argv[5], custom)) return 2;
    return run_add_custom(argv[2], argv[3], argv[4], custom, 0);
  }
  if (argc == 5 && strcmp(argv[1], "check-valid") == 0)
    return run_check_valid(argv[2], argv[3], argv[4]);
  if (argc == 3 && strcmp(argv[1], "dump") == 0) return run_dump(argv[2]);
  if (argc == 3 && strcmp(argv[1], "review") == 0) return run_review(argv[2]);
  fputs("usage: storetool kat|sqlite-version|hash|fk|open|full|hold|tx|block-txlog|checker-swap|check-valid|dump|review ...\n", stderr);
  return 2;
}
