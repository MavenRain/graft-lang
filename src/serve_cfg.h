/* JSON config reader for `langc serve --config FILE` (S12 U1c, Q-S12-1, Q-S12-2).
   Reads one bounded JSON object with a fixed 6-key set. Any missing, extra or
   malformed key, or any non-loopback facilitatorUrl, fails closed (exit 2). */
#ifndef GRAFT_SERVE_CFG_H
#define GRAFT_SERVE_CFG_H

#include <stddef.h>

#include "front/base.h"
#include "jsonin.h"

#define SERVE_CONFIG_MAX_BYTES ((size_t)65536)
#define SERVE_PAID_ROUTES 3

typedef struct {
  const char *network;                   /* CAIP-2 network id, e.g. "eip155:84532" */
  const char *asset;                     /* token address/id, e.g. 0x... on eip155 */
  const char *pay_to;                    /* payee address, e.g. 0x... on eip155 */
  const char *prices[SERVE_PAID_ROUTES]; /* atomic units: verify-txn, check-laws, replay-apply */
  int has_facilitator;                   /* 1 when facilitatorUrl is present */
  const char *facilitator_url;           /* validated loopback http:// URL, or NULL */
  const char *facilitator_host;          /* "127.0.0.1" or "localhost", or NULL */
  unsigned short facilitator_port;       /* 1..65535 when has_facilitator, else 0 */
  const char *facilitator_path;          /* path prefix without trailing '/', or NULL */
  const JsonValue *extra;                /* optional JSON object in ARENA, or NULL */
} ServeConfig;

/* Loads and validates the JSON config file at PATH into CFG using ARENA.
   Returns 1 on success, or 0 after recording a USAGE, IO, IO_SIZE or OOM diagnostic. */
int serve_config_load(Arena *arena, const char *path, ServeConfig *cfg, Diag *diag);

/* Validates JSON config text TEXT[0..LEN) into CFG using ARENA.
   Returns 1 on success, or 0 after recording a USAGE or OOM diagnostic. */
int serve_config_parse(Arena *arena, const char *text, size_t len, ServeConfig *cfg, Diag *diag);

/* Returns the configured price string for paid route PATH ("/v1/verify-txn",
   "/v1/check-laws" or "/v1/replay-apply"), or NULL for any other path. */
const char *serve_config_price(const ServeConfig *cfg, const char *path);

#endif
