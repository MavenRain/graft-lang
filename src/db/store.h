/* The codebase writer and SHA-256 definition hasher (S3, Q-S3-1 (a),
 * Q-S3-2 (a), R1 / E-3). `store_add` hashes the program definitions of a
 * checked Machine in declaration order and stores them in one transaction.
 * Domain tags (ASCII followed by one 0x00 byte):
 *   graft-lang/def/v1     type hashes and definition hashes
 *   graft-lang/checker/v1 checker_hash (see src/db/checkerhashtool.c)
 *   graft-lang/root/v1    txlog.root_hash over all names rows in
 *                         (namespace, name) order */
#ifndef GRAFT_DB_STORE_H
#define GRAFT_DB_STORE_H

#include <stdint.h>
#include <stdio.h>

#include "db/db.h"
#include "db/tree.h"

#define STORE_TAG_DEF "graft-lang/def/v1"
#define STORE_TAG_ROOT "graft-lang/root/v1"
#define STORE_VEC_BYTES 1536u

/* Transitive named dependents of hash ?1 across all namespaces, stepping only
 * through named hashes. Columns: namespace, name, hash. Shared with query.c. */
#define STORE_ALL_DEPENDENTS_SQL \
  "WITH RECURSIVE dep(h) AS (" \
  "  SELECT r.from_hash FROM refs r JOIN names n ON n.hash = r.from_hash WHERE r.to_hash = ?1" \
  "  UNION" \
  "  SELECT r.from_hash FROM refs r JOIN dep ON r.to_hash = dep.h JOIN names n ON n.hash = r.from_hash" \
  ") SELECT DISTINCT n.namespace, n.name, n.hash FROM names n JOIN dep ON n.hash = dep.h"

/* The canonical bytes of one definition and the hash of its type. */
typedef struct {
  TreeBuf term;
  TreeBuf type;
  unsigned char type_hash[TREE_HASH_BYTES];
  int is_type_def;
  int is_equiv_def;
} StoreDef;

/* The kind field of a JSON fault line: a refused definition, a type
 * constraint of a dependent, a database I/O fault (R1 / E-3), a host
 * model transport/decode fault (S5, M7), a cubical law failure (S6), or a
 * JSON transaction document fault (S7, R1 / E-2). */
typedef enum {
  STORE_KIND_DEFINITION,
  STORE_KIND_TYPE,
  STORE_KIND_DB,
  STORE_KIND_MODEL,
  STORE_KIND_LAW,
  STORE_KIND_TXN
} StoreFaultKind;

/* One precomputed stored embedding row for vectors(def_hash, model_hash, vec). */
typedef struct {
  unsigned char def_hash[TREE_HASH_BYTES];
  unsigned char vec[STORE_VEC_BYTES];
} StoreVector;

/* Precomputed vectors attached to a store_add_vectors transaction (S5, M1). */
typedef struct {
  unsigned char model_hash[TREE_HASH_BYTES];
  const StoreVector *items;
  uint32_t count;
} StoreVectors;

/* OUT = SHA-256("graft-lang/def/v1\0" || TYPE->bytes). */
void store_type_hash(unsigned char out[TREE_HASH_BYTES], const TreeBuf *type);

/* OUT = SHA-256("graft-lang/def/v1\0" || TERM->bytes || TYPE_HASH). */
void store_def_hash(unsigned char out[TREE_HASH_BYTES], const TreeBuf *term,
                    const unsigned char type_hash[TREE_HASH_BYTES]);

/* Encodes and hashes program definition I. REFS points at HASHES and KNOWN.
 * Gives 1 on success: HASHES + I * 32 holds the def hash and KNOWN[I] is 1.
 * The caller frees OUT->term and OUT->type in each case. */
int store_hash_def(StoreDef *out, Machine *m, const TreeRefs *refs,
                   unsigned char *hashes, unsigned char *known, uint32_t i);

/* Computes the codebase root hash over all rows of names in (namespace, name)
 * order: SHA-256("graft-lang/root/v1\0" || (be64(|ns|) || ns || be64(|name|)
 * || name || hash)*). Gives SQLITE_OK on success, SQLITE_CORRUPT on a bad
 * row, or the SQLite error code. */
int store_root_hash(sqlite3 *db, unsigned char out[TREE_HASH_BYTES]);

/* Checks whether checks has a ('typed', 'ok') row for (HASH, CHECKER_HASH).
 * Sets *VALID to 1 or 0 and gives SQLITE_OK, or a SQLite error code. */
int store_check_valid(sqlite3 *db, const unsigned char hash[TREE_HASH_BYTES],
                      const unsigned char checker_hash[TREE_HASH_BYTES], int *valid);

/* TEXT as a JSON string on OUT (shared with query.c and export.c). */
void store_json(FILE *out, const char *text);
/* Writes exactly LEN bytes as a JSON string, including embedded NUL bytes. */
void store_json_bytes(FILE *out, const char *text, size_t len);

/* One JSON fault line {"fault":VERB,"hash","name","constraint","kind"} on OUT.
 * HASH NULL gives an empty hash. KIND is "definition", "type constraint" or
 * "db"; for "db", CONSTRAINT is the DbFault text (Busy, Full or Corrupt). */
void store_fault_line(FILE *out, const char *verb, const unsigned char *hash,
                      const char *name, const char *constraint, StoreFaultKind kind);

/* Re-check hook of store_add. KEEP holds KEEP_COUNT stored hashes (32 bytes
 * each) in namespace NS that need a checker call (e.g. invalidated checker
 * hash or updated type alias) plus their context definitions. The hook checks
 * the file text followed by the export text of KEEP as one program and gives
 * that Machine (valid until store_add returns), or NULL. If the hook prints
 * one fault line on OUT before returning NULL, it sets *PRINTED to 1. */
typedef Machine *(*StoreRecheck)(void *ctx, sqlite3 *db, const char *ns,
                                 const Machine *m, const unsigned char *keep,
                                 uint32_t keep_count, FILE *out, int *printed);

/* Stores the program definitions of M under namespace NS in DB in one
 * BEGIN IMMEDIATE .. COMMIT. Same-type updates rehash transitive dependents
 * in NS whose check verdict matches CHECKER_HASH without a checker call;
 * dependents with a stale checker_hash or whose updated target is a type
 * definition are re-checked via RECHECK. Type changes with outside dependents
 * in NS refuse and roll back unless the same file updates every affected
 * dependent. Success: one JSON counts line on OUT, returns 0. Failure:
 * ROLLBACK, one JSON fault line on OUT, returns 1. */
int store_add(sqlite3 *db, const char *ns, Machine *m,
              const unsigned char checker_hash[TREE_HASH_BYTES],
              StoreRecheck recheck, void *ctx, FILE *out);

/* Same as store_add, plus inserts every VECS entry into vectors inside the
 * same BEGIN IMMEDIATE .. COMMIT transaction (S5, M1). VECS NULL matches
 * store_add. */
int store_add_vectors(sqlite3 *db, const char *ns, Machine *m,
                      const unsigned char checker_hash[TREE_HASH_BYTES],
                      const StoreVectors *vecs,
                      StoreRecheck recheck, void *ctx, FILE *out);

/* Inserts or replaces one 1536-byte vector row keyed by (DEF_HASH, MODEL_HASH).
 * Returns SQLITE_OK on success or the SQLite error code (e.g. FK refusal). */
int store_vector_put(sqlite3 *db, const unsigned char def_hash[TREE_HASH_BYTES],
                     const unsigned char model_hash[TREE_HASH_BYTES],
                     const unsigned char vec[STORE_VEC_BYTES]);

/* Reads the 1536-byte vector row for (DEF_HASH, MODEL_HASH). Sets *FOUND to 1
 * and writes VEC_OUT when present, or *FOUND to 0 when absent. Returns
 * SQLITE_OK, SQLITE_CORRUPT on a bad blob, or the SQLite error code. */
int store_vector_get(sqlite3 *db, const unsigned char def_hash[TREE_HASH_BYTES],
                     const unsigned char model_hash[TREE_HASH_BYTES],
                     unsigned char vec_out[STORE_VEC_BYTES], int *found);

/* Optional name validation hook of store_rename (runs before UPDATE with no
 * SQLite writes). Gives 1 (valid) or 0 (refused: "bad name"). */
typedef int (*StoreNameCheck)(void *ctx, const char *new_name);

/* One retrieved entry from host top-k over stored vectors (S6, M3, D2). */
typedef struct {
  char *name;
  unsigned char hash[TREE_HASH_BYTES];
  int64_t score;
} StoreTopKItem;

typedef struct {
  StoreTopKItem *items;
  uint32_t count;
} StoreTopK;

/* Target snapshot re-verified inside BEGIN IMMEDIATE (S6, F3, Q-S6-4 (a)). */
typedef struct {
  const char *name;
  unsigned char hash[TREE_HASH_BYTES];
} StoreTargetSnap;

/* One candidate definition text recorded in a JSON transaction document (S7). */
typedef struct {
  const char *name;
  const char *text;
  size_t text_len;
} StoreTxnDef;

/* One name repoint observed during a rewrite transaction (S7). */
typedef struct {
  char *name;
  unsigned char old_hash[TREE_HASH_BYTES];
  unsigned char new_hash[TREE_HASH_BYTES];
} StoreTxnRepoint;

/* Derived transaction summary handed to StoreTxnHook right before COMMIT or
 * dry-run ROLLBACK (S7, Q-S7-3 (a), Q-S7-4 (a)). */
typedef struct {
  const char *ns;
  const unsigned char *checker_hash;
  const unsigned char *base_root;
  const unsigned char *post_root;
  const StoreTargetSnap *targets;
  uint32_t target_count;
  const StoreTxnDef *defs;
  uint32_t def_count;
  const unsigned char *new_hashes;
  uint32_t new_hash_count;
  const StoreTxnRepoint *repoints;
  uint32_t repoint_count;
  unsigned defs_count;
  unsigned types_count;
  unsigned refs_count;
  unsigned names_count;
  unsigned repointed_count;
  unsigned rehashed_count;
  unsigned rechecked_count;
  unsigned laws_count;
  uint32_t law_cost;
  const char *counts_json;
} StoreTxnSummary;

/* Optional hook invoked inside BEGIN IMMEDIATE after writes and post_root
 * hashing, before COMMIT (or before ROLLBACK when dry_run is nonzero).
 * Returns 1 to proceed, or 0 after setting *fault_kind and fault_constraint
 * (and optionally fault_name) to refuse and ROLLBACK. */
typedef int (*StoreTxnHook)(void *ctx, const StoreTxnSummary *summary,
                            StoreFaultKind *fault_kind,
                            char *fault_name, size_t fault_name_cap,
                            char *fault_constraint, size_t fault_constraint_cap);

/* Parameters for an atomic rewrite transaction (S6, M4, Q-S6-1 (a), Q-S6-4 (a),
 * S7, Q-S7-3 (a), Q-S7-4 (a)). */
typedef struct {
  const StoreTargetSnap *targets;
  uint32_t target_count;
  const StoreVectors *vecs;
  uint32_t law_cost; /* >= 1: writes checks.kind = 'law' rows under CHECKER_HASH */
  const unsigned char *root_hash; /* optional pre-retrieval codebase snapshot */
  int dry_run;                    /* S7: ROLLBACK after txn_hook instead of COMMIT */
  int check_root_first;           /* S7: verify root_hash before targets */
  const char *verb;               /* optional verb override (NULL -> "rewrite") */
  const StoreTxnDef *txn_defs;
  uint32_t txn_def_count;
  StoreTxnHook txn_hook;
  void *txn_hook_ctx;
} StoreRewriteOpts;

/* Looks up (NS, NAME) in names. Sets *FOUND = 1 and writes HASH_OUT when
 * present, or *FOUND = 0 when absent. Returns SQLITE_OK, SQLITE_CORRUPT or
 * the SQLite error code. */
int store_lookup_name(sqlite3 *db, const char *ns, const char *name,
                      unsigned char hash_out[TREE_HASH_BYTES], int *found);

/* Computes host top-k over stored vectors in namespace NS for MODEL_HASH
 * against QUERY_VEC in M3/D2 order (score desc, def hash asc, name asc),
 * truncated to K. Caller frees OUT with store_topk_free. Returns SQLITE_OK,
 * SQLITE_CORRUPT, SQLITE_NOMEM or the SQLite error code. */
int store_topk_vectors(sqlite3 *db, const char *ns,
                       const unsigned char model_hash[TREE_HASH_BYTES],
                       const unsigned char query_vec[STORE_VEC_BYTES],
                       uint32_t k, StoreTopK *out);

void store_topk_free(StoreTopK *topk);

/* Collects distinct transitive named dependent hashes in NS of the COUNT
 * hashes in TARGET_HASHES (32 bytes each). Writes malloc'd 32-byte array to
 * *DEPS_OUT and count to *COUNT_OUT (caller frees *DEPS_OUT). Returns
 * SQLITE_OK or the SQLite error code. */
int store_ns_dependents(sqlite3 *db, const char *ns,
                        const unsigned char *target_hashes, uint32_t target_count,
                        unsigned char **deps_out, uint32_t *count_out);

/* Atomic rewrite transaction in one BEGIN IMMEDIATE .. COMMIT (S6, M4).
 * Re-reads each target snapshot in OPTS inside the transaction (faulting with
 * kind "db", constraint "stale target" on any change). When root_hash is
 * supplied, also refuses any changed name map with "stale codebase" before
 * writing the checked context. Updates defs/refs/names,
 * rehashes or rechecks dependents, writes optional vectors and checks.kind =
 * 'law' rows, and records one txlog row with verb "rewrite". Returns 0 on
 * commit (one JSON counts line on OUT) or 1 on rollback (one JSON fault line). */
int store_rewrite(sqlite3 *db, const char *ns, Machine *m,
                  const unsigned char checker_hash[TREE_HASH_BYTES],
                  const StoreRewriteOpts *opts,
                  StoreRecheck recheck, void *ctx, FILE *out);

/* Renames (NS, OLD) to (NS, NEW_NAME) in DB in one BEGIN IMMEDIATE .. COMMIT.
 * Updates 1 names row and inserts 1 txlog row; defs, refs and checks do not
 * change. Success: one JSON counts line on OUT, returns 0. Refusal or DB
 * fault: ROLLBACK, one JSON fault line on OUT, returns 1. */
int store_rename(sqlite3 *db, const char *ns, const char *old,
                 const char *new_name, StoreNameCheck check, void *ctx, FILE *out);

#endif
