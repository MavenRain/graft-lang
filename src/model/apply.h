/* FastApply-1.5B-v1.0 Q8_0 Ollama HTTP adapter with L2 boundary check and
 * deterministic splice fallback (S5, M2, L2, R1).
 * Strictly total, integer-only (R1). */
#ifndef GRAFT_MODEL_APPLY_H
#define GRAFT_MODEL_APPLY_H

#include <stddef.h>
#include <stdint.h>

#include "model/http.h"
#include "model/model.h"

typedef enum {
  APPLY_SRC_MODEL,
  APPLY_SRC_SPLICE
} ApplySource;

typedef enum {
  APPLY_CHECK_OK = 0,
  APPLY_CHECK_TRANSPORT,
  APPLY_CHECK_OFF_PHI,
  APPLY_CHECK_ON_PHI
} ApplyCheck;

typedef struct {
  const char *host;
  uint16_t port;
  const char *model_id;
  const ModelTemplate *tpl; /* fastapply.prompt */
  uint32_t timeout_ms;      /* 0 -> MODEL_TIMEOUT_MS_DEFAULT */
  size_t resp_cap;          /* 0 -> MODEL_RESP_CAP_DEFAULT */
} ApplyConfig;

typedef struct {
  const char *orig;
  size_t orig_len;
  size_t phi_off;   /* start byte offset of edit region phi inside orig */
  size_t phi_len;   /* byte length of edit region phi inside orig */
  const char *snippet;
  size_t snippet_len;
} ApplyInput;

typedef struct {
  ApplySource source;
  ApplyCheck check;
  ModelFault fault;
  uint16_t http_status;
  int err_num;
  char *code;
  size_t code_len;
} ApplyResult;

const char *apply_source_text(ApplySource src);
const char *apply_check_text(ApplyCheck chk);

/* Parses an Ollama /api/generate JSON body and decodes the "response" string
 * (including \uXXXX escapes such as \u003c/\u003e) into OUT_BUF. */
ModelFault apply_parse_response_json(const unsigned char *json, size_t len,
                                     ModelBuf *out_buf);

/* Extracts the exact slice between the first "<updated-code>" and the next
 * "</updated-code>" in RESP[0..LEN). Returns MODEL_FAULT_BAD_TAGS if missing. */
ModelFault apply_extract_tags(const char *resp, size_t len,
                              const char **slice_out, size_t *slice_len_out);

/* Checks both L2 boundary equations of CAND against IN:
 *   off phi: prefix and suffix of CAND equal ORIG outside [phi_off, phi_off+phi_len)
 *   on  phi: middle slice of CAND equals IN->snippet.
 * Returns APPLY_CHECK_OK, APPLY_CHECK_OFF_PHI or APPLY_CHECK_ON_PHI. */
ApplyCheck apply_check_l2(const ApplyInput *in, const char *cand, size_t cand_len);

/* Deterministic splice fallback with no network call (S6, M2, L2).
 * Builds prefix + snippet + suffix, verifies both L2 boundary equations via
 * apply_check_l2, sets source = APPLY_SRC_SPLICE and fault = MODEL_OK.
 * Returns 1 when OUT->code is populated, 0 on invalid arguments or OOM. */
int apply_splice(const ApplyInput *in, ApplyResult *out);

/* Calls FastApply-1.5B via POST /api/generate with fastapply.prompt, checks
 * tags and both L2 boundary equations, and falls back to the deterministic
 * splice on any transport fault, bad JSON, missing tags or L2 violation.
 * Returns 1 when OUT->code is populated (always, unless allocation fails). */
int model_apply(const NetOps *ops, const ApplyConfig *cfg,
                const ApplyInput *in, ApplyResult *out);

void apply_result_free(ApplyResult *res);

#endif
