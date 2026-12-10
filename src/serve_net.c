/* The socket side of `langc serve` (S12 U1c). See serve_net.h.
   Pure C99 + POSIX sockets, integer-only, zero R1 hazards. */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include "serve_net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "fmt.h"
#include "serve.h"

/* Longest legal head: request line + 32 header lines with CRLF + empty line. */
#define REQUEST_HEAD_MAX_BYTES \
  (SERVE_REQUEST_LINE_MAX_BYTES + 2u + SERVE_HEADERS_MAX * (SERVE_HEADER_MAX_BYTES + 2u) + 2u)
#define LISTEN_POLL_MS 500
/* 127.0.0.1 in host byte order. */
#define LOOPBACK_IPV4 ((in_addr_t)0x7f000001UL)

long long serve_now_ms(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return -1;
  return (long long)ts.tv_sec * 1000 + (long long)(ts.tv_nsec / 1000000L);
}

long long serve_deadline_ms(int span_ms) {
  long long now = serve_now_ms();
  return now < 0 ? -1 : now + span_ms;
}

int serve_fd_nonblock(int fd) {
  int flags = fcntl(fd, F_GETFL, 0);
  return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

/* 1: FD is ready for EVENTS; 0: END_MS is reached; -1: clock or poll error. */
static int wait_fd(int fd, short events, long long end_ms) {
  for (;;) {
    struct pollfd p;
    long long now = serve_now_ms();
    long long left = end_ms - now;
    int rc;
    if (now < 0 || end_ms < 0) return -1;
    if (left <= 0) return 0;
    p.fd = fd;
    p.events = events;
    p.revents = 0;
    rc = poll(&p, 1, (int)(left > 1000 ? 1000 : left));
    if (rc > 0) return 1;
    if (rc < 0 && errno != EINTR) return -1;
  }
}

long serve_fd_read(int fd, char *buf, size_t cap, long long end_ms) {
  for (;;) {
    ssize_t n;
    int ready = wait_fd(fd, POLLIN, end_ms);
    if (ready == 0) return SERVE_READ_DEADLINE;
    if (ready < 0) return SERVE_READ_FAILED;
    n = read(fd, buf, cap);
    if (n >= 0) return (long)n;
    if (errno != EAGAIN && errno != EINTR) return SERVE_READ_FAILED;
  }
}

int serve_fd_write(int fd, const char *buf, size_t len, long long end_ms) {
  size_t off = 0u;
  while (off < len) {
    ssize_t n;
    if (wait_fd(fd, POLLOUT, end_ms) <= 0) return 0;
    n = write(fd, buf + off, len - off);
    if (n < 0 && errno != EAGAIN && errno != EINTR) return 0;
    if (n > 0) off += (size_t)n;
  }
  return 1;
}

/* Offset after the first empty line of BUF[0..LEN), or 0. */
static size_t head_end(const char *buf, size_t len, size_t from) {
  size_t i = from > 2u ? from - 2u : 0u;
  for (; i < len; i++) {
    if (buf[i] != '\n') continue;
    if (i + 1u < len && buf[i + 1u] == '\n') return i + 2u;
    if (i + 2u < len && buf[i + 1u] == '\r' && buf[i + 2u] == '\n') return i + 3u;
  }
  return 0u;
}

int serve_read_request(int fd, long long end_ms, char **out, size_t *out_len, int *timed_out) {
  size_t cap = 8192u;
  size_t len = 0u;
  size_t seen = 0u;
  size_t head = 0u;
  size_t want = 0u;
  char *buf = malloc(cap);
  *out = NULL;
  *out_len = 0u;
  *timed_out = 0;
  if (buf == NULL) return 0;
  for (;;) {
    long n;
    if (head == 0u) {
      size_t body_len = 0u;
      head = head_end(buf, len, seen);
      seen = len;
      if (head != 0u && !serve_request_body_length(buf, head, &body_len)) {
        free(buf);
        return 0;
      }
      want = head + body_len;
    }
    if (head != 0u && len >= want) break;
    if (head == 0u && len > REQUEST_HEAD_MAX_BYTES) break;
    if (len == cap) {
      size_t next_cap = cap * 2u;
      char *grown;
      if (head != 0u && next_cap > want) next_cap = want;
      if (next_cap <= cap) next_cap = cap + 8192u;
      grown = realloc(buf, next_cap);
      if (grown == NULL) {
        free(buf);
        return 0;
      }
      buf = grown;
      cap = next_cap;
    }
    n = serve_fd_read(fd, buf + len, cap - len, end_ms);
    if (n == SERVE_READ_FAILED) {
      free(buf);
      return 0;
    }
    if (n == SERVE_READ_DEADLINE) *timed_out = 1;
    if (n <= 0) break;
    len += (size_t)n;
  }
  *out = buf;
  *out_len = len;
  return 1;
}

int serve_fac_post(Arena *arena, const ServeConfig *cfg, const ServeIo *io, const char *endpoint,
                   const char *payload, size_t payload_len, const char *reqs, size_t reqs_len,
                   const JsonValue **reply, const char **body, size_t *body_len) {
  static const char FAC_BODY_HEAD[] = "{\"x402Version\":2,\"paymentPayload\":";
  static const char FAC_BODY_MID[] = ",\"paymentRequirements\":";
  char path_buf[320];
  int path_len;
  FmtBuf fb;
  HttpPostReq req;
  HttpResponse resp;
  ModelFault mf;
  char *copy;
  const JsonValue *val = NULL;
  *reply = NULL;
  *body = NULL;
  *body_len = 0u;
  if (arena == NULL || cfg == NULL || io == NULL || io->fac_ops == NULL || !cfg->has_facilitator ||
      endpoint == NULL) {
    return 0;
  }
  path_len = snprintf(path_buf, sizeof path_buf, "%s%s",
                      cfg->facilitator_path != NULL ? cfg->facilitator_path : "", endpoint);
  if (path_len <= 0 || (size_t)path_len >= sizeof path_buf || path_buf[0] != '/') return 0;

  fmt_buf_init(&fb, arena);
  fmt_buf_puts(&fb, FAC_BODY_HEAD);
  fmt_buf_put(&fb, payload, payload_len);
  fmt_buf_puts(&fb, FAC_BODY_MID);
  fmt_buf_put(&fb, reqs, reqs_len);
  fmt_buf_puts(&fb, "}");
  if (fb.failed || fb.data == NULL) return 0;

  memset(&req, 0, sizeof req);
  req.host = "127.0.0.1";
  req.port = cfg->facilitator_port;
  req.path = path_buf;
  req.body = (const unsigned char *)fb.data;
  req.body_len = fb.len;
  req.timeout_ms = io->fac_deadline_ms > 0 ? (uint32_t)io->fac_deadline_ms
                                           : (uint32_t)SERVE_FAC_DEADLINE_MS;
  req.resp_cap = SERVE_FAC_REPLY_MAX_BYTES;

  memset(&resp, 0, sizeof resp);
  mf = http_post_json(io->fac_ops, &req, &resp);
  if (mf != MODEL_OK || resp.status != 200u || resp.body == NULL ||
      resp.body_len > SERVE_FAC_REPLY_MAX_BYTES) {
    http_response_free(&resp);
    return 0;
  }
  {
    size_t blen = resp.body_len;
    copy = arena_strndup(arena, (const char *)resp.body, blen);
    http_response_free(&resp);
    if (copy == NULL) return 0;
    if (jsonin_parse(arena, copy, blen, &val) != JSONIN_OK || val == NULL ||
        val->kind != JSON_OBJECT) {
      return 0;
    }
    *reply = val;
    *body = copy;
    *body_len = blen;
  }
  return 1;
}

static volatile sig_atomic_t stop_flag;

static void on_stop(int sig) {
  (void)sig;
  stop_flag = 1;
}

/* SIGINT and SIGTERM stop the listener; a closed peer gives EPIPE, not SIGPIPE. */
static int set_signals(void) {
  struct sigaction stop;
  struct sigaction ignore;
  memset(&stop, 0, sizeof stop);
  memset(&ignore, 0, sizeof ignore);
  stop.sa_handler = on_stop;
  ignore.sa_handler = SIG_IGN;
  (void)sigemptyset(&stop.sa_mask);
  (void)sigemptyset(&ignore.sa_mask);
  return sigaction(SIGINT, &stop, NULL) == 0 && sigaction(SIGTERM, &stop, NULL) == 0 &&
         sigaction(SIGPIPE, &ignore, NULL) == 0;
}

static int listen_fail(int ls, Diag *diag, const char *what) {
  if (ls >= 0) close(ls);
  return diag_fail(diag, "IO", NULL, "%s", what) + 2;
}

int serve_listen(unsigned short port, const ServeConfig *cfg, const ServeIo *io, Diag *diag) {
  struct sockaddr_in addr;
  int one = 1;
  int ls = socket(AF_INET, SOCK_STREAM, 0);
  stop_flag = 0;
  if (ls < 0 || !set_signals()) return listen_fail(ls, diag, "cannot open the listen socket");
  (void)setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  memset(&addr, 0, sizeof addr);
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(LOOPBACK_IPV4);
  if (bind(ls, (const struct sockaddr *)&addr, sizeof addr) != 0 ||
      listen(ls, SERVE_LISTEN_BACKLOG) != 0 || !serve_fd_nonblock(ls)) {
    return listen_fail(ls, diag, "cannot listen on the 127.0.0.1 port");
  }
  while (!stop_flag) {
    int ready = wait_fd(ls, POLLIN, serve_deadline_ms(LISTEN_POLL_MS));
    int fd;
    if (ready < 0) return listen_fail(ls, diag, "cannot wait for a connection");
    if (ready == 0) continue;
    fd = accept(ls, NULL, NULL);
    if (fd < 0 && errno != EINTR && errno != ECONNABORTED && errno != EAGAIN) {
      return listen_fail(ls, diag, "cannot accept a connection");
    }
    if (fd < 0) continue;
    (void)serve_connection(fd, cfg, io);
    close(fd);
  }
  close(ls);
  return 0;
}
