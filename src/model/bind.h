/* Store-model binding: add-time vector preparation and read-only eval lookup
 * (S5, M1, D6, R1). Strictly total, integer-only. */
#ifndef GRAFT_MODEL_BIND_H
#define GRAFT_MODEL_BIND_H

#include <stdint.h>

#include "db/db.h"
#include "db/store.h"
#include "front/check.h"
#include "front/core.h"
#include "model/embed.h"
#include "model/http.h"
#include "model/model.h"

/* Computes CodeRankEmbed vectors for every ORIGIN_PROGRAM definition in M
 * BEFORE opening a SQLite write transaction (D6).
 * Returns 1 on success (*ITEMS_OUT caller-freed, *COUNT_OUT set, *FAULT_OUT = MODEL_OK).
 * On any fault, frees partials, sets *FAULT_OUT, *FAULT_NAME_OUT and FAULT_HASH_OUT,
 * and returns 0 (nothing written to DB). */
int model_embed_machine(const NetOps *ops, const EmbedConfig *cfg,
                        Machine *m, CheckMode mode, Arena *arena,
                        StoreVector **items_out, uint32_t *count_out,
                        unsigned char fault_hash_out[TREE_HASH_BYTES],
                        const char **fault_name_out, ModelFault *fault_out);

/* Same as model_embed_machine, skipping definitions whose (def_hash, model_hash)
 * row is already stored in DB (S6 rewrite: embed only new definitions before
 * BEGIN IMMEDIATE). DB NULL embeds every ORIGIN_PROGRAM definition. */
int model_embed_machine_missing(const NetOps *ops, const EmbedConfig *cfg,
                                Machine *m, CheckMode mode, Arena *arena,
                                sqlite3 *db,
                                const unsigned char model_hash[TREE_HASH_BYTES],
                                StoreVector **items_out, uint32_t *count_out,
                                unsigned char fault_hash_out[TREE_HASH_BYTES],
                                const char **fault_name_out, ModelFault *fault_out);

typedef struct {
  unsigned char code_hash[TREE_HASH_BYTES];
  unsigned char def_hash[TREE_HASH_BYTES];
  int16_t comps[EMBED_DIMS];
} EmbedStoreEntry;

typedef struct {
  EmbedStoreEntry *entries;
  uint32_t count;
  uint32_t cap;
} EmbedStoreIndex;

/* Builds a read-only index from DB.vectors for MODEL_HASH over closed Code
 * definitions in M. No network calls occur. Returns 1 on success, 0 on DB/OOM
 * error (setting *DB_FAULT_OUT). */
int embed_store_build(sqlite3 *db, Machine *m,
                      const unsigned char model_hash[TREE_HASH_BYTES],
                      EmbedStoreIndex *idx, DbFault *db_fault_out);

/* Machine.embed_lookup callback backed by an EmbedStoreIndex. */
int embed_store_lookup(void *ctx, const unsigned char code_hash[32],
                       int16_t out[VEC_DIMS]);

/* Clears cached program def values in M and attaches IDX as M->embed_lookup. */
void embed_store_attach(Machine *m, EmbedStoreIndex *idx);

void embed_store_free(EmbedStoreIndex *idx);

#endif
