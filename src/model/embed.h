/* CodeRankEmbed Q8_0 Ollama HTTP adapter and integer L2 quantizer (S5, M1, M3, R1).
 * Strictly total, integer-only (R1). */
#ifndef GRAFT_MODEL_EMBED_H
#define GRAFT_MODEL_EMBED_H

#include <stddef.h>
#include <stdint.h>

#include "model/http.h"
#include "model/model.h"

#define EMBED_DIMS 768u
#define EMBED_VEC_BYTES 1536u

typedef struct {
  const char *host;
  uint16_t port;
  const char *model_id;
  const ModelTemplate *tpl; /* coderankembed.prompt (required for query) */
  uint32_t timeout_ms;      /* 0 -> MODEL_TIMEOUT_MS_DEFAULT */
  size_t resp_cap;          /* 0 -> MODEL_RESP_CAP_DEFAULT */
} EmbedConfig;

typedef struct {
  ModelFault fault;
  uint16_t http_status;
  int err_num;
  int16_t comps[EMBED_DIMS];
  unsigned char blob[EMBED_VEC_BYTES];
} EmbedResult;

/* Packs 768 signed int16 lanes into 1536 little-endian bytes (matching val_vec
 * in eval.c: low 16 bits of word 0 = lane 0). */
void embed_vec_pack(const int16_t comps[EMBED_DIMS], unsigned char blob[EMBED_VEC_BYTES]);

/* Inverse of embed_vec_pack. */
void embed_vec_unpack(const unsigned char blob[EMBED_VEC_BYTES], int16_t comps[EMBED_DIMS]);

/* L2-normalizes 768 signed fixed-point values into int16 lanes in [-32767, 32767]
 * using exact integer arithmetic only. */
void embed_l2_quantize(const int64_t raw[EMBED_DIMS], int16_t out[EMBED_DIMS]);

/* Parses an Ollama /api/embed (or /api/embeddings) JSON response body without
 * floating point, checks count == 768, L2-normalizes and packs into COMPS/BLOB. */
ModelFault embed_parse_response(const unsigned char *json, size_t len,
                                int16_t comps[EMBED_DIMS],
                                unsigned char blob[EMBED_VEC_BYTES]);

/* Embeds a code document (no query prefix, capped at MODEL_EMBED_INPUT_CAP
 * bytes on a UTF-8 boundary) via POST /api/embed. */
ModelFault model_embed_doc(const NetOps *ops, const EmbedConfig *cfg,
                           const char *text, size_t len, EmbedResult *out);

/* Embeds a search query using CFG->tpl ({{query}} slot, rendered prompt capped
 * at MODEL_EMBED_INPUT_CAP bytes on a UTF-8 boundary) via POST /api/embed. */
ModelFault model_embed_query(const NetOps *ops, const EmbedConfig *cfg,
                             const char *query, size_t len, EmbedResult *out);

#endif
