/* Atomic rewrite transaction orchestrator (S6, M4, M5, Q-S6-4 (a), R1).
 * Strictly total, integer-only (R1). */
#ifndef GRAFT_MODEL_REWRITE_H
#define GRAFT_MODEL_REWRITE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "db/db.h"
#include "db/store.h"
#include "front/check.h"
#include "front/core.h"
#include "model/http.h"

typedef struct {
  const char *db_path;               /* required when db == NULL */
  sqlite3 *db;                       /* optional pre-opened DB handle */
  const char *ns;                    /* namespace (derived from proposal FILE stem) */
  const char *prog_path;             /* proposal FILE path for diagnostics */
  const char *proposal_text;         /* proposal FILE bytes */
  size_t proposal_len;
  const char *query_name;            /* --query NAME (stored vector lookup) */
  uint32_t k;                        /* --k N */
  CheckMode mode;                    /* CHECK_GUEST or CHECK_KIT */
  const unsigned char *checker_hash; /* CHECKER_HASH (32 bytes) */
  /* Optional apply model (M2): apply_url NULL selects deterministic splice. */
  const char *apply_url;
  const char *apply_model;
  const char *apply_template;
  /* Embed model (M1): model + template compute model_hash for retrieval;
   * embed_url non-NULL also embeds new/rehashed definitions before BEGIN. */
  const char *embed_url;
  const char *embed_model;
  const char *embed_template;
  /* Optional S7 dry-run JSON transaction output path (M4, Q-S7-3 (a)). */
  const char *txn_out_path;
  /* Optional hook invoked right before store_rewrite (for TOCTOU testing). */
  int (*before_commit)(void *ctx, sqlite3 *db);
  void *before_commit_ctx;
} RewriteRequest;

/* Executes the full atomic rewrite pipeline: stored-vector top-k retrieval,
 * frontier proposal validation, FastApply / splice with L2 verification,
 * context + candidate type-check, optional pre-transaction embedding (D6),
 * and one BEGIN IMMEDIATE .. COMMIT via store_rewrite (with target snapshot
 * re-verification and checks.kind = 'law' rows).
 * Returns 0 on commit (one JSON counts line on OUT), 1 on refusal/fault (one
 * JSON fault line on OUT). */
int model_rewrite_run(const NetOps *ops, const RewriteRequest *req,
                      Arena *arena, FILE *out);

#endif
