/* Host model common types, template loader and model_hash (S5, Q-S5-1 (a), R1).
 * Strictly total, integer-only (R1). */
#ifndef GRAFT_MODEL_MODEL_H
#define GRAFT_MODEL_MODEL_H

#include <stddef.h>
#include <stdint.h>

#include "base/sha256.h"

#define MODEL_HASH_TAG "graft-lang/model-hash/v1"
#define MODEL_DEFAULT_EMBED_ID "hf.co/brandtcormorant/CodeRankEmbed-Q8_0-GGUF:Q8_0"
#define MODEL_DEFAULT_APPLY_ID "hf.co/Kortix/FastApply-1.5B-v1.0_GGUF:Q8_0"
#define MODEL_DEFAULT_EMBED_TEMPLATE "models/coderankembed.prompt"
#define MODEL_DEFAULT_APPLY_TEMPLATE "models/fastapply.prompt"
#define MODEL_DEFAULT_HOST "127.0.0.1"
#define MODEL_DEFAULT_PORT 11434u

#define MODEL_TEMPLATE_MAX_BYTES 65536u
/* Local Ollama CodeRankEmbed context is 2048 tokens; 2 special tokens leave
 * 2046 tokens, and each token covers at least 1 byte. */
#define MODEL_EMBED_INPUT_CAP 2046u
#define MODEL_RESP_CAP_DEFAULT (4u * 1024u * 1024u)
#define MODEL_TIMEOUT_MS_DEFAULT 30000u

/* Typed fault enum for all host model operations (R1 / E-4 / M7). */
typedef enum {
  MODEL_OK = 0,
  MODEL_FAULT_DNS,
  MODEL_FAULT_CONNECT,
  MODEL_FAULT_TIMEOUT,
  MODEL_FAULT_CLOSED,
  MODEL_FAULT_HTTP_STATUS,
  MODEL_FAULT_BAD_RESPONSE,
  MODEL_FAULT_OVER,
  MODEL_FAULT_BAD_JSON,
  MODEL_FAULT_BAD_DIMS,
  MODEL_FAULT_BAD_NUMBER,
  MODEL_FAULT_BAD_TAGS,
  MODEL_FAULT_IO
} ModelFault;

/* Exact raw bytes of a pinned prompt template file. */
typedef struct {
  unsigned char *bytes;
  size_t len;
} ModelTemplate;

/* Growable bounded byte buffer owned by the caller. */
typedef struct {
  unsigned char *data;
  size_t len;
  size_t cap;
  size_t limit;
} ModelBuf;

/* Short stable text for FAULT (for diagnostics and JSON fault lines). */
const char *model_fault_text(ModelFault fault);

/* Loads a prompt template file up to MODEL_TEMPLATE_MAX_BYTES.
 * On non-OK return, OUT is zeroed. */
ModelFault model_template_load(const char *path, ModelTemplate *out);
void model_template_free(ModelTemplate *tpl);

/* Computes OUT = SHA-256("graft-lang/model-hash/v1\0" || model_id || 0x00 || tpl). */
void model_hash_compute(unsigned char out[SHA256_DIGEST],
                        const char *model_id,
                        const unsigned char *tpl_bytes, size_t tpl_len);

/* Parses "[http://]HOST[:PORT]" into HOST_OUT and PORT_OUT (default 11434).
 * Refuses non-http schemes, empty host, bad port or control bytes. */
ModelFault model_parse_endpoint(const char *endpoint,
                                char *host_out, size_t host_cap,
                                uint16_t *port_out);

/* Returns the largest prefix length <= MAX_BYTES of S[0..LEN) that does not
 * split a multi-byte UTF-8 sequence. */
size_t model_utf8_cap(const char *s, size_t len, size_t max_bytes);

/* Bounded byte buffer helpers. */
void model_buf_init(ModelBuf *b, size_t limit);
void model_buf_free(ModelBuf *b);
ModelFault model_buf_append(ModelBuf *b, const void *src, size_t n);
ModelFault model_buf_append_byte(ModelBuf *b, unsigned char c);
ModelFault model_buf_append_cstr(ModelBuf *b, const char *s);
ModelFault model_buf_append_json_str(ModelBuf *b, const char *s, size_t len);

/* Substitutes SLOT1->VAL1 (and optional SLOT2->VAL2 if SLOT2 != NULL) in TPL
 * into OUT. Refuses with MODEL_FAULT_IO if a required slot is missing. */
ModelFault model_template_render(const ModelTemplate *tpl,
                                 const char *slot1, const char *val1, size_t len1,
                                 const char *slot2, const char *val2, size_t len2,
                                 ModelBuf *out);

#endif
