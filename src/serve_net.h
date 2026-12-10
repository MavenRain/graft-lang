/* The socket side of `langc serve` (S12 U1c, Q-S12-1, Q-S12-4): reads and
   writes with a deadline, the plain-HTTP client of the loopback facilitator
   routed through NetOps (src/model/http.h), and the 127.0.0.1 listener.
   No TLS, no thread, no child process, integer-only, zero R1 hazards. */
#ifndef GRAFT_SERVE_NET_H
#define GRAFT_SERVE_NET_H

#include <stddef.h>
#include <stdio.h>

#include "front/base.h"
#include "front/check.h"
#include "jsonin.h"
#include "model/http.h"
#include "serve_cfg.h"

/* Limits for `--port N` and the facilitator client. */
#define SERVE_CLIENT_DEADLINE_MS 5000
#define SERVE_FAC_DEADLINE_MS 10000
#define SERVE_FAC_REPLY_MAX_BYTES ((size_t)16384)
#define SERVE_LISTEN_BACKLOG 16

/* Non-count results of serve_fd_read. */
#define SERVE_READ_FAILED (-1L)
#define SERVE_READ_DEADLINE (-2L)

/* Runtime transport and store bindings for one `langc serve` run.
   Tests pass a scripted NetOps table as FAC_OPS and short deadlines so they
   need no bind(2) and no connect(2). */
typedef struct {
  /* NetOps table for facilitator HTTP POST via http_post_json, or NULL when
     this mode never calls a facilitator (`--stdio`). */
  const NetOps *fac_ops;
  int client_deadline_ms; /* to read one request, and then to write its response */
  int fac_deadline_ms;    /* for one facilitator call */
  FILE *log;              /* `--log FILE` open for append, or NULL */
  const char *db_path;    /* optional `--db PATH` for /v1/verify-txn, or NULL */
  CheckMode default_mode; /* CHECK_GUEST or CHECK_KIT (prefix --kit) */
} ServeIo;

/* Monotonic clock in milliseconds, or -1. */
long long serve_now_ms(void);
/* Time SPAN_MS from now, or -1. */
long long serve_deadline_ms(int span_ms);
/* Makes FD non-blocking. Returns 1, or 0. */
int serve_fd_nonblock(int fd);
/* Reads at most CAP bytes (CAP >= 1) from non-blocking FD before END_MS.
   Returns byte count (0 at EOF), SERVE_READ_FAILED or SERVE_READ_DEADLINE. */
long serve_fd_read(int fd, char *buf, size_t cap, long long end_ms);
/* Writes all LEN bytes to non-blocking FD before END_MS. Returns 1, or 0. */
int serve_fd_write(int fd, const char *buf, size_t len, long long end_ms);

/* Reads one HTTP request from FD into a malloc buffer *OUT (caller frees it):
   the head, then the body that a plain Content-Length announces. Stops early
   at EOF, at a head too long to be legal, or at END_MS (*TIMED_OUT = 1).
   Returns 1, or 0 on read failure or OOM. */
int serve_read_request(int fd, long long end_ms, char **out, size_t *out_len, int *timed_out);

/* One facilitator call (x402 v2 section 7) routed through io->fac_ops and
   http_post_json: POST {facilitator path}ENDPOINT to 127.0.0.1 with body
   {"x402Version":2,"paymentPayload":PAYLOAD,"paymentRequirements":REQS}.
   Returns 1 with the parsed JSON object in *REPLY and its body bytes in
   *BODY and *BODY_LEN (in ARENA, NUL-terminated). Returns 0 on any failure. */
int serve_fac_post(Arena *arena, const ServeConfig *cfg, const ServeIo *io, const char *endpoint,
                   const char *payload, size_t payload_len, const char *reqs, size_t reqs_len,
                   const JsonValue **reply, const char **body, size_t *body_len);

/* Handles one accepted connection: one request, one response. Defined in
   serve.c. Does not close FD. Returns 1, or 0 after an IO failure. */
int serve_connection(int fd, const ServeConfig *cfg, const ServeIo *io);

/* `langc serve --port N`: listens on 127.0.0.1:PORT only and serves one
   connection at a time until SIGINT or SIGTERM. Returns 0, or 2 after an IO
   failure recorded in DIAG. */
int serve_listen(unsigned short port, const ServeConfig *cfg, const ServeIo *io, Diag *diag);

#endif
