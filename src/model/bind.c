/* Store-model binding: add-time vector prep and read-only eval lookup (S5, M1, D6). */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include "model/bind.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "db/export.h"

static int def_is_code_type(const Machine *m, const Value *type) {
  if (m == NULL || type == NULL || !val_is(type, OP_FAMILY)) return 0;
  if (type->inst >= m->family_count) return 0;
  return strcmp(m->families[type->inst].name, "Code") == 0;
}

static void hex_hash(const unsigned char h[TREE_HASH_BYTES], char out[65]) {
  static const char HEX[] = "0123456789abcdef";
  uint32_t i;
  for (i = 0u; i < TREE_HASH_BYTES; i++) {
    out[2u * i] = HEX[(h[i] >> 4u) & 0x0fu];
    out[2u * i + 1u] = HEX[h[i] & 0x0fu];
  }
  out[64] = '\0';
}

int model_embed_machine_missing(const NetOps *ops, const EmbedConfig *cfg,
                                Machine *m, CheckMode mode, Arena *arena,
                                sqlite3 *db,
                                const unsigned char model_hash[TREE_HASH_BYTES],
                                StoreVector **items_out, uint32_t *count_out,
                                unsigned char fault_hash_out[TREE_HASH_BYTES],
                                const char **fault_name_out, ModelFault *fault_out) {
  unsigned char *hashes = NULL;
  unsigned char *known = NULL;
  unsigned char *used = NULL;
  StoreVector *items = NULL;
  uint32_t prog_count = 0u;
  uint32_t count = 0u;
  uint32_t i;
  TreeRefs refs;
  size_t slots;

  if (items_out != NULL) *items_out = NULL;
  if (count_out != NULL) *count_out = 0u;
  if (fault_name_out != NULL) *fault_name_out = "";
  if (fault_out != NULL) *fault_out = MODEL_FAULT_IO;
  if (fault_hash_out != NULL) memset(fault_hash_out, 0, TREE_HASH_BYTES);
  if (cfg == NULL || m == NULL || arena == NULL || items_out == NULL || count_out == NULL)
    return 0;

  for (i = 0u; i < m->def_count; i++) {
    if (m->defs[i].origin == ORIGIN_PROGRAM) prog_count++;
  }
  if (prog_count == 0u) {
    if (fault_out != NULL) *fault_out = MODEL_OK;
    return 1;
  }

  slots = m->def_count == 0u ? 1u : (size_t)m->def_count;
  hashes = calloc(slots, TREE_HASH_BYTES);
  known = calloc(slots, 1u);
  used = calloc(slots, 1u);
  items = calloc((size_t)prog_count, sizeof *items);
  if (hashes == NULL || known == NULL || used == NULL || items == NULL) {
    free(hashes);
    free(known);
    free(used);
    free(items);
    if (fault_out != NULL) *fault_out = MODEL_FAULT_IO;
    return 0;
  }

  refs.m = m;
  refs.hashes = hashes;
  refs.known = known;
  refs.used = used;

  for (i = 0u; i < m->def_count; i++) {
    StoreDef sd;
    const unsigned char *h;
    char norm_buf[MODEL_EMBED_INPUT_CAP + 1u];
    char hex_buf[65];
    const char *input = NULL;
    size_t input_len = 0u;
    EmbedResult eres;
    ModelFault st;

    if (m->defs[i].origin != ORIGIN_PROGRAM) continue;
    memset(&sd, 0, sizeof sd);
    if (!store_hash_def(&sd, m, &refs, hashes, known, i)) {
      free(sd.term.bytes);
      free(sd.type.bytes);
      if (fault_name_out != NULL) *fault_name_out = m->defs[i].name;
      if (fault_out != NULL) *fault_out = MODEL_FAULT_IO;
      free(hashes);
      free(known);
      free(used);
      free(items);
      return 0;
    }
    h = hashes + (size_t)i * TREE_HASH_BYTES;

    if (db != NULL && model_hash != NULL) {
      unsigned char existing[STORE_VEC_BYTES];
      int found = 0;
      if (store_vector_get(db, h, model_hash, existing, &found) == SQLITE_OK && found) {
        free(sd.term.bytes);
        free(sd.type.bytes);
        continue;
      }
    }

    if (def_is_code_type(m, m->defs[i].type)) {
      const Value *v = def_value(m, i);
      unsigned char code_hash[TREE_HASH_BYTES];
      if (v != NULL && code_value_norm_hash(m, v, code_hash, norm_buf, sizeof norm_buf)) {
        input = norm_buf;
        input_len = strlen(norm_buf);
      }
    }
    if (input == NULL) {
      if (export_def_canonical(m, mode, arena, hashes, known, i,
                               sd.term.bytes, sd.term.len,
                               sd.type.bytes, sd.type.len,
                               &input, &input_len)) {
        /* Canonical anonymous surface text ready. */
      } else {
        hex_hash(h, hex_buf);
        input = hex_buf;
        input_len = 64u;
      }
    }
    free(sd.term.bytes);
    free(sd.type.bytes);

    st = model_embed_doc(ops, cfg, input, input_len, &eres);
    if (st != MODEL_OK) {
      if (fault_hash_out != NULL) memcpy(fault_hash_out, h, TREE_HASH_BYTES);
      if (fault_name_out != NULL) *fault_name_out = m->defs[i].name;
      if (fault_out != NULL) *fault_out = st;
      free(hashes);
      free(known);
      free(used);
      free(items);
      return 0;
    }

    memcpy(items[count].def_hash, h, TREE_HASH_BYTES);
    memcpy(items[count].vec, eres.blob, STORE_VEC_BYTES);
    count++;
  }

  free(hashes);
  free(known);
  free(used);
  *items_out = items;
  *count_out = count;
  if (fault_out != NULL) *fault_out = MODEL_OK;
  return 1;
}

int model_embed_machine(const NetOps *ops, const EmbedConfig *cfg,
                        Machine *m, CheckMode mode, Arena *arena,
                        StoreVector **items_out, uint32_t *count_out,
                        unsigned char fault_hash_out[TREE_HASH_BYTES],
                        const char **fault_name_out, ModelFault *fault_out) {
  return model_embed_machine_missing(ops, cfg, m, mode, arena, NULL, NULL,
                                     items_out, count_out,
                                     fault_hash_out, fault_name_out, fault_out);
}

static int embed_store_insert(EmbedStoreIndex *idx,
                              const unsigned char code_hash[TREE_HASH_BYTES],
                              const unsigned char def_hash[TREE_HASH_BYTES],
                              const int16_t comps[EMBED_DIMS]) {
  uint32_t k;
  for (k = 0u; k < idx->count; k++) {
    if (memcmp(idx->entries[k].code_hash, code_hash, TREE_HASH_BYTES) == 0) {
      if (memcmp(def_hash, idx->entries[k].def_hash, TREE_HASH_BYTES) < 0) {
        memcpy(idx->entries[k].def_hash, def_hash, TREE_HASH_BYTES);
        memcpy(idx->entries[k].comps, comps, EMBED_DIMS * sizeof comps[0]);
      }
      return 1;
    }
  }
  if (idx->count == idx->cap) {
    uint32_t new_cap = idx->cap == 0u ? 8u : idx->cap * 2u;
    EmbedStoreEntry *grown = realloc(idx->entries, (size_t)new_cap * sizeof *grown);
    if (grown == NULL) return 0;
    idx->entries = grown;
    idx->cap = new_cap;
  }
  memcpy(idx->entries[idx->count].code_hash, code_hash, TREE_HASH_BYTES);
  memcpy(idx->entries[idx->count].def_hash, def_hash, TREE_HASH_BYTES);
  memcpy(idx->entries[idx->count].comps, comps, EMBED_DIMS * sizeof comps[0]);
  idx->count++;
  return 1;
}

int embed_store_build(sqlite3 *db, Machine *m,
                      const unsigned char model_hash[TREE_HASH_BYTES],
                      EmbedStoreIndex *idx, DbFault *db_fault_out) {
  unsigned char *hashes = NULL;
  unsigned char *known = NULL;
  unsigned char *used = NULL;
  TreeRefs refs;
  size_t slots;
  uint32_t i;

  if (db_fault_out != NULL) *db_fault_out = DB_FAULT_OK;
  if (idx == NULL) return 0;
  memset(idx, 0, sizeof *idx);
  if (db == NULL || m == NULL || model_hash == NULL) {
    if (db_fault_out != NULL) *db_fault_out = DB_FAULT_CORRUPT;
    return 0;
  }

  slots = m->def_count == 0u ? 1u : (size_t)m->def_count;
  hashes = calloc(slots, TREE_HASH_BYTES);
  known = calloc(slots, 1u);
  used = calloc(slots, 1u);
  if (hashes == NULL || known == NULL || used == NULL) {
    free(hashes);
    free(known);
    free(used);
    if (db_fault_out != NULL) *db_fault_out = DB_FAULT_FULL;
    return 0;
  }

  refs.m = m;
  refs.hashes = hashes;
  refs.known = known;
  refs.used = used;

  for (i = 0u; i < m->def_count; i++) {
    StoreDef sd;
    const unsigned char *h;
    unsigned char blob[STORE_VEC_BYTES];
    int found = 0;
    int rc;

    if (m->defs[i].origin != ORIGIN_PROGRAM) continue;
    memset(&sd, 0, sizeof sd);
    if (!store_hash_def(&sd, m, &refs, hashes, known, i)) {
      free(sd.term.bytes);
      free(sd.type.bytes);
      continue;
    }
    free(sd.term.bytes);
    free(sd.type.bytes);
    if (!def_is_code_type(m, m->defs[i].type)) continue;

    h = hashes + (size_t)i * TREE_HASH_BYTES;
    rc = store_vector_get(db, h, model_hash, blob, &found);
    if (rc != SQLITE_OK) {
      if (db_fault_out != NULL) *db_fault_out = db_fault(rc);
      embed_store_free(idx);
      free(hashes);
      free(known);
      free(used);
      return 0;
    }
    if (found) {
      const Value *v = def_value(m, i);
      unsigned char code_hash[TREE_HASH_BYTES];
      if (v != NULL && code_value_norm_hash(m, v, code_hash, NULL, 0u)) {
        int16_t comps[EMBED_DIMS];
        embed_vec_unpack(blob, comps);
        if (!embed_store_insert(idx, code_hash, h, comps)) {
          if (db_fault_out != NULL) *db_fault_out = DB_FAULT_FULL;
          embed_store_free(idx);
          free(hashes);
          free(known);
          free(used);
          return 0;
        }
      }
    }
  }

  free(hashes);
  free(known);
  free(used);
  return 1;
}

int embed_store_lookup(void *ctx, const unsigned char code_hash[32],
                       int16_t out[VEC_DIMS]) {
  const EmbedStoreIndex *idx = ctx;
  uint32_t k;
  if (idx == NULL || code_hash == NULL || out == NULL) return 0;
  for (k = 0u; k < idx->count; k++) {
    if (memcmp(idx->entries[k].code_hash, code_hash, TREE_HASH_BYTES) == 0) {
      memcpy(out, idx->entries[k].comps, VEC_DIMS * sizeof out[0]);
      return 1;
    }
  }
  return 0;
}

void embed_store_attach(Machine *m, EmbedStoreIndex *idx) {
  uint32_t i;
  if (m == NULL) return;
  for (i = 0u; i < m->def_count; i++) {
    if (m->defs[i].origin == ORIGIN_PROGRAM)
      m->defs[i].value = NULL;
  }
  m->embed_lookup = idx != NULL ? embed_store_lookup : NULL;
  m->embed_ctx = idx;
}

void embed_store_free(EmbedStoreIndex *idx) {
  if (idx == NULL) return;
  free(idx->entries);
  idx->entries = NULL;
  idx->count = 0u;
  idx->cap = 0u;
}
