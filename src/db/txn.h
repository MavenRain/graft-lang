/* JSON transaction target (--txn) and atomic applier (apply-txn) for S7
 * (R1 / E-2, M4, Q-S7-3 (a), Q-S7-4 (a)). Strictly total, integer-only. */
#ifndef GRAFT_DB_TXN_H
#define GRAFT_DB_TXN_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "db/db.h"
#include "db/store.h"
#include "front/check.h"
#include "front/core.h"

#define TXN_SCHEMA "graft-lang/txn/v1"
#define TXN_MAX_BYTES ((size_t)4u * 1024u * 1024u)
#define TXN_MAX_DEPTH 32u
#define TXN_MAX_ITEMS 65536u

typedef struct {
  char *name;
  unsigned char hash[TREE_HASH_BYTES];
} TxnTarget;

typedef struct {
  char *name;
  char *text;
  size_t text_len;
} TxnDef;

typedef struct {
  char *name;
  unsigned char old_hash[TREE_HASH_BYTES];
  unsigned char new_hash[TREE_HASH_BYTES];
} TxnRepoint;

typedef struct {
  unsigned defs;
  unsigned types;
  unsigned refs;
  unsigned names;
  unsigned repointed;
  unsigned rehashed;
  unsigned rechecked;
  unsigned laws;
} TxnCounts;

typedef struct {
  char *ns;
  unsigned char checker_hash[TREE_HASH_BYTES];
  unsigned char base_root[TREE_HASH_BYTES];
  unsigned char post_root[TREE_HASH_BYTES];
  TxnTarget *targets;
  uint32_t target_count;
  TxnDef *defs;
  uint32_t def_count;
  unsigned char *new_hashes;
  uint32_t new_hash_count;
  TxnRepoint *repoints;
  uint32_t repoint_count;
  TxnCounts counts;
  uint32_t l2_checks;
  uint32_t law_cost;
} TxnDoc;

typedef enum {
  TXN_PARSE_OK = 0,
  TXN_PARSE_TRUNCATED,
  TXN_PARSE_MALFORMED,
  TXN_PARSE_SCHEMA,
  TXN_PARSE_LAW_VERDICT,
  TXN_PARSE_NOMEM
} TxnParseStatus;

typedef struct {
  const char *db_path;               /* required when db == NULL */
  sqlite3 *db;                       /* optional pre-opened DB handle */
  const char *txn_path;              /* path label for diagnostics */
  const char *txn_bytes;             /* JSON transaction document bytes */
  size_t txn_len;
  CheckMode mode;                    /* CHECK_GUEST or CHECK_KIT */
  const unsigned char *checker_hash; /* CHECKER_HASH (32 bytes) */
  int dry_run;                       /* nonzero: verify claims, print counts, ROLLBACK */
  /* Optional hook invoked right before store_rewrite (for TOCTOU testing). */
  int (*before_commit)(void *ctx, sqlite3 *db);
  void *before_commit_ctx;
} TxnApplyRequest;

void txn_doc_free(TxnDoc *doc);

/* Total integer-only parser for graft-lang/txn/v1 documents. */
TxnParseStatus txn_doc_parse(const char *bytes, size_t len, TxnDoc *out);

/* Writes one deterministic graft-lang/txn/v1 JSON document on OUT using
 * store_json* writers. Returns 1 on success or 0 on write error. */
int txn_write_summary(const StoreTxnSummary *summary, FILE *out);

typedef struct {
  const char *out_path;
} TxnEmitTarget;

/* StoreTxnHook that writes SUMMARY to the file path in CTX (const TxnEmitTarget *).
 * Refuses 0-repoint summaries with kind "txn", constraint "empty transaction". */
int txn_emit_file_hook(void *ctx, const StoreTxnSummary *summary,
                       StoreFaultKind *fault_kind,
                       char *fault_name, size_t fault_name_cap,
                       char *fault_constraint, size_t fault_constraint_cap);

/* Parses, fully re-derives, verifies claims, and atomically commits a
 * graft-lang/txn/v1 transaction document to DB. Returns 0 on commit (one JSON
 * counts line on OUT) or 1 on refusal/rollback (one JSON fault line on OUT). */
int txn_apply_run(const TxnApplyRequest *req, Arena *arena, FILE *out);

#endif
