/* Plain-HTTP/1.1 client with fault-injected net shim ops table (S5, M7, R1).
 * Ported from errand-lang S5 U8 plain-HTTP framing and shim surface:
 * sh_getaddrinfo, sh_socket, sh_connect, sh_getsockopt, sh_poll, sh_recv,
 * sh_send, sh_close. No TLS, no signals, no env vars, strictly R1 integer-only. */
#ifndef GRAFT_MODEL_HTTP_H
#define GRAFT_MODEL_HTTP_H

#include <netdb.h>
#include <poll.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/types.h>

#include "model/model.h"

/* In-process fault-injection ops table (D1). net_ops_libc() fills real POSIX
 * wrappers; test/modeltool.c installs scripted fault and canned-response ops. */
typedef struct NetOps {
  void *ctx;
  int (*sh_getaddrinfo)(void *ctx, const char *node, const char *service,
                        const struct addrinfo *hints, struct addrinfo **res);
  void (*sh_freeaddrinfo)(void *ctx, struct addrinfo *res);
  int (*sh_socket)(void *ctx, int domain, int type, int protocol);
  int (*sh_fcntl)(void *ctx, int fd, int cmd, int arg);
  int (*sh_setsockopt)(void *ctx, int fd, int level, int optname,
                       const void *optval, socklen_t optlen);
  int (*sh_connect)(void *ctx, int fd, const struct sockaddr *addr, socklen_t addrlen);
  int (*sh_getsockopt)(void *ctx, int fd, int level, int optname,
                       void *optval, socklen_t *optlen);
  int (*sh_poll)(void *ctx, struct pollfd *fds, nfds_t nfds, int timeout);
  ssize_t (*sh_recv)(void *ctx, int fd, void *buf, size_t len, int flags);
  ssize_t (*sh_send)(void *ctx, int fd, const void *buf, size_t len, int flags);
  int (*sh_close)(void *ctx, int fd);
  /* Monotonic clock in nanoseconds. Returns 1 on success, 0 on clock failure. */
  int (*sh_clock_ns)(void *ctx, uint64_t *ns_out);
} NetOps;

typedef struct {
  const char *host;
  uint16_t port;
  const char *path;
  const unsigned char *body;
  size_t body_len;
  uint32_t timeout_ms; /* 0 uses MODEL_TIMEOUT_MS_DEFAULT */
  size_t resp_cap;     /* 0 uses MODEL_RESP_CAP_DEFAULT */
} HttpPostReq;

typedef struct {
  ModelFault fault;
  uint16_t status;
  int err_num;
  unsigned char *body;
  size_t body_len;
} HttpResponse;

/* Returns the real POSIX NetOps table (ctx = NULL). */
NetOps net_ops_libc(void);

/* Sends an HTTP/1.1 POST request with Content-Type: application/json and
 * Connection: close, reads status, headers and body up to RESP_CAP within
 * TIMEOUT_MS. Always closes the socket and frees addrinfo. */
ModelFault http_post_json(const NetOps *ops, const HttpPostReq *req,
                          HttpResponse *resp);

void http_response_free(HttpResponse *resp);

#endif
