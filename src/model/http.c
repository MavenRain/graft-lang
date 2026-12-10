/* Plain-HTTP/1.1 client with fault-injected net shims (S5, M7, R1). */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include "model/http.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define HTTP_READ_BUF 8192u
#define HTTP_HEAD_CAP 65536u
#define HTTP_TRAILER_CAP 65536u
#define HTTP_CHUNK_LINE_CAP 8192u
#define HTTP_MAX_INTERIM 4u
#define HTTP_MAX_ADDRS 64u
#define HTTP_MAX_POLL_ITERS 4096u
#define HTTP_MAX_IO_ITERS 262144u
#define HTTP_MAX_CHUNKS 65536u
#define HTTP_MAX_HEADERS 512u
#define HTTP_MAX_EINTR 64u

/* ---- real libc NetOps ---- */

static int libc_getaddrinfo(void *ctx, const char *node, const char *service,
                            const struct addrinfo *hints, struct addrinfo **res) {
  (void)ctx;
  return getaddrinfo(node, service, hints, res);
}

static void libc_freeaddrinfo(void *ctx, struct addrinfo *res) {
  (void)ctx;
  if (res != NULL) freeaddrinfo(res);
}

static int libc_socket(void *ctx, int domain, int type, int protocol) {
  (void)ctx;
  return socket(domain, type, protocol);
}

static int libc_fcntl(void *ctx, int fd, int cmd, int arg) {
  (void)ctx;
  return fcntl(fd, cmd, arg);
}

static int libc_setsockopt(void *ctx, int fd, int level, int optname,
                           const void *optval, socklen_t optlen) {
  (void)ctx;
  return setsockopt(fd, level, optname, optval, optlen);
}

static int libc_connect(void *ctx, int fd, const struct sockaddr *addr, socklen_t addrlen) {
  (void)ctx;
  return connect(fd, addr, addrlen);
}

static int libc_getsockopt(void *ctx, int fd, int level, int optname,
                           void *optval, socklen_t *optlen) {
  (void)ctx;
  return getsockopt(fd, level, optname, optval, optlen);
}

static int libc_poll(void *ctx, struct pollfd *fds, nfds_t nfds, int timeout) {
  (void)ctx;
  return poll(fds, nfds, timeout);
}

static ssize_t libc_recv(void *ctx, int fd, void *buf, size_t len, int flags) {
  (void)ctx;
  return recv(fd, buf, len, flags);
}

static ssize_t libc_send(void *ctx, int fd, const void *buf, size_t len, int flags) {
  (void)ctx;
  return send(fd, buf, len, flags);
}

static int libc_close(void *ctx, int fd) {
  (void)ctx;
  return close(fd);
}

static int libc_clock_ns(void *ctx, uint64_t *ns_out) {
  struct timespec ts;
  (void)ctx;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
  if (ts.tv_sec < 0 || ts.tv_nsec < 0) return 0;
  *ns_out = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
  return 1;
}

NetOps net_ops_libc(void) {
  NetOps ops;
  ops.ctx = NULL;
  ops.sh_getaddrinfo = libc_getaddrinfo;
  ops.sh_freeaddrinfo = libc_freeaddrinfo;
  ops.sh_socket = libc_socket;
  ops.sh_fcntl = libc_fcntl;
  ops.sh_setsockopt = libc_setsockopt;
  ops.sh_connect = libc_connect;
  ops.sh_getsockopt = libc_getsockopt;
  ops.sh_poll = libc_poll;
  ops.sh_recv = libc_recv;
  ops.sh_send = libc_send;
  ops.sh_close = libc_close;
  ops.sh_clock_ns = libc_clock_ns;
  return ops;
}

void http_response_free(HttpResponse *resp) {
  if (resp == NULL) return;
  free(resp->body);
  resp->body = NULL;
  resp->body_len = 0u;
}

/* ---- error classification and deadlines ---- */

static int errno_or_eio(void) {
  int e = errno;
  return e != 0 ? e : EIO;
}

static int is_connect_err(int e) {
  if (e == ECONNREFUSED || e == EHOSTUNREACH || e == ENETUNREACH
      || e == ENETDOWN || e == EADDRNOTAVAIL)
    return 1;
#ifdef EHOSTDOWN
  if (e == EHOSTDOWN) return 1;
#endif
  return 0;
}

static int is_closed_err(int e) {
  return e == ECONNRESET || e == EPIPE || e == ENOTCONN;
}

static ModelFault map_io_errno(int e, int *err_out) {
  if (err_out != NULL) *err_out = e;
  if (e == ETIMEDOUT) return MODEL_FAULT_TIMEOUT;
  if (is_closed_err(e)) return MODEL_FAULT_CLOSED;
  if (is_connect_err(e)) return MODEL_FAULT_CONNECT;
  return MODEL_FAULT_IO;
}

static int poll_timeout_ms(uint64_t now_ns, uint64_t deadline_ns) {
  uint64_t rem_ns;
  uint64_t rem_ms;
  if (now_ns >= deadline_ns) return 0;
  rem_ns = deadline_ns - now_ns;
  rem_ms = rem_ns / 1000000ULL + (rem_ns % 1000000ULL != 0u ? 1u : 0u);
  if (rem_ms == 0u) rem_ms = 1u;
  if (rem_ms > (uint64_t)INT_MAX) rem_ms = (uint64_t)INT_MAX;
  return (int)rem_ms;
}

static ModelFault check_deadline(const NetOps *ops, uint64_t deadline_ns,
                                 uint64_t *now_out) {
  uint64_t now_ns = 0u;
  if (!ops->sh_clock_ns(ops->ctx, &now_ns)) return MODEL_FAULT_IO;
  if (now_out != NULL) *now_out = now_ns;
  if (now_ns >= deadline_ns) return MODEL_FAULT_TIMEOUT;
  return MODEL_OK;
}

static ModelFault http_poll_fd(const NetOps *ops, int fd, short events,
                               uint64_t deadline_ns, short *revents_out,
                               int *err_out) {
  uint32_t iter;
  uint32_t eintr_count = 0u;
  for (iter = 0u; iter < HTTP_MAX_POLL_ITERS; iter++) {
    struct pollfd pfd;
    uint64_t now_ns = 0u;
    int timeout_ms;
    int pr;
    ModelFault st = check_deadline(ops, deadline_ns, &now_ns);
    if (st != MODEL_OK) return st;
    timeout_ms = poll_timeout_ms(now_ns, deadline_ns);
    pfd.fd = fd;
    pfd.events = events;
    pfd.revents = 0;
    errno = 0;
    pr = ops->sh_poll(ops->ctx, &pfd, 1u, timeout_ms);
    if (pr < 0) {
      int e = errno_or_eio();
      if (e == EINTR) {
        if (++eintr_count >= HTTP_MAX_EINTR) return MODEL_FAULT_TIMEOUT;
        continue;
      }
      return map_io_errno(e, err_out);
    }
    if (pr > 0 && pfd.revents != 0) {
      if ((pfd.revents & POLLNVAL) != 0) {
        if (err_out != NULL) *err_out = EBADF;
        return MODEL_FAULT_IO;
      }
      if (revents_out != NULL) *revents_out = pfd.revents;
      return MODEL_OK;
    }
    st = check_deadline(ops, deadline_ns, &now_ns);
    if (st != MODEL_OK) return st;
  }
  return MODEL_FAULT_TIMEOUT;
}

/* ---- non-blocking TCP connect ---- */

static ModelFault http_connect(const NetOps *ops, const char *host, uint16_t port,
                               uint64_t deadline_ns, int *sock_out, int *err_out) {
  struct addrinfo hints;
  struct addrinfo *ai_list = NULL;
  struct addrinfo *ai;
  char port_buf[16];
  int gai;
  int sock_fd = -1;
  int last_err = 0;
  ModelFault st;
  uint32_t addr_idx = 0u;

  *sock_out = -1;
  st = check_deadline(ops, deadline_ns, NULL);
  if (st != MODEL_OK) return st;

  memset(&hints, 0, sizeof hints);
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_protocol = IPPROTO_TCP;
  snprintf(port_buf, sizeof port_buf, "%u", (unsigned)port);

  errno = 0;
  gai = ops->sh_getaddrinfo(ops->ctx, host, port_buf, &hints, &ai_list);
  st = check_deadline(ops, deadline_ns, NULL);
  if (st != MODEL_OK) {
    if (gai == 0 && ai_list != NULL) ops->sh_freeaddrinfo(ops->ctx, ai_list);
    return st;
  }
  if (gai != 0 || ai_list == NULL) {
    if (gai == 0 && ai_list != NULL) ops->sh_freeaddrinfo(ops->ctx, ai_list);
    if (err_out != NULL) *err_out = gai;
    return MODEL_FAULT_DNS;
  }

  st = MODEL_OK;
  for (ai = ai_list; ai != NULL && addr_idx < HTTP_MAX_ADDRS; ai = ai->ai_next, addr_idx++) {
    int s;
    int fl;
    int cr;
    int err = 0;

    st = check_deadline(ops, deadline_ns, NULL);
    if (st != MODEL_OK) break;

    errno = 0;
    s = ops->sh_socket(ops->ctx, ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (s < 0) {
      int e = errno_or_eio();
      if (e == EAFNOSUPPORT || e == EPROTONOSUPPORT) {
        last_err = e;
        continue;
      }
      st = map_io_errno(e, err_out);
      break;
    }

#ifdef SO_NOSIGPIPE
    {
      int one = 1;
      errno = 0;
      if (ops->sh_setsockopt(ops->ctx, s, SOL_SOCKET, SO_NOSIGPIPE, &one, (socklen_t)sizeof one) < 0) {
        int e = errno_or_eio();
        (void)ops->sh_close(ops->ctx, s);
        st = map_io_errno(e, err_out);
        break;
      }
    }
#endif

    errno = 0;
    fl = ops->sh_fcntl(ops->ctx, s, F_GETFD, 0);
    if (fl < 0 || ops->sh_fcntl(ops->ctx, s, F_SETFD, fl | FD_CLOEXEC) < 0) {
      int e = errno_or_eio();
      (void)ops->sh_close(ops->ctx, s);
      st = map_io_errno(e, err_out);
      break;
    }
    errno = 0;
    fl = ops->sh_fcntl(ops->ctx, s, F_GETFL, 0);
    if (fl < 0 || ops->sh_fcntl(ops->ctx, s, F_SETFL, fl | O_NONBLOCK) < 0) {
      int e = errno_or_eio();
      (void)ops->sh_close(ops->ctx, s);
      st = map_io_errno(e, err_out);
      break;
    }

    errno = 0;
    cr = ops->sh_connect(ops->ctx, s, ai->ai_addr, ai->ai_addrlen);
    if (cr == 0) {
      sock_fd = s;
      break;
    }
    err = errno_or_eio();
    if (err == EINPROGRESS || err == EINTR) {
      short revents = 0;
      int so_err = 0;
      socklen_t so_len = (socklen_t)sizeof so_err;
      st = http_poll_fd(ops, s, POLLOUT, deadline_ns, &revents, err_out);
      if (st != MODEL_OK) {
        (void)ops->sh_close(ops->ctx, s);
        break;
      }
      errno = 0;
      if (ops->sh_getsockopt(ops->ctx, s, SOL_SOCKET, SO_ERROR, &so_err, &so_len) < 0) {
        int e = errno_or_eio();
        (void)ops->sh_close(ops->ctx, s);
        st = map_io_errno(e, err_out);
        break;
      }
      if (so_err == 0) {
        sock_fd = s;
        break;
      }
      err = so_err;
    }

    (void)ops->sh_close(ops->ctx, s);
    if (is_connect_err(err) || err == ETIMEDOUT) {
      last_err = err;
      continue;
    }
    st = map_io_errno(err, err_out);
    break;
  }

  ops->sh_freeaddrinfo(ops->ctx, ai_list);
  if (sock_fd >= 0) {
    *sock_out = sock_fd;
    return MODEL_OK;
  }
  if (st != MODEL_OK) return st;
  if (last_err != 0) return map_io_errno(last_err, err_out);
  return MODEL_FAULT_CONNECT;
}

/* ---- send and buffered reader ---- */

static int send_flags(void) {
#if !defined(SO_NOSIGPIPE) && defined(MSG_NOSIGNAL)
  return MSG_NOSIGNAL;
#else
  return 0;
#endif
}

static ModelFault http_send_all(const NetOps *ops, int fd,
                                const unsigned char *data, size_t len,
                                uint64_t deadline_ns, int *err_out) {
  size_t off = 0u;
  uint32_t iter;
  uint32_t eintr_count = 0u;
  int flags = send_flags();
  for (iter = 0u; off < len && iter < HTTP_MAX_IO_ITERS; iter++) {
    ssize_t n;
    ModelFault st = check_deadline(ops, deadline_ns, NULL);
    if (st != MODEL_OK) return st;
    errno = 0;
    n = ops->sh_send(ops->ctx, fd, data + off, len - off, flags);
    if (n > 0) {
      off += (size_t)n;
      continue;
    }
    if (n == 0) return MODEL_FAULT_CLOSED;
    {
      int e = errno_or_eio();
      if (e == EINTR) {
        if (++eintr_count >= HTTP_MAX_EINTR) return MODEL_FAULT_TIMEOUT;
        continue;
      }
      if (e == EAGAIN || e == EWOULDBLOCK) {
        st = http_poll_fd(ops, fd, POLLOUT, deadline_ns, NULL, err_out);
        if (st != MODEL_OK) return st;
        continue;
      }
      return map_io_errno(e, err_out);
    }
  }
  return off == len ? MODEL_OK : MODEL_FAULT_TIMEOUT;
}

typedef struct {
  const NetOps *ops;
  int fd;
  uint64_t deadline_ns;
  int *err_out;
  unsigned char buf[HTTP_READ_BUF];
  size_t pos;
  size_t len;
  uint32_t io_iters;
  ModelFault fault;
} HttpReader;

/* Returns >0 bytes refilled, 0 on EOF, -1 on fault (rd->fault set). */
static ssize_t reader_refill(HttpReader *rd) {
  uint32_t eintr_count = 0u;
  while (rd->io_iters < HTTP_MAX_IO_ITERS) {
    ssize_t n;
    ModelFault st = check_deadline(rd->ops, rd->deadline_ns, NULL);
    if (st != MODEL_OK) {
      rd->fault = st;
      return -1;
    }
    rd->io_iters++;
    errno = 0;
    n = rd->ops->sh_recv(rd->ops->ctx, rd->fd, rd->buf, sizeof rd->buf, 0);
    if (n > 0) {
      rd->pos = 0u;
      rd->len = (size_t)n;
      return n;
    }
    if (n == 0) return 0;
    {
      int e = errno_or_eio();
      if (e == EINTR) {
        if (++eintr_count >= HTTP_MAX_EINTR) {
          rd->fault = MODEL_FAULT_TIMEOUT;
          return -1;
        }
        continue;
      }
      if (e == EAGAIN || e == EWOULDBLOCK) {
        st = http_poll_fd(rd->ops, rd->fd, POLLIN, rd->deadline_ns, NULL, rd->err_out);
        if (st != MODEL_OK) {
          rd->fault = st;
          return -1;
        }
        continue;
      }
      rd->fault = map_io_errno(e, rd->err_out);
      return -1;
    }
  }
  rd->fault = MODEL_FAULT_TIMEOUT;
  return -1;
}

/* Returns 1 on byte, 0 on EOF, -1 on fault. */
static int reader_get_byte(HttpReader *rd, unsigned char *out) {
  if (rd->pos == rd->len) {
    ssize_t r = reader_refill(rd);
    if (r <= 0) return (int)r;
  }
  *out = rd->buf[rd->pos++];
  return 1;
}

/* Reads up to WANT bytes into DST. Returns >0, 0 on EOF, -1 on fault. */
static ssize_t reader_take(HttpReader *rd, unsigned char *dst, size_t want) {
  size_t avail;
  if (want == 0u) return 0;
  if (rd->pos == rd->len) {
    ssize_t r = reader_refill(rd);
    if (r <= 0) return r;
  }
  avail = rd->len - rd->pos;
  if (avail > want) avail = want;
  memcpy(dst, rd->buf + rd->pos, avail);
  rd->pos += avail;
  return (ssize_t)avail;
}

/* ---- HTTP character classes and parsers ---- */

static unsigned char ascii_lower(unsigned char c) {
  return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static int eq_ci(const unsigned char *p, size_t len, const char *lit) {
  size_t i;
  for (i = 0u; i < len; i++) {
    if (lit[i] == '\0' || ascii_lower(p[i]) != (unsigned char)lit[i]) return 0;
  }
  return lit[len] == '\0';
}

static int is_tchar(unsigned char c) {
  if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
    return 1;
  switch (c) {
    case '!': case '#': case '$': case '%': case '&': case '\'': case '*':
    case '+': case '-': case '.': case '^': case '_': case '`': case '|':
    case '~':
      return 1;
    default:
      return 0;
  }
}

static int is_field_char(unsigned char c) {
  return c == '\t' || (c >= 0x20u && c <= 0x7eu) || c >= 0x80u;
}

static int parse_u64_dec(const unsigned char *p, size_t len, uint64_t *out) {
  uint64_t v = 0u;
  size_t i;
  if (len == 0u) return 0;
  for (i = 0u; i < len; i++) {
    uint64_t d;
    if (p[i] < '0' || p[i] > '9') return 0;
    d = (uint64_t)(p[i] - '0');
    if (v > (UINT64_MAX - d) / 10u) return 0;
    v = v * 10u + d;
  }
  *out = v;
  return 1;
}

static int valid_req_token(const char *s) {
  const unsigned char *p = (const unsigned char *)s;
  if (s == NULL || s[0] == '\0') return 0;
  while (*p != '\0') {
    if (*p <= 0x20u || *p >= 0x7fu) return 0;
    p++;
  }
  return 1;
}

static ModelFault read_crlf(HttpReader *rd) {
  unsigned char c = 0u;
  int rc = reader_get_byte(rd, &c);
  if (rc < 0) return rd->fault;
  if (rc == 0) return MODEL_FAULT_CLOSED;
  if (c != '\r') return MODEL_FAULT_BAD_RESPONSE;
  rc = reader_get_byte(rd, &c);
  if (rc < 0) return rd->fault;
  if (rc == 0) return MODEL_FAULT_CLOSED;
  if (c != '\n') return MODEL_FAULT_BAD_RESPONSE;
  return MODEL_OK;
}

typedef struct {
  uint16_t status;
  int has_te;
  int has_cl;
  uint64_t cl_val;
} HeadInfo;

static ModelFault read_final_head(HttpReader *rd, HeadInfo *info) {
  static const unsigned char PREFIX[7] = {'H', 'T', 'T', 'P', '/', '1', '.'};
  uint32_t interim;
  size_t head_bytes = 0u;

  for (interim = 0u; interim <= HTTP_MAX_INTERIM; interim++) {
    unsigned char pfx[12];
    size_t i;
    unsigned char c = 0u;
    int rc;
    uint16_t status;
    int is_interim;
    uint32_t hdr_count = 0u;

    memset(info, 0, sizeof *info);
    for (i = 0u; i < 12u; i++) {
      rc = reader_get_byte(rd, &c);
      if (rc < 0) return rd->fault;
      if (rc == 0) return MODEL_FAULT_CLOSED;
      if (i < 7u) {
        if (c != PREFIX[i]) return MODEL_FAULT_BAD_RESPONSE;
      } else if (i == 7u) {
        if (c != '0' && c != '1') return MODEL_FAULT_BAD_RESPONSE;
      } else if (i == 8u) {
        if (c != ' ') return MODEL_FAULT_BAD_RESPONSE;
      } else if (i == 9u) {
        if (c < '1' || c > '5') return MODEL_FAULT_BAD_RESPONSE;
      } else {
        if (c < '0' || c > '9') return MODEL_FAULT_BAD_RESPONSE;
      }
      pfx[i] = c;
    }
    head_bytes += 12u;
    if (head_bytes > HTTP_HEAD_CAP) return MODEL_FAULT_OVER;

    status = (uint16_t)((pfx[9] - '0') * 100u + (pfx[10] - '0') * 10u + (pfx[11] - '0'));
    is_interim = status < 200u;
    if (is_interim && interim >= HTTP_MAX_INTERIM)
      return MODEL_FAULT_BAD_RESPONSE;

    rc = reader_get_byte(rd, &c);
    if (rc < 0) return rd->fault;
    if (rc == 0) return MODEL_FAULT_CLOSED;
    if (c != ' ' && c != '\r') return MODEL_FAULT_BAD_RESPONSE;
    if (++head_bytes > HTTP_HEAD_CAP) return MODEL_FAULT_OVER;

    if (c == ' ') {
      while (head_bytes <= HTTP_HEAD_CAP) {
        rc = reader_get_byte(rd, &c);
        if (rc < 0) return rd->fault;
        if (rc == 0) return MODEL_FAULT_CLOSED;
        if (++head_bytes > HTTP_HEAD_CAP) return MODEL_FAULT_OVER;
        if (c == '\r') break;
        if (!is_field_char(c)) return MODEL_FAULT_BAD_RESPONSE;
      }
    }
    rc = reader_get_byte(rd, &c);
    if (rc < 0) return rd->fault;
    if (rc == 0) return MODEL_FAULT_CLOSED;
    if (c != '\n') return MODEL_FAULT_BAD_RESPONSE;
    if (++head_bytes > HTTP_HEAD_CAP) return MODEL_FAULT_OVER;

    /* Header lines through empty CRLF. */
    while (hdr_count < HTTP_MAX_HEADERS) {
      unsigned char name[128];
      size_t nlen = 0u;
      int name_trunc = 0;
      unsigned char val[256];
      size_t vlen = 0u;
      int val_trunc = 0;

      rc = reader_get_byte(rd, &c);
      if (rc < 0) return rd->fault;
      if (rc == 0) return MODEL_FAULT_CLOSED;
      if (++head_bytes > HTTP_HEAD_CAP) return MODEL_FAULT_OVER;
      if (c == '\r') {
        rc = reader_get_byte(rd, &c);
        if (rc < 0) return rd->fault;
        if (rc == 0) return MODEL_FAULT_CLOSED;
        if (c != '\n') return MODEL_FAULT_BAD_RESPONSE;
        if (++head_bytes > HTTP_HEAD_CAP) return MODEL_FAULT_OVER;
        break;
      }
      if (!is_tchar(c)) return MODEL_FAULT_BAD_RESPONSE;
      name[nlen++] = c;
      while (head_bytes <= HTTP_HEAD_CAP) {
        rc = reader_get_byte(rd, &c);
        if (rc < 0) return rd->fault;
        if (rc == 0) return MODEL_FAULT_CLOSED;
        if (++head_bytes > HTTP_HEAD_CAP) return MODEL_FAULT_OVER;
        if (c == ':') break;
        if (!is_tchar(c)) return MODEL_FAULT_BAD_RESPONSE;
        if (nlen < sizeof name) name[nlen++] = c;
        else name_trunc = 1;
      }
      while (head_bytes <= HTTP_HEAD_CAP) {
        rc = reader_get_byte(rd, &c);
        if (rc < 0) return rd->fault;
        if (rc == 0) return MODEL_FAULT_CLOSED;
        if (++head_bytes > HTTP_HEAD_CAP) return MODEL_FAULT_OVER;
        if (c == '\r') break;
        if (!is_field_char(c)) return MODEL_FAULT_BAD_RESPONSE;
        if (vlen < sizeof val) val[vlen++] = c;
        else val_trunc = 1;
      }
      rc = reader_get_byte(rd, &c);
      if (rc < 0) return rd->fault;
      if (rc == 0) return MODEL_FAULT_CLOSED;
      if (c != '\n') return MODEL_FAULT_BAD_RESPONSE;
      if (++head_bytes > HTTP_HEAD_CAP) return MODEL_FAULT_OVER;
      hdr_count++;

      if (!is_interim && !name_trunc) {
        size_t vs = 0u;
        size_t ve = vlen;
        while (vs < ve && (val[vs] == ' ' || val[vs] == '\t')) vs++;
        while (ve > vs && (val[ve - 1u] == ' ' || val[ve - 1u] == '\t')) ve--;
        if (eq_ci(name, nlen, "transfer-encoding")) {
          if (val_trunc || info->has_te || !eq_ci(val + vs, ve - vs, "chunked"))
            return MODEL_FAULT_BAD_RESPONSE;
          info->has_te = 1;
        } else if (eq_ci(name, nlen, "content-length")) {
          uint64_t cl = 0u;
          if (val_trunc || !parse_u64_dec(val + vs, ve - vs, &cl))
            return MODEL_FAULT_BAD_RESPONSE;
          if (info->has_cl && cl != info->cl_val)
            return MODEL_FAULT_BAD_RESPONSE;
          info->has_cl = 1;
          info->cl_val = cl;
        }
      }
    }
    if (hdr_count >= HTTP_MAX_HEADERS) return MODEL_FAULT_BAD_RESPONSE;
    if (is_interim) continue;
    if (info->has_te && info->has_cl) return MODEL_FAULT_BAD_RESPONSE;
    info->status = status;
    return MODEL_OK;
  }
  return MODEL_FAULT_BAD_RESPONSE;
}

static ModelFault read_fixed_bytes(HttpReader *rd, uint64_t rem, ModelBuf *out) {
  unsigned char scratch[HTTP_READ_BUF];
  uint32_t iter;
  if (rem > (uint64_t)(out->limit - out->len)) {
    /* Probe that bytes actually exist or check cap directly. */
    return MODEL_FAULT_OVER;
  }
  for (iter = 0u; rem > 0u && iter < HTTP_MAX_IO_ITERS; iter++) {
    size_t want = rem < (uint64_t)sizeof scratch ? (size_t)rem : sizeof scratch;
    ssize_t got = reader_take(rd, scratch, want);
    ModelFault st;
    if (got < 0) return rd->fault;
    if (got == 0) return MODEL_FAULT_CLOSED;
    st = model_buf_append(out, scratch, (size_t)got);
    if (st != MODEL_OK) return st;
    rem -= (uint64_t)got;
  }
  return rem == 0u ? MODEL_OK : MODEL_FAULT_TIMEOUT;
}

static ModelFault read_chunk_size(HttpReader *rd, uint64_t *size_out) {
  uint64_t sz = 0u;
  size_t digits = 0u;
  size_t line_bytes;
  int in_ext = 0;
  int saw_ws = 0;
  unsigned char c = 0u;
  for (line_bytes = 0u; line_bytes < HTTP_CHUNK_LINE_CAP; line_bytes++) {
    int rc = reader_get_byte(rd, &c);
    if (rc < 0) return rd->fault;
    if (rc == 0) return MODEL_FAULT_CLOSED;
    if (c == '\r') {
      rc = reader_get_byte(rd, &c);
      if (rc < 0) return rd->fault;
      if (rc == 0) return MODEL_FAULT_CLOSED;
      if (c != '\n' || digits == 0u || (saw_ws && !in_ext))
        return MODEL_FAULT_BAD_RESPONSE;
      *size_out = sz;
      return MODEL_OK;
    }
    if (!in_ext) {
      if (!saw_ws && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
        uint64_t d;
        if (c >= '0' && c <= '9') d = (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint64_t)(10 + (c - 'a'));
        else d = (uint64_t)(10 + (c - 'A'));
        if (sz > (UINT64_MAX - d) / 16u) return MODEL_FAULT_BAD_RESPONSE;
        sz = sz * 16u + d;
        digits++;
      } else if (digits > 0u && (c == ' ' || c == '\t')) {
        saw_ws = 1;
      } else if (digits > 0u && c == ';') {
        in_ext = 1;
      } else {
        return MODEL_FAULT_BAD_RESPONSE;
      }
    } else {
      if (!is_field_char(c)) return MODEL_FAULT_BAD_RESPONSE;
    }
  }
  return MODEL_FAULT_BAD_RESPONSE;
}

static ModelFault read_chunked_body(HttpReader *rd, ModelBuf *out) {
  uint32_t chunks;
  size_t trailer_bytes = 0u;
  uint32_t trailer_lines;
  for (chunks = 0u; chunks < HTTP_MAX_CHUNKS; chunks++) {
    uint64_t chunk_sz = 0u;
    ModelFault st = read_chunk_size(rd, &chunk_sz);
    if (st != MODEL_OK) return st;
    if (chunk_sz == 0u) break;
    st = read_fixed_bytes(rd, chunk_sz, out);
    if (st != MODEL_OK) return st;
    st = read_crlf(rd);
    if (st != MODEL_OK) return st;
  }
  if (chunks >= HTTP_MAX_CHUNKS) return MODEL_FAULT_OVER;

  for (trailer_lines = 0u; trailer_lines < HTTP_MAX_HEADERS; trailer_lines++) {
    unsigned char c = 0u;
    int rc = reader_get_byte(rd, &c);
    if (rc < 0) return rd->fault;
    if (rc == 0) return MODEL_FAULT_CLOSED;
    if (c == '\r') {
      rc = reader_get_byte(rd, &c);
      if (rc < 0) return rd->fault;
      if (rc == 0) return MODEL_FAULT_CLOSED;
      return c == '\n' ? MODEL_OK : MODEL_FAULT_BAD_RESPONSE;
    }
    if (!is_tchar(c)) return MODEL_FAULT_BAD_RESPONSE;
    if (++trailer_bytes > HTTP_TRAILER_CAP) return MODEL_FAULT_BAD_RESPONSE;
    while (trailer_bytes <= HTTP_TRAILER_CAP) {
      rc = reader_get_byte(rd, &c);
      if (rc < 0) return rd->fault;
      if (rc == 0) return MODEL_FAULT_CLOSED;
      if (++trailer_bytes > HTTP_TRAILER_CAP) return MODEL_FAULT_BAD_RESPONSE;
      if (c == ':') break;
      if (!is_tchar(c)) return MODEL_FAULT_BAD_RESPONSE;
    }
    while (trailer_bytes <= HTTP_TRAILER_CAP) {
      rc = reader_get_byte(rd, &c);
      if (rc < 0) return rd->fault;
      if (rc == 0) return MODEL_FAULT_CLOSED;
      if (++trailer_bytes > HTTP_TRAILER_CAP) return MODEL_FAULT_BAD_RESPONSE;
      if (c == '\r') break;
      if (!is_field_char(c)) return MODEL_FAULT_BAD_RESPONSE;
    }
    rc = reader_get_byte(rd, &c);
    if (rc < 0) return rd->fault;
    if (rc == 0) return MODEL_FAULT_CLOSED;
    if (c != '\n') return MODEL_FAULT_BAD_RESPONSE;
  }
  return MODEL_FAULT_BAD_RESPONSE;
}

static ModelFault read_eof_body(HttpReader *rd, ModelBuf *out) {
  unsigned char scratch[HTTP_READ_BUF];
  uint32_t iter;
  for (iter = 0u; iter < HTTP_MAX_IO_ITERS; iter++) {
    size_t space = out->limit - out->len;
    if (space == 0u) {
      unsigned char extra = 0u;
      int rc = reader_get_byte(rd, &extra);
      if (rc < 0) return rd->fault;
      if (rc == 0) return MODEL_OK;
      return MODEL_FAULT_OVER;
    }
    {
      size_t want = space < sizeof scratch ? space : sizeof scratch;
      ssize_t got = reader_take(rd, scratch, want);
      ModelFault st;
      if (got < 0) return rd->fault;
      if (got == 0) return MODEL_OK;
      st = model_buf_append(out, scratch, (size_t)got);
      if (st != MODEL_OK) return st;
    }
  }
  return MODEL_FAULT_TIMEOUT;
}

ModelFault http_post_json(const NetOps *ops, const HttpPostReq *req,
                          HttpResponse *resp) {
  NetOps real_ops;
  const NetOps *o;
  uint64_t now_ns = 0u;
  uint64_t timeout_ns;
  uint64_t deadline_ns;
  size_t resp_cap;
  char head_buf[1024];
  int head_len;
  int host_is_ipv6;
  int sock_fd = -1;
  HttpReader rd;
  HeadInfo hi;
  ModelBuf body_buf;
  ModelFault st;

  if (resp == NULL) return MODEL_FAULT_IO;
  memset(resp, 0, sizeof *resp);
  if (req == NULL || !valid_req_token(req->host) || !valid_req_token(req->path)
      || req->path[0] != '/' || req->port == 0u) {
    resp->fault = MODEL_FAULT_IO;
    return MODEL_FAULT_IO;
  }
  if (req->body_len > 0u && req->body == NULL) {
    resp->fault = MODEL_FAULT_IO;
    return MODEL_FAULT_IO;
  }

  if (ops == NULL) {
    real_ops = net_ops_libc();
    o = &real_ops;
  } else {
    o = ops;
  }

  if (!o->sh_clock_ns(o->ctx, &now_ns)) {
    resp->fault = MODEL_FAULT_IO;
    return MODEL_FAULT_IO;
  }
  timeout_ns = (uint64_t)(req->timeout_ms != 0u ? req->timeout_ms : MODEL_TIMEOUT_MS_DEFAULT) * 1000000ULL;
  deadline_ns = now_ns <= UINT64_MAX - timeout_ns ? now_ns + timeout_ns : UINT64_MAX;
  resp_cap = req->resp_cap != 0u ? req->resp_cap : MODEL_RESP_CAP_DEFAULT;

  host_is_ipv6 = strchr(req->host, ':') != NULL;
  head_len = snprintf(head_buf, sizeof head_buf,
                      "POST %s HTTP/1.1\r\n"
                      "Host: %s%s%s:%u\r\n"
                      "Content-Type: application/json\r\n"
                      "Content-Length: %llu\r\n"
                      "Connection: close\r\n"
                      "\r\n",
                      req->path, host_is_ipv6 ? "[" : "", req->host,
                      host_is_ipv6 ? "]" : "", (unsigned)req->port,
                      (unsigned long long)req->body_len);
  if (head_len <= 0 || (size_t)head_len >= sizeof head_buf) {
    resp->fault = MODEL_FAULT_IO;
    return MODEL_FAULT_IO;
  }

  st = http_connect(o, req->host, req->port, deadline_ns, &sock_fd, &resp->err_num);
  if (st != MODEL_OK) {
    resp->fault = st;
    return st;
  }

  st = http_send_all(o, sock_fd, (const unsigned char *)head_buf, (size_t)head_len,
                     deadline_ns, &resp->err_num);
  if (st == MODEL_OK && req->body_len > 0u) {
    st = http_send_all(o, sock_fd, req->body, req->body_len,
                       deadline_ns, &resp->err_num);
  }
  if (st != MODEL_OK) {
    (void)o->sh_close(o->ctx, sock_fd);
    resp->fault = st;
    return st;
  }

  memset(&rd, 0, sizeof rd);
  rd.ops = o;
  rd.fd = sock_fd;
  rd.deadline_ns = deadline_ns;
  rd.err_out = &resp->err_num;
  rd.fault = MODEL_OK;

  st = read_final_head(&rd, &hi);
  if (st != MODEL_OK) {
    (void)o->sh_close(o->ctx, sock_fd);
    resp->fault = st;
    return st;
  }
  resp->status = hi.status;
  if (hi.status < 200u || hi.status >= 300u) {
    (void)o->sh_close(o->ctx, sock_fd);
    resp->fault = MODEL_FAULT_HTTP_STATUS;
    return MODEL_FAULT_HTTP_STATUS;
  }

  model_buf_init(&body_buf, resp_cap);
  st = model_buf_append(&body_buf, "", 0u);
  if (st == MODEL_OK && hi.status != 204u && hi.status != 304u) {
    if (hi.has_te)
      st = read_chunked_body(&rd, &body_buf);
    else if (hi.has_cl)
      st = read_fixed_bytes(&rd, hi.cl_val, &body_buf);
    else
      st = read_eof_body(&rd, &body_buf);
  }
  (void)o->sh_close(o->ctx, sock_fd);
  if (st != MODEL_OK) {
    model_buf_free(&body_buf);
    resp->fault = st;
    return st;
  }
  resp->body = body_buf.data;
  resp->body_len = body_buf.len;
  resp->fault = MODEL_OK;
  return MODEL_OK;
}
