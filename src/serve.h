/* The HTTP/1.1 + x402 v2 front end of `langc serve` (S12 U1c, Q-S12-1 to
   Q-S12-4). One request, one response, then the connection closes.
   Pure C99, integer-only, zero R1 hazards, outside CHECKER_FILES. */
#ifndef GRAFT_SERVE_H
#define GRAFT_SERVE_H

#include <stddef.h>
#include <stdio.h>

#include "db/txn.h"
#include "front/base.h"
#include "front/front.h"
#include "serve_cfg.h"
#include "serve_net.h"

/* Request framing limits. Line lengths exclude the trailing CR LF. */
#define SERVE_REQUEST_LINE_MAX_BYTES ((size_t)2048)
#define SERVE_HEADER_MAX_BYTES ((size_t)8192)
#define SERVE_HEADERS_MAX ((size_t)32)
/* Body cap matches TXN_MAX_BYTES (4 MiB) for raw /v1/verify-txn docs;
   /v1/check-laws and /v1/replay-apply cap source at SERVE_SOURCE_MAX_BYTES. */
#define SERVE_BODY_MAX_BYTES TXN_MAX_BYTES
#define SERVE_SOURCE_MAX_BYTES SOURCE_MAX_BYTES
#define SERVE_REPLAY_CALLS_MAX ((size_t)256)
/* x402 v2 PaymentRequirements.maxTimeoutSeconds offered on paid routes. */
#define SERVE_MAX_TIMEOUT_SECONDS 60u

/* Checks that every configured offer fits in a compact PAYMENT-SIGNATURE
   header with an empty payload object. Returns 0 and records a diagnostic
   if encoding fails or the header would be too long. */
int serve_check_offers(const ServeConfig *cfg, Diag *diag);

/* Checks a complete buffered request head. Sets *BODY_LEN to the body length
   to read, or 0 if the head is refused. Returns 1 on success. */
int serve_request_body_length(const char *bytes, size_t len, size_t *body_len);

/* `langc [--db PATH] serve --stdio --config FILE [--log FILE]`: reads one
   HTTP/1.1 or HTTP/1.0 request on IN and writes one response on OUT using CFG.
   A refused request yields a 4xx or 5xx HTTP response and is not a command
   error. Opens no socket and never calls a facilitator. Returns 0, or 2 on IO
   or config failure recorded in DIAG. */
int serve_stdio(FILE *in, FILE *out, const ServeConfig *cfg, const ServeIo *io, Diag *diag);

#endif
