/* Paid-flow, NetOps fake facilitator, AF_UNIX socketpair transport, timeout,
   config/request refusal and --log test harness for `langc serve` (S12 U3,
   Q-S12-1 to Q-S12-4).
   One process, no fork, no bind and no connect: uses AF_UNIX socketpair(2)
   for client <-> serve_connection and an in-process scripted NetOps table
   for serve_fac_post (http_post_json). Zero R1 hazards.
   Usage: build/servetool PAYLOG SCRATCH_DIR */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "base64.h"
#include "checker_hash.h"
#include "db/db.h"
#include "db/store.h"
#include "db/txn.h"
#include "front/check.h"
#include "front/front.h"
#include "jsonin.h"
#include "model/http.h"
#include "serve.h"
#include "serve_cfg.h"
#include "serve_net.h"

#define TEST_SOCK_BUF 65536
#define TEST_DEADLINE_MS 120
#define TEST_ARENA_BYTES ((size_t)16 << 20)
#define FAC_SLOTS 8
#define FAC_SENT_CAP 8192

static const char CFG_WITH_FAC[] =
  "{"
  "\"network\":\"eip155:84532\","
  "\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
  "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
  "\"prices\":{"
    "\"/v1/verify-txn\":\"20000\","
    "\"/v1/check-laws\":\"10000\","
    "\"/v1/replay-apply\":\"50000\""
  "},"
  "\"extra\":{\"name\":\"USDC\",\"version\":\"2\"},"
  "\"facilitatorUrl\":\"http://127.0.0.1:4021/x402\""
  "}";

static const char CFG_NO_FAC[] =
  "{"
  "\"network\":\"eip155:84532\","
  "\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
  "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
  "\"prices\":{"
    "\"/v1/verify-txn\":\"20000\","
    "\"/v1/check-laws\":\"10000\","
    "\"/v1/replay-apply\":\"50000\""
  "},"
  "\"extra\":{\"name\":\"USDC\",\"version\":\"2\"}"
  "}";

static const char VERIFY_OK[] = "{\"isValid\":true}";
static const char VERIFY_NO[] = "{\"isValid\":false}";
static const char SETTLE_OK[] =
  "{\"success\":true,\"transaction\":\"0xabc123\",\"network\":\"eip155:84532\"}";
static const char SETTLE_NO[] =
  "{\"success\":false,\"transaction\":\"\",\"network\":\"eip155:84532\"}";

/* ---- Scripted in-process NetOps fake facilitator ---- */

typedef struct {
  const char *raw;
  size_t len;
  int fail_connect;
  int fail_timeout;
} FacSlot;

typedef struct {
  FacSlot slots[FAC_SLOTS];
  int count;
  int calls;
  int cur;
  size_t pos;
  int open_fds;
  uint64_t now_ns;
  char sent[FAC_SLOTS][FAC_SENT_CAP];
  size_t sent_len[FAC_SLOTS];
  struct sockaddr_in fake_addr;
  struct addrinfo fake_ai;
} MockFacNet;

static void fac_init(MockFacNet *m) {
  memset(m, 0, sizeof *m);
  m->cur = -1;
  m->now_ns = 1000000000ULL;
  m->fake_addr.sin_family = AF_INET;
  m->fake_addr.sin_port = htons(4021u);
  m->fake_addr.sin_addr.s_addr = htonl(0x7f000001u);
  m->fake_ai.ai_family = AF_INET;
  m->fake_ai.ai_socktype = SOCK_STREAM;
  m->fake_ai.ai_protocol = IPPROTO_TCP;
  m->fake_ai.ai_addrlen = (socklen_t)sizeof m->fake_addr;
  m->fake_ai.ai_addr = (struct sockaddr *)&m->fake_addr;
  m->fake_ai.ai_next = NULL;
}

static int fac_add_raw(MockFacNet *m, const char *raw, size_t len) {
  if (m->count >= FAC_SLOTS) return 0;
  m->slots[m->count].raw = raw;
  m->slots[m->count].len = len;
  m->slots[m->count].fail_connect = 0;
  m->slots[m->count].fail_timeout = 0;
  m->count++;
  return 1;
}

static int fac_add_fail_connect(MockFacNet *m) {
  if (m->count >= FAC_SLOTS) return 0;
  m->slots[m->count].raw = NULL;
  m->slots[m->count].len = 0u;
  m->slots[m->count].fail_connect = 1;
  m->slots[m->count].fail_timeout = 0;
  m->count++;
  return 1;
}

static int fac_add_timeout(MockFacNet *m) {
  if (m->count >= FAC_SLOTS) return 0;
  m->slots[m->count].raw = NULL;
  m->slots[m->count].len = 0u;
  m->slots[m->count].fail_connect = 0;
  m->slots[m->count].fail_timeout = 1;
  m->count++;
  return 1;
}

static char *make_http_reply(Arena *a, int status, const char *body, size_t *out_len) {
  size_t blen = strlen(body);
  char *buf = arena_alloc(a, blen + 128u);
  int n;
  if (buf == NULL) return NULL;
  n = snprintf(buf, blen + 128u,
               "HTTP/1.1 %d OK\r\nContent-Type: application/json\r\nContent-Length: %lu\r\n\r\n%s",
               status, (unsigned long)blen, body);
  if (n <= 0) return NULL;
  *out_len = (size_t)n;
  return buf;
}

static int fac_add_http(Arena *a, MockFacNet *m, int status, const char *body) {
  size_t len = 0u;
  char *raw = make_http_reply(a, status, body, &len);
  return raw != NULL && fac_add_raw(m, raw, len);
}

static int mock_gai(void *ctx, const char *node, const char *service,
                    const struct addrinfo *hints, struct addrinfo **res) {
  MockFacNet *m = (MockFacNet *)ctx;
  (void)node;
  (void)service;
  (void)hints;
  m->cur = m->calls++;
  m->pos = 0u;
  if (m->cur < FAC_SLOTS) {
    m->sent_len[m->cur] = 0u;
    m->sent[m->cur][0] = '\0';
  }
  *res = &m->fake_ai;
  return 0;
}

static void mock_freeai(void *ctx, struct addrinfo *res) {
  (void)ctx;
  (void)res;
}

static int mock_socket(void *ctx, int domain, int type, int protocol) {
  MockFacNet *m = (MockFacNet *)ctx;
  (void)domain;
  (void)type;
  (void)protocol;
  m->open_fds++;
  return 100 + m->calls;
}

static int mock_fcntl(void *ctx, int fd, int cmd, int arg) {
  (void)ctx;
  (void)fd;
  (void)cmd;
  (void)arg;
  return 0;
}

static int mock_setsockopt(void *ctx, int fd, int level, int optname,
                           const void *optval, socklen_t optlen) {
  (void)ctx;
  (void)fd;
  (void)level;
  (void)optname;
  (void)optval;
  (void)optlen;
  return 0;
}

static int mock_connect(void *ctx, int fd, const struct sockaddr *addr, socklen_t addrlen) {
  MockFacNet *m = (MockFacNet *)ctx;
  (void)fd;
  (void)addr;
  (void)addrlen;
  if (m->cur < 0 || m->cur >= m->count || m->slots[m->cur].fail_connect) {
    errno = ECONNREFUSED;
    return -1;
  }
  return 0;
}

static int mock_getsockopt(void *ctx, int fd, int level, int optname,
                           void *optval, socklen_t *optlen) {
  (void)ctx;
  (void)fd;
  (void)level;
  (void)optname;
  if (optval != NULL && optlen != NULL && *optlen >= (socklen_t)sizeof(int)) {
    *(int *)optval = 0;
  }
  return 0;
}

static int mock_poll(void *ctx, struct pollfd *fds, nfds_t nfds, int timeout) {
  MockFacNet *m = (MockFacNet *)ctx;
  (void)timeout;
  if (m->cur >= 0 && m->cur < m->count && m->slots[m->cur].fail_timeout) {
    m->now_ns += 60000000000ULL;
    if (nfds > 0u) fds[0].revents = 0;
    return 0;
  }
  if (nfds > 0u) fds[0].revents = fds[0].events;
  return 1;
}

static ssize_t mock_send(void *ctx, int fd, const void *buf, size_t len, int flags) {
  MockFacNet *m = (MockFacNet *)ctx;
  (void)fd;
  (void)flags;
  if (m->cur >= 0 && m->cur < FAC_SLOTS) {
    size_t cur_len = m->sent_len[m->cur];
    size_t avail = cur_len < FAC_SENT_CAP - 1u ? FAC_SENT_CAP - 1u - cur_len : 0u;
    size_t take = len < avail ? len : avail;
    if (take > 0u) {
      memcpy(m->sent[m->cur] + cur_len, buf, take);
      m->sent_len[m->cur] = cur_len + take;
      m->sent[m->cur][cur_len + take] = '\0';
    }
  }
  return (ssize_t)len;
}

static ssize_t mock_recv(void *ctx, int fd, void *buf, size_t len, int flags) {
  MockFacNet *m = (MockFacNet *)ctx;
  const FacSlot *s;
  size_t rem;
  size_t take;
  (void)fd;
  (void)flags;
  if (m->cur < 0 || m->cur >= m->count) return 0;
  s = &m->slots[m->cur];
  if (s->fail_timeout) {
    errno = EAGAIN;
    return -1;
  }
  if (s->raw == NULL || m->pos >= s->len) return 0;
  rem = s->len - m->pos;
  take = len < rem ? len : rem;
  memcpy(buf, s->raw + m->pos, take);
  m->pos += take;
  return (ssize_t)take;
}

static int mock_close(void *ctx, int fd) {
  MockFacNet *m = (MockFacNet *)ctx;
  (void)fd;
  if (m->open_fds > 0) m->open_fds--;
  return 0;
}

static int mock_clock_ns(void *ctx, uint64_t *ns_out) {
  MockFacNet *m = (MockFacNet *)ctx;
  *ns_out = m->now_ns;
  return 1;
}

static NetOps fac_make_ops(MockFacNet *m) {
  NetOps ops;
  memset(&ops, 0, sizeof ops);
  ops.ctx = m;
  ops.sh_getaddrinfo = mock_gai;
  ops.sh_freeaddrinfo = mock_freeai;
  ops.sh_socket = mock_socket;
  ops.sh_fcntl = mock_fcntl;
  ops.sh_setsockopt = mock_setsockopt;
  ops.sh_connect = mock_connect;
  ops.sh_getsockopt = mock_getsockopt;
  ops.sh_poll = mock_poll;
  ops.sh_recv = mock_recv;
  ops.sh_send = mock_send;
  ops.sh_close = mock_close;
  ops.sh_clock_ns = mock_clock_ns;
  return ops;
}

/* ---- Harness state and socketpair helpers ---- */

typedef struct {
  int rows;
  int fails;
  ServeConfig cfg_fac;
  ServeConfig cfg_nofac;
  Arena arena;
  char db_path[512];
  char *txn_valid;
  size_t txn_valid_len;
  char *txn_bad_claim;
  size_t txn_bad_claim_len;
} Harness;

static void record_row(Harness *h, const char *name, int ok, const char *what) {
  h->rows++;
  if (ok) return;
  h->fails++;
  printf("FAIL serve pay %s: %s\n", name, what);
}

static int set_sock_bufs(int fd) {
  int sz = TEST_SOCK_BUF;
  if (setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sz, (socklen_t)sizeof sz) != 0) return 0;
  if (setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &sz, (socklen_t)sizeof sz) != 0) return 0;
  return 1;
}

static int make_pair(int fds[2]) {
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) return 0;
  if (set_sock_bufs(fds[0]) && set_sock_bufs(fds[1])) return 1;
  close(fds[0]);
  close(fds[1]);
  return 0;
}

static int write_all_fd(int fd, const char *buf, size_t len) {
  size_t off = 0u;
  while (off < len) {
    ssize_t n = write(fd, buf + off, len - off);
    if (n <= 0) return 0;
    off += (size_t)n;
  }
  return 1;
}

static char *read_all_fd(int fd, size_t *out_len) {
  size_t cap = 4096u;
  size_t len = 0u;
  char *buf = malloc(cap);
  if (buf == NULL) return NULL;
  for (;;) {
    ssize_t n;
    if (len + 1u >= cap) {
      char *next = realloc(buf, cap * 2u);
      if (next == NULL) {
        free(buf);
        return NULL;
      }
      buf = next;
      cap *= 2u;
    }
    n = read(fd, buf + len, cap - 1u - len);
    if (n < 0) {
      free(buf);
      return NULL;
    }
    if (n == 0) break;
    len += (size_t)n;
  }
  buf[len] = '\0';
  *out_len = len;
  return buf;
}

static ServeIo make_io(const NetOps *ops, const char *db_path, FILE *log) {
  ServeIo io;
  memset(&io, 0, sizeof io);
  io.fac_ops = ops;
  io.client_deadline_ms = TEST_DEADLINE_MS;
  io.fac_deadline_ms = TEST_DEADLINE_MS;
  io.log = log;
  io.db_path = db_path;
  io.default_mode = CHECK_GUEST;
  return io;
}

static char *run_raw_conn(const ServeConfig *cfg, const ServeIo *io, const char *raw_req,
                          size_t req_len, int shut_wr, int *conn_rc, size_t *resp_len) {
  int fds[2];
  char *resp;
  *conn_rc = 0;
  *resp_len = 0u;
  if (!make_pair(fds)) return NULL;
  if (req_len > 0u && !write_all_fd(fds[1], raw_req, req_len)) {
    close(fds[0]);
    close(fds[1]);
    return NULL;
  }
  if (shut_wr && shutdown(fds[1], SHUT_WR) != 0) {
    close(fds[0]);
    close(fds[1]);
    return NULL;
  }
  *conn_rc = serve_connection(fds[0], cfg, io);
  close(fds[0]);
  resp = read_all_fd(fds[1], resp_len);
  close(fds[1]);
  return resp;
}

static char *build_post_hdr(const char *path, const char *hdr_line, const char *body,
                            size_t body_len, size_t *out_len) {
  size_t hlen = hdr_line != NULL ? strlen(hdr_line) : 0u;
  size_t cap = body_len + hlen + 256u;
  char *buf = malloc(cap);
  int n;
  if (buf == NULL) return NULL;
  if (hdr_line != NULL) {
    n = snprintf(buf, cap,
                 "POST %s HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\n"
                 "Content-Length: %lu\r\n%s\r\n\r\n",
                 path, (unsigned long)body_len, hdr_line);
  } else {
    n = snprintf(buf, cap,
                 "POST %s HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\n"
                 "Content-Length: %lu\r\n\r\n",
                 path, (unsigned long)body_len);
  }
  if (n <= 0 || (size_t)n + body_len >= cap) {
    free(buf);
    return NULL;
  }
  if (body_len > 0u) memcpy(buf + n, body, body_len);
  buf[(size_t)n + body_len] = '\0';
  *out_len = (size_t)n + body_len;
  return buf;
}

static char *run_post(const ServeConfig *cfg, const ServeIo *io, const char *path,
                      const char *sig_b64, const char *body, int *conn_rc, size_t *resp_len) {
  char hdr[2500];
  size_t req_len = 0u;
  char *req;
  char *resp;
  if (sig_b64 != NULL) {
    snprintf(hdr, sizeof hdr, "PAYMENT-SIGNATURE: %s", sig_b64);
    req = build_post_hdr(path, hdr, body, strlen(body), &req_len);
  } else {
    req = build_post_hdr(path, NULL, body, strlen(body), &req_len);
  }
  if (req == NULL) return NULL;
  resp = run_raw_conn(cfg, io, req, req_len, 1, conn_rc, resp_len);
  free(req);
  return resp;
}

static int http_status(const char *resp) {
  if (resp == NULL || strncmp(resp, "HTTP/1.1 ", 9u) != 0) return 0;
  return (resp[9] - '0') * 100 + (resp[10] - '0') * 10 + (resp[11] - '0');
}

static const char *http_body(const char *resp) {
  const char *p = resp != NULL ? strstr(resp, "\r\n\r\n") : NULL;
  return p != NULL ? p + 4 : NULL;
}

static int http_header(const char *resp, const char *name, char *out, size_t cap) {
  const char *end = resp != NULL ? strstr(resp, "\r\n\r\n") : NULL;
  size_t nlen = strlen(name);
  const char *p = resp;
  if (end == NULL) return 0;
  while (p < end) {
    const char *nl = strstr(p, "\r\n");
    const char *val;
    size_t vlen;
    if (nl == NULL || nl > end) return 0;
    if ((size_t)(nl - p) > nlen + 2u && memcmp(p, name, nlen) == 0 &&
        p[nlen] == ':' && p[nlen + 1] == ' ') {
      val = p + nlen + 2u;
      vlen = (size_t)(nl - val);
      if (vlen >= cap) return 0;
      memcpy(out, val, vlen);
      out[vlen] = '\0';
      return 1;
    }
    p = nl + 2;
  }
  return 0;
}

static int check_b64_header_eq(const char *resp, const char *hdr_name, const char *want_body) {
  char hdr[4096];
  unsigned char dec[4096];
  size_t dec_len = 0u;
  size_t wlen = strlen(want_body);
  if (!http_header(resp, hdr_name, hdr, sizeof hdr)) return 0;
  if (!base64_decode(hdr, strlen(hdr), dec, sizeof dec, &dec_len)) return 0;
  return dec_len == wlen && memcmp(dec, want_body, wlen) == 0;
}

static int build_sig_for_amount(const char *amount, char *json_out, size_t json_cap,
                                char *b64_out, size_t b64_cap) {
  size_t b64_len = 0u;
  int n = snprintf(json_out, json_cap,
                   "{\"x402Version\":2,"
                   "\"accepted\":{\"scheme\":\"exact\",\"network\":\"eip155:84532\","
                   "\"amount\":\"%s\",\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
                   "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
                   "\"maxTimeoutSeconds\":60,\"extra\":{\"name\":\"USDC\",\"version\":\"2\"}},"
                   "\"payload\":{\"signature\":\"0x1111\"}}",
                   amount);
  if (n <= 0 || (size_t)n >= json_cap) return 0;
  return base64_encode((const unsigned char *)json_out, (size_t)n, b64_out, b64_cap, &b64_len);
}

static int build_reqs_for_amount(const char *amount, char *out, size_t cap) {
  int n = snprintf(out, cap,
                   "{\"scheme\":\"exact\",\"network\":\"eip155:84532\","
                   "\"amount\":\"%s\",\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
                   "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
                   "\"maxTimeoutSeconds\":60,\"extra\":{\"name\":\"USDC\",\"version\":\"2\"}}",
                   amount);
  return n > 0 && (size_t)n < cap;
}

static int check_fac_post_sent(const MockFacNet *m, int slot, const char *want_line,
                               const char *sig_json, const char *reqs_json) {
  char want_body[3072];
  int wn;
  const char *body;
  size_t lline = strlen(want_line);
  if (slot < 0 || slot >= FAC_SLOTS) return 0;
  wn = snprintf(want_body, sizeof want_body,
                "{\"x402Version\":2,\"paymentPayload\":%s,\"paymentRequirements\":%s}",
                sig_json, reqs_json);
  if (wn <= 0 || (size_t)wn >= sizeof want_body) return 0;
  body = http_body(m->sent[slot]);
  return m->sent_len[slot] >= lline && memcmp(m->sent[slot], want_line, lline) == 0 &&
         body != NULL && strcmp(body, want_body) == 0;
}

/* ---- Build a real SQLite DB + valid graft-lang/txn/v1 fixture ---- */

static int capture_txn_hook(void *ctx, const StoreTxnSummary *summary,
                            StoreFaultKind *fault_kind, char *fault_name, size_t fault_name_cap,
                            char *fault_constraint, size_t fault_constraint_cap) {
  FILE *f = (FILE *)ctx;
  (void)fault_kind;
  (void)fault_name;
  (void)fault_name_cap;
  (void)fault_constraint;
  (void)fault_constraint_cap;
  return txn_write_summary(summary, f);
}

static int read_entire_file(const char *path, char **out, size_t *out_len) {
  FILE *f = fopen(path, "rb");
  size_t cap = 8192u;
  size_t len = 0u;
  char *buf;
  size_t got;
  *out = NULL;
  *out_len = 0u;
  if (f == NULL) return 0;
  buf = malloc(cap);
  if (buf == NULL) {
    fclose(f);
    return 0;
  }
  while ((got = fread(buf + len, 1u, cap - 1u - len, f)) > 0u) {
    len += got;
    if (len + 1u >= cap) {
      char *next = realloc(buf, cap * 2u);
      if (next == NULL) {
        free(buf);
        fclose(f);
        return 0;
      }
      buf = next;
      cap *= 2u;
    }
  }
  fclose(f);
  buf[len] = '\0';
  *out = buf;
  *out_len = len;
  return 1;
}

static int setup_txn_fixture(Harness *h, const char *scratch_dir) {
  static const char INIT_SRC[] = "def a1 : Size := sz0\ndef a2 : Size := a1\n";
  static const char NEXT_SRC[] = "def a1 : Size := sz0\ndef a2 : Size := szS sz0\n";
  static const char DEF_A2[] = "def a2 : Size := szS sz0";
  StoreTargetSnap target;
  StoreTxnDef tdef;
  int found = 0;
  Arena a;
  DeclList dl1;
  DeclList dl2;
  Machine m1;
  Machine m2;
  Diag diag;
  sqlite3 *db = NULL;
  FILE *sink = NULL;
  FILE *txn_f = NULL;
  StoreRewriteOpts ropts;
  unsigned char base_root[TREE_HASH_BYTES];
  char *pos;
  int ok = 0;

  snprintf(h->db_path, sizeof h->db_path, "%s/serve-txn.db", scratch_dir);
  unlink(h->db_path);
  arena_init(&a, (size_t)32 << 20);
  diag_init(&diag);
  sink = tmpfile();
  txn_f = tmpfile();
  if (sink == NULL || txn_f == NULL) goto done;
  if (!front_load(&a, "<init>", INIT_SRC, sizeof INIT_SRC - 1u, &dl1, &diag) ||
      !check_program(&a, &dl1, &m1, &diag, CHECK_GUEST)) {
    goto done;
  }
  if (db_open(&db, h->db_path, DB_OPEN_WRITE) != DB_OK) goto done;
  if (store_add(db, "main", &m1, CHECKER_HASH, NULL, NULL, sink) != 0) goto done;
  if (store_root_hash(db, base_root) != SQLITE_OK) goto done;
  memset(&target, 0, sizeof target);
  target.name = "a2";
  if (store_lookup_name(db, "main", "a2", target.hash, &found) != SQLITE_OK || !found) goto done;

  diag_init(&diag);
  if (!front_load(&a, "<next>", NEXT_SRC, sizeof NEXT_SRC - 1u, &dl2, &diag) ||
      !check_program(&a, &dl2, &m2, &diag, CHECK_GUEST)) {
    goto done;
  }
  tdef.name = "a2";
  tdef.text = DEF_A2;
  tdef.text_len = sizeof DEF_A2 - 1u;
  memset(&ropts, 0, sizeof ropts);
  ropts.targets = &target;
  ropts.target_count = 1u;
  ropts.law_cost = 1u;
  ropts.root_hash = base_root;
  ropts.dry_run = 1;
  ropts.check_root_first = 1;
  ropts.verb = "rewrite";
  ropts.txn_defs = &tdef;
  ropts.txn_def_count = 1u;
  ropts.txn_hook = capture_txn_hook;
  ropts.txn_hook_ctx = txn_f;
  if (store_rewrite(db, "main", &m2, CHECKER_HASH, &ropts, NULL, NULL, sink) != 0) {
    goto done;
  }
  rewind(txn_f);
  h->txn_valid = malloc(16384u);
  if (h->txn_valid == NULL) goto done;
  h->txn_valid_len = fread(h->txn_valid, 1u, 16383u, txn_f);
  h->txn_valid[h->txn_valid_len] = '\0';
  if (h->txn_valid_len == 0u) goto done;

  h->txn_bad_claim = malloc(h->txn_valid_len + 1u);
  if (h->txn_bad_claim == NULL) goto done;
  memcpy(h->txn_bad_claim, h->txn_valid, h->txn_valid_len + 1u);
  h->txn_bad_claim_len = h->txn_valid_len;
  pos = strstr(h->txn_bad_claim, "\"post_root\":\"");
  if (pos == NULL) goto done;
  pos += 13;
  pos[0] = (pos[0] == '0') ? '1' : '0';
  ok = 1;

done:
  if (db != NULL) db_close(db);
  if (sink != NULL) fclose(sink);
  if (txn_f != NULL) fclose(txn_f);
  arena_release(&a);
  return ok;
}

static int read_db_root(const char *db_path, unsigned char out[TREE_HASH_BYTES]) {
  sqlite3 *db = NULL;
  int ok;
  if (db_open(&db, db_path, DB_OPEN_READ) != DB_OK) return 0;
  ok = store_root_hash(db, out) == SQLITE_OK;
  db_close(db);
  return ok;
}

/* ---- Test suites ---- */

static void test_macros(Harness *h) {
  int ok = SERVE_CLIENT_DEADLINE_MS == 5000 && SERVE_FAC_DEADLINE_MS == 10000 &&
           SERVE_FAC_REPLY_MAX_BYTES == (size_t)16384 && SERVE_LISTEN_BACKLOG == 16 &&
           SERVE_BODY_MAX_BYTES == (size_t)4194304 && SERVE_SOURCE_MAX_BYTES == (size_t)1048576 &&
           SERVE_REPLAY_CALLS_MAX == (size_t)256;
  record_row(h, "macros", ok, "limit macro constant mismatch");
}

static void test_offers_and_503(Harness *h) {
  static const struct {
    const char *name;
    const char *path;
    const char *amount;
  } ROUTES_INFO[3] = {
    {"offer-verify-txn", "/v1/verify-txn", "20000"},
    {"offer-check-laws", "/v1/check-laws", "10000"},
    {"offer-replay-apply", "/v1/replay-apply", "50000"},
  };
  MockFacNet fac;
  NetOps ops = fac_make_ops(&fac);
  ServeIo io_nodb = make_io(&ops, NULL, NULL);
  ServeIo io_db = make_io(&ops, h->db_path, NULL);
  int rc = 0;
  size_t len = 0u;
  char *resp;
  size_t i;

  /* /v1/verify-txn without --db answers 503 BEFORE any 402 or facilitator call. */
  fac_init(&fac);
  resp = run_post(&h->cfg_fac, &io_nodb, "/v1/verify-txn", NULL, "{}", &rc, &len);
  record_row(h, "verify-txn-no-db-503",
             rc == 1 && resp != NULL && http_status(resp) == 503 && fac.calls == 0 &&
             http_body(resp) != NULL && strstr(http_body(resp), "--db") != NULL,
             "expected 503 before 402 when --db is absent");
  free(resp);

  /* Unpaid 402 offers for all 3 paid routes. */
  for (i = 0u; i < 3u; i++) {
    char reqs[512];
    char needle[600];
    int ok;
    fac_init(&fac);
    resp = run_post(&h->cfg_fac, &io_db, ROUTES_INFO[i].path, NULL, "{}", &rc, &len);
    ok = rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 0 &&
         build_reqs_for_amount(ROUTES_INFO[i].amount, reqs, sizeof reqs);
    snprintf(needle, sizeof needle, "\"accepts\":[%s]", reqs);
    ok = ok && http_body(resp) != NULL && strstr(http_body(resp), needle) != NULL &&
         strstr(http_body(resp), ROUTES_INFO[i].path) != NULL &&
         check_b64_header_eq(resp, "PAYMENT-REQUIRED", http_body(resp));
    free(resp);
    record_row(h, ROUTES_INFO[i].name, ok, "402 offer mismatch or PAYMENT-REQUIRED mismatch");
  }
}

static void test_xpayment_and_prechecks(Harness *h) {
  MockFacNet fac;
  NetOps ops = fac_make_ops(&fac);
  ServeIo io = make_io(&ops, h->db_path, NULL);
  int rc = 0;
  size_t len = 0u;
  char *req;
  char *resp;
  size_t rlen = 0u;
  char sig_json[1024];
  char sig_b64[2048];
  size_t b64_len = 0u;

  /* x402 v1 X-PAYMENT refused with 402, 0 facilitator calls. */
  fac_init(&fac);
  req = build_post_hdr("/v1/check-laws", "X-PAYMENT: e30=", "{}", 2u, &rlen);
  resp = req != NULL ? run_raw_conn(&h->cfg_fac, &io, req, rlen, 1, &rc, &len) : NULL;
  free(req);
  record_row(h, "refuse-x-payment-v1",
             rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 0 &&
             http_body(resp) != NULL && strstr(http_body(resp), "X-PAYMENT is not supported") != NULL,
             "expected 402 refusing x402 v1 X-PAYMENT");
  free(resp);

  /* Duplicate PAYMENT-SIGNATURE refused with 400. */
  fac_init(&fac);
  req = build_post_hdr("/v1/check-laws", "PAYMENT-SIGNATURE: e30=\r\nPAYMENT-SIGNATURE: e30=",
                       "{}", 2u, &rlen);
  resp = req != NULL ? run_raw_conn(&h->cfg_fac, &io, req, rlen, 1, &rc, &len) : NULL;
  free(req);
  record_row(h, "dup-payment-signature-400",
             rc == 1 && resp != NULL && http_status(resp) == 400 && fac.calls == 0,
             "expected 400 on duplicate PAYMENT-SIGNATURE");
  free(resp);

  /* Non-base64 PAYMENT-SIGNATURE -> 402. */
  fac_init(&fac);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", "not!valid!b64", "{}", &rc, &len);
  record_row(h, "sig-bad-base64",
             rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 0 &&
             http_body(resp) != NULL && strstr(http_body(resp), "not valid base64") != NULL,
             "expected 402 on invalid base64");
  free(resp);

  /* Wrong x402Version (1) -> 402. */
  fac_init(&fac);
  snprintf(sig_json, sizeof sig_json, "{\"x402Version\":1,\"accepted\":{},\"payload\":{}}");
  base64_encode((const unsigned char *)sig_json, strlen(sig_json), sig_b64, sizeof sig_b64, &b64_len);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, "{}", &rc, &len);
  record_row(h, "sig-wrong-version",
             rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 0 &&
             http_body(resp) != NULL && strstr(http_body(resp), "x402Version must be 2") != NULL,
             "expected 402 on x402Version != 2");
  free(resp);

  /* Wrong price amount (10000 sent to 20000 route /v1/verify-txn) -> 402. */
  fac_init(&fac);
  build_sig_for_amount("10000", sig_json, sizeof sig_json, sig_b64, sizeof sig_b64);
  resp = run_post(&h->cfg_fac, &io, "/v1/verify-txn", sig_b64, "{}", &rc, &len);
  record_row(h, "sig-wrong-amount",
             rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 0 &&
             http_body(resp) != NULL && strstr(http_body(resp), "does not match offer") != NULL,
             "expected 402 when accepted.amount mismatches route price");
  free(resp);
}

static void test_paid_check_laws(Harness *h) {
  MockFacNet fac;
  NetOps ops = fac_make_ops(&fac);
  ServeIo io = make_io(&ops, h->db_path, NULL);
  char sig_json[1024];
  char sig_b64[2048];
  char reqs[512];
  int rc = 0;
  size_t len = 0u;
  char *resp;
  int ok;

  build_sig_for_amount("10000", sig_json, sizeof sig_json, sig_b64, sizeof sig_b64);
  build_reqs_for_amount("10000", reqs, sizeof reqs);

  /* Accepted program with 1 Path law. */
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  fac_add_http(&h->arena, &fac, 200, SETTLE_OK);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64,
                  "{\"source\":\"def law : Path Size sz0 sz0 := refl\"}", &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 200 && fac.calls == 2 && fac.open_fds == 0 &&
       check_b64_header_eq(resp, "PAYMENT-RESPONSE", SETTLE_OK) &&
       http_body(resp) != NULL &&
       strstr(http_body(resp), "\"schema\":\"graft-check-v1\"") != NULL &&
       strstr(http_body(resp), "\"ok\":true") != NULL &&
       strstr(http_body(resp), "\"laws\":1") != NULL &&
       check_fac_post_sent(&fac, 0, "POST /x402/verify HTTP/1.1\r\n", sig_json, reqs) &&
       check_fac_post_sent(&fac, 1, "POST /x402/settle HTTP/1.1\r\n", sig_json, reqs);
  free(resp);
  record_row(h, "paid-check-laws-ok", ok, "check-laws ok settled flow failed");

  /* Refused program still settles and returns 200 with graft-check-v1 ok:false. */
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  fac_add_http(&h->arena, &fac, 200, SETTLE_OK);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64,
                  "{\"source\":\"axiom bad : Size\",\"kit\":false}", &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 200 && fac.calls == 2 && fac.open_fds == 0 &&
       check_b64_header_eq(resp, "PAYMENT-RESPONSE", SETTLE_OK) &&
       http_body(resp) != NULL &&
       strstr(http_body(resp), "\"schema\":\"graft-check-v1\"") != NULL &&
       strstr(http_body(resp), "\"ok\":false") != NULL &&
       strstr(http_body(resp), "\"code\":\"REFUSE_AXIOM\"") != NULL;
  free(resp);
  record_row(h, "paid-check-laws-refused", ok, "check-laws refused settled flow failed");
}

static void test_paid_verify_txn(Harness *h) {
  MockFacNet fac;
  NetOps ops = fac_make_ops(&fac);
  ServeIo io = make_io(&ops, h->db_path, NULL);
  char sig_json[1024];
  char sig_b64[2048];
  char reqs[512];
  unsigned char root_before[TREE_HASH_BYTES];
  unsigned char root_after[TREE_HASH_BYTES];
  int rc = 0;
  size_t len = 0u;
  char *resp;
  int ok;

  build_sig_for_amount("20000", sig_json, sizeof sig_json, sig_b64, sizeof sig_b64);
  build_reqs_for_amount("20000", reqs, sizeof reqs);
  ok = read_db_root(h->db_path, root_before);

  /* Valid txn dry run: 200 with apply-txn counts line, DB root UNCHANGED. */
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  fac_add_http(&h->arena, &fac, 200, SETTLE_OK);
  resp = run_post(&h->cfg_fac, &io, "/v1/verify-txn", sig_b64, h->txn_valid, &rc, &len);
  ok = ok && rc == 1 && resp != NULL && http_status(resp) == 200 && fac.calls == 2 &&
       fac.open_fds == 0 && check_b64_header_eq(resp, "PAYMENT-RESPONSE", SETTLE_OK) &&
       http_body(resp) != NULL &&
       strstr(http_body(resp), "\"verb\":\"apply-txn\"") != NULL &&
       strstr(http_body(resp), "\"repointed\":") != NULL &&
       check_fac_post_sent(&fac, 0, "POST /x402/verify HTTP/1.1\r\n", sig_json, reqs) &&
       check_fac_post_sent(&fac, 1, "POST /x402/settle HTTP/1.1\r\n", sig_json, reqs) &&
       read_db_root(h->db_path, root_after) &&
       memcmp(root_before, root_after, TREE_HASH_BYTES) == 0;
  free(resp);
  record_row(h, "paid-verify-txn-dry-run", ok, "verify-txn dry run failed or mutated DB");

  /* Tampered post_root claim: 200 with fault line, DB root still unchanged. */
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  fac_add_http(&h->arena, &fac, 200, SETTLE_OK);
  resp = run_post(&h->cfg_fac, &io, "/v1/verify-txn?kit=0", sig_b64, h->txn_bad_claim, &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 200 && fac.calls == 2 &&
       check_b64_header_eq(resp, "PAYMENT-RESPONSE", SETTLE_OK) &&
       http_body(resp) != NULL &&
       strstr(http_body(resp), "\"fault\":\"apply-txn\"") != NULL &&
       strstr(http_body(resp), "\"constraint\":\"claim mismatch\"") != NULL &&
       read_db_root(h->db_path, root_after) &&
       memcmp(root_before, root_after, TREE_HASH_BYTES) == 0;
  free(resp);
  record_row(h, "paid-verify-txn-claim-mismatch", ok, "verify-txn claim mismatch check failed");

  /* Bad query param on /v1/verify-txn -> 400 with 0 facilitator calls. */
  fac_init(&fac);
  resp = run_post(&h->cfg_fac, &io, "/v1/verify-txn?bogus=1", sig_b64, "{}", &rc, &len);
  record_row(h, "verify-txn-bad-query",
             rc == 1 && resp != NULL && http_status(resp) == 400 && fac.calls == 0,
             "expected 400 on bad query parameter");
  free(resp);
}

static void test_paid_replay_apply(Harness *h) {
  static const char REPLAY_BODY_OK[] =
    "{\"source\":\"def addOne : Nat -> Nat := fun (x : Nat) => option 0 (fun (w : AddFits x 1) => natAdd x 1 w) (addFits x 1)\\n"
    "def c0 : Nat := 0\\n\","
    "\"kit\":true,"
    "\"calls\":[{\"entry\":\"c0\",\"args\":[]},{\"entry\":\"addOne\",\"args\":[\"7\"]}]}";
  static const char REPLAY_BODY_BAD_ENTRY[] =
    "{\"source\":\"def c0 : OpPos := len Code (range cbEmpty)\\n\",\"calls\":[{\"entry\":\"missing\"}]}";
  static const char REPLAY_BODY_REFUSED[] =
    "{\"source\":\"axiom bad : Size\",\"calls\":[{\"entry\":\"bad\"}]}";
  MockFacNet fac;
  NetOps ops = fac_make_ops(&fac);
  ServeIo io = make_io(&ops, h->db_path, NULL);
  char sig_json[1024];
  char sig_b64[2048];
  char reqs[512];
  char hdr[128];
  int rc = 0;
  size_t len = 0u;
  char *resp;
  int ok;

  build_sig_for_amount("50000", sig_json, sizeof sig_json, sig_b64, sizeof sig_b64);
  build_reqs_for_amount("50000", reqs, sizeof reqs);

  /* Valid replay-apply: 200 with elfSha256, words, entries, results. */
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  fac_add_http(&h->arena, &fac, 200, SETTLE_OK);
  resp = run_post(&h->cfg_fac, &io, "/v1/replay-apply", sig_b64, REPLAY_BODY_OK, &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 200 && fac.calls == 2 && fac.open_fds == 0 &&
       check_b64_header_eq(resp, "PAYMENT-RESPONSE", SETTLE_OK) &&
       http_body(resp) != NULL &&
       strstr(http_body(resp), "\"elfSha256\":\"") != NULL &&
       strstr(http_body(resp), "\"words\":") != NULL &&
       strstr(http_body(resp), "\"entries\":2") != NULL &&
       strstr(http_body(resp), "{\"entry\":\"c0\",\"result\":\"0\"}") != NULL &&
       strstr(http_body(resp), "{\"entry\":\"addOne\",\"result\":\"8\"}") != NULL &&
       check_fac_post_sent(&fac, 0, "POST /x402/verify HTTP/1.1\r\n", sig_json, reqs) &&
       check_fac_post_sent(&fac, 1, "POST /x402/settle HTTP/1.1\r\n", sig_json, reqs);
  free(resp);
  record_row(h, "paid-replay-apply-ok", ok, "replay-apply ok settled flow failed");

  /* Unknown entry -> 400 without settling. */
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  resp = run_post(&h->cfg_fac, &io, "/v1/replay-apply", sig_b64, REPLAY_BODY_BAD_ENTRY, &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 400 && fac.calls == 1 &&
       !http_header(resp, "PAYMENT-RESPONSE", hdr, sizeof hdr);
  free(resp);
  record_row(h, "replay-apply-unknown-entry-400", ok, "expected 400 without settle on unknown entry");

  /* Program compile refusal -> 422 without settling. */
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  resp = run_post(&h->cfg_fac, &io, "/v1/replay-apply", sig_b64, REPLAY_BODY_REFUSED, &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 422 && fac.calls == 1 &&
       !http_header(resp, "PAYMENT-RESPONSE", hdr, sizeof hdr) &&
       http_body(resp) != NULL && strstr(http_body(resp), "REFUSE_AXIOM") != NULL;
  free(resp);
  record_row(h, "replay-apply-refused-422", ok, "expected 422 without settle on refused program");
}

static void test_facilitator_failures(Harness *h) {
  static const char CHECK_REQ[] = "{\"source\":\"def v : Size := sz0\"}";
  static const char BAD_JSON_HTTP[] =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 9\r\n\r\n{bad json";
  static const char BAD_SHAPE_TX[] =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 41\r\n\r\n"
    "{\"success\":true,\"network\":\"eip155:84532\"}";
  static const char BAD_SHAPE_BOOL[] =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 62\r\n\r\n"
    "{\"success\":\"yes\",\"transaction\":\"0x1\",\"network\":\"eip155:84532\"}";
  static const char BAD_SHAPE_NET[] =
    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 36\r\n\r\n"
    "{\"success\":true,\"transaction\":\"0x1\"}";
  static const char STATUS_500[] =
    "HTTP/1.1 500 Internal Server Error\r\nContent-Type: application/json\r\n"
    "Content-Length: 16\r\n\r\n{\"isValid\":true}";
  char sig_json[1024];
  char sig_b64[2048];
  char hdr[4096];
  MockFacNet fac;
  NetOps ops = fac_make_ops(&fac);
  ServeIo io = make_io(&ops, h->db_path, NULL);
  int rc = 0;
  size_t len = 0u;
  char *resp;
  int ok;

  build_sig_for_amount("10000", sig_json, sizeof sig_json, sig_b64, sizeof sig_b64);

  /* /verify isValid:false -> 402, 1 call. */
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_NO);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 1 &&
       http_header(resp, "PAYMENT-REQUIRED", hdr, sizeof hdr) &&
       !http_header(resp, "PAYMENT-RESPONSE", hdr, sizeof hdr) &&
       strstr(http_body(resp), "payment is not valid") != NULL;
  free(resp);
  record_row(h, "verify-invalid", ok, "expected 402 on isValid:false");

  /* /settle success:false -> 402 with PAYMENT-RESPONSE and body {}. */
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  fac_add_http(&h->arena, &fac, 200, SETTLE_NO);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 2 &&
       check_b64_header_eq(resp, "PAYMENT-RESPONSE", SETTLE_NO) &&
       http_body(resp) != NULL && strcmp(http_body(resp), "{}") == 0;
  free(resp);
  record_row(h, "settle-false", ok, "expected 402 with PAYMENT-RESPONSE and {}");

  /* /verify malformed JSON -> 402. */
  fac_init(&fac);
  fac_add_raw(&fac, BAD_JSON_HTTP, sizeof BAD_JSON_HTTP - 1u);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 1 &&
       strstr(http_body(resp), "no valid facilitator reply") != NULL;
  free(resp);
  record_row(h, "verify-malformed-json", ok, "expected 402 on malformed verify JSON");

  /* /settle malformed JSON -> 402. */
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  fac_add_raw(&fac, BAD_JSON_HTTP, sizeof BAD_JSON_HTTP - 1u);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 2 &&
       strstr(http_body(resp), "no valid facilitator reply") != NULL;
  free(resp);
  record_row(h, "settle-malformed-json", ok, "expected 402 on malformed settle JSON");

  /* /settle shape errors. */
  {
    static const struct {
      const char *name;
      const char *raw;
    } SHAPES[3] = {
      {"settle-missing-tx", BAD_SHAPE_TX},
      {"settle-bad-success", BAD_SHAPE_BOOL},
      {"settle-missing-net", BAD_SHAPE_NET},
    };
    size_t i;
    for (i = 0u; i < 3u; i++) {
      fac_init(&fac);
      fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
      fac_add_raw(&fac, SHAPES[i].raw, strlen(SHAPES[i].raw));
      resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
      ok = rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 2 &&
           strstr(http_body(resp), "settlement reply is malformed") != NULL;
      free(resp);
      record_row(h, SHAPES[i].name, ok, "expected 402 on malformed settle fields");
    }
  }

  /* Facilitator status 500, connect fail, timeout. */
  fac_init(&fac);
  fac_add_raw(&fac, STATUS_500, sizeof STATUS_500 - 1u);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
  record_row(h, "fac-status-500",
             rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 1,
             "expected 402 on facilitator 500");
  free(resp);

  fac_init(&fac);
  fac_add_fail_connect(&fac);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
  record_row(h, "fac-connect-fail",
             rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 1 && fac.open_fds == 0,
             "expected 402 on facilitator connect failure");
  free(resp);

  fac_init(&fac);
  fac_add_timeout(&fac);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
  record_row(h, "fac-timeout",
             rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 1 && fac.open_fds == 0,
             "expected 402 on facilitator timeout");
  free(resp);

  /* Facilitator reply body cap: 16384 OK, 16385 refused. */
  {
    char *body_ok = malloc(16385u);
    char *body_big = malloc(16386u);
    if (body_ok != NULL && body_big != NULL) {
      size_t vlen = strlen(VERIFY_OK);
      memcpy(body_ok, VERIFY_OK, vlen);
      memset(body_ok + vlen, ' ', 16384u - vlen);
      body_ok[16384u] = '\0';
      memcpy(body_big, VERIFY_OK, vlen);
      memset(body_big + vlen, ' ', 16385u - vlen);
      body_big[16385u] = '\0';

      fac_init(&fac);
      fac_add_http(&h->arena, &fac, 200, body_ok);
      fac_add_http(&h->arena, &fac, 200, SETTLE_OK);
      resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
      record_row(h, "fac-reply-cap-16384-ok",
                 rc == 1 && resp != NULL && http_status(resp) == 200 && fac.calls == 2,
                 "expected 200 at exact 16384-byte facilitator reply body");
      free(resp);

      fac_init(&fac);
      fac_add_http(&h->arena, &fac, 200, body_big);
      resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
      record_row(h, "fac-reply-cap-16385-402",
                 rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 1,
                 "expected 402 above 16384-byte facilitator reply body");
      free(resp);
    } else {
      record_row(h, "fac-reply-cap-alloc", 0, "out of memory");
    }
    free(body_ok);
    free(body_big);
  }

  /* No facilitatorUrl in config, and io.fac_ops == NULL (--stdio). */
  fac_init(&fac);
  resp = run_post(&h->cfg_nofac, &io, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
  record_row(h, "no-facilitator-cfg",
             rc == 1 && resp != NULL && http_status(resp) == 402 && fac.calls == 0 &&
             strstr(http_body(resp), "no facilitator configured") != NULL,
             "expected 402 with 0 calls when no facilitator configured");
  free(resp);

  {
    ServeIo io_null = make_io(NULL, h->db_path, NULL);
    resp = run_post(&h->cfg_fac, &io_null, "/v1/check-laws", sig_b64, CHECK_REQ, &rc, &len);
    record_row(h, "fac-ops-null",
               rc == 1 && resp != NULL && http_status(resp) == 402 &&
               strstr(http_body(resp), "no facilitator connection") != NULL,
               "expected 402 when fac_ops is NULL");
    free(resp);
  }
}

static void test_bad_requests_and_limits(Harness *h) {
  static const struct {
    const char *name;
    const char *path;
    const char *amount;
    const char *body;
  } BAD_BODIES[] = {
    {"bad-body-syntax", "/v1/check-laws", "10000", "{not json"},
    {"bad-body-array", "/v1/check-laws", "10000", "[1,2]"},
    {"check-laws-extra-key", "/v1/check-laws", "10000", "{\"source\":\"\",\"extra\":1}"},
    {"check-laws-bad-kit", "/v1/check-laws", "10000", "{\"source\":\"\",\"kit\":\"yes\"}"},
    {"replay-empty-calls", "/v1/replay-apply", "50000", "{\"source\":\"\",\"calls\":[]}"},
    {"replay-bad-arg", "/v1/replay-apply", "50000",
     "{\"source\":\"\",\"calls\":[{\"entry\":\"a\",\"args\":[\"-1\"]}]}"},
  };
  static const struct {
    const char *name;
    const char *raw;
    int shut_wr;
    int status;
  } HEAD_CASES[] = {
    {"client-read-timeout", "POST /v1/check-laws HTTP/1.1\r\nHost: localhost\r\n", 0, 408},
    {"get-body-no-wait", "GET /llms.txt HTTP/1.1\r\nContent-Length: 1\r\n\r\n", 0, 400},
    {"wrong-method-no-wait", "POST /server.json HTTP/1.1\r\nContent-Length: 1\r\n\r\n", 0, 405},
    {"te-refused", "POST /v1/check-laws HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", 1, 400},
    {"body-too-large-413", "POST /v1/check-laws HTTP/1.1\r\nContent-Length: 4194305\r\n\r\n", 0, 413},
    {"post-body-timeout", "POST /v1/check-laws HTTP/1.1\r\nContent-Length: 1\r\n\r\n", 0, 408},
  };
  MockFacNet fac;
  NetOps ops = fac_make_ops(&fac);
  ServeIo io = make_io(&ops, h->db_path, NULL);
  size_t i;

  for (i = 0u; i < sizeof BAD_BODIES / sizeof BAD_BODIES[0]; i++) {
    char sig_json[1024];
    char sig_b64[2048];
    int rc = 0;
    size_t len = 0u;
    char *resp;
    fac_init(&fac);
    build_sig_for_amount(BAD_BODIES[i].amount, sig_json, sizeof sig_json, sig_b64, sizeof sig_b64);
    resp = run_post(&h->cfg_fac, &io, BAD_BODIES[i].path, sig_b64, BAD_BODIES[i].body, &rc, &len);
    record_row(h, BAD_BODIES[i].name,
               rc == 1 && resp != NULL && http_status(resp) == 400 && fac.calls == 0,
               "expected 400 with 0 facilitator calls");
    free(resp);
  }

  for (i = 0u; i < sizeof HEAD_CASES / sizeof HEAD_CASES[0]; i++) {
    int rc = 0;
    size_t len = 0u;
    char *resp = run_raw_conn(&h->cfg_fac, &io, HEAD_CASES[i].raw, strlen(HEAD_CASES[i].raw),
                              HEAD_CASES[i].shut_wr, &rc, &len);
    record_row(h, HEAD_CASES[i].name,
               rc == 1 && resp != NULL && http_status(resp) == HEAD_CASES[i].status,
               "unexpected status on framing/timeout check");
    free(resp);
  }
}

static void test_config_refusals(Harness *h) {
  static const struct {
    const char *name;
    const char *json;
  } BAD_CFGS[] = {
    {"cfg-non-loopback-fac",
     "{\"network\":\"eip155:84532\",\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
     "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
     "\"prices\":{\"/v1/verify-txn\":\"20000\",\"/v1/check-laws\":\"10000\",\"/v1/replay-apply\":\"50000\"},"
     "\"facilitatorUrl\":\"http://example.invalid:4021\"}"},
    {"cfg-https-fac",
     "{\"network\":\"eip155:84532\",\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
     "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
     "\"prices\":{\"/v1/verify-txn\":\"20000\",\"/v1/check-laws\":\"10000\",\"/v1/replay-apply\":\"50000\"},"
     "\"facilitatorUrl\":\"https://127.0.0.1:4021\"}"},
    {"cfg-missing-route",
     "{\"network\":\"eip155:84532\",\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
     "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
     "\"prices\":{\"/v1/verify-txn\":\"20000\",\"/v1/check-laws\":\"10000\"}}"},
    {"cfg-unknown-route",
     "{\"network\":\"eip155:84532\",\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
     "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
     "\"prices\":{\"/v1/verify-txn\":\"20000\",\"/v1/check-laws\":\"10000\","
     "\"/v1/replay-apply\":\"50000\",\"/v1/extra\":\"1\"}}"},
    {"cfg-zero-price",
     "{\"network\":\"eip155:84532\",\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
     "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
     "\"prices\":{\"/v1/verify-txn\":\"0\",\"/v1/check-laws\":\"10000\",\"/v1/replay-apply\":\"50000\"}}"},
    {"cfg-frac-extra",
     "{\"network\":\"eip155:84532\",\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
     "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
     "\"prices\":{\"/v1/verify-txn\":\"20000\",\"/v1/check-laws\":\"10000\",\"/v1/replay-apply\":\"50000\"},"
     "\"extra\":{\"rate\":1.5}}"},
  };
  size_t i;
  for (i = 0u; i < sizeof BAD_CFGS / sizeof BAD_CFGS[0]; i++) {
    ServeConfig cfg;
    Diag diag;
    int parsed;
    diag_init(&diag);
    parsed = serve_config_parse(&h->arena, BAD_CFGS[i].json, strlen(BAD_CFGS[i].json), &cfg, &diag);
    record_row(h, BAD_CFGS[i].name, !parsed && diag.set && strcmp(diag.code, "USAGE") == 0,
               "malformed config was not refused with USAGE");
  }

  /* Oversized extra fails serve_check_offers with USAGE. */
  {
    char text[SERVE_HEADER_MAX_BYTES + 512u];
    char pad[7001];
    ServeConfig cfg;
    Diag diag;
    int n;
    int parsed;
    int fit;
    memset(pad, 'x', 7000u);
    pad[7000u] = '\0';
    n = snprintf(text, sizeof text,
                 "{\"network\":\"eip155:84532\",\"asset\":\"0x036CbD53842c5426634e7929541eC2318f3dCF7e\","
                 "\"payTo\":\"0x000000000000000000000000000000000000dEaD\","
                 "\"prices\":{\"/v1/verify-txn\":\"20000\",\"/v1/check-laws\":\"10000\","
                 "\"/v1/replay-apply\":\"50000\"},\"extra\":{\"v\":\"%s\"}}",
                 pad);
    diag_init(&diag);
    parsed = n > 0 && serve_config_parse(&h->arena, text, (size_t)n, &cfg, &diag);
    fit = parsed && serve_check_offers(&cfg, &diag);
    record_row(h, "cfg-offer-too-large", parsed && !fit && diag.set && strcmp(diag.code, "USAGE") == 0,
               "oversized payment offer should fail serve_check_offers");
  }
}

static void test_log(Harness *h, const char *log_path) {
  static const char GET_SERVER[] = "GET /server.json HTTP/1.1\r\nHost: localhost\r\n\r\n";
  static const char GET_404[] = "GET /no-such HTTP/1.1\r\nHost: localhost\r\n\r\n";
  static const char PARTIAL[] = "GET /llms.txt HTTP/1.1\r\n";
  static const char WANT_LOG[] =
    "{\"route\":\"/v1/check-laws\",\"status\":200,\"settled\":true}\n"
    "{\"route\":\"/v1/check-laws\",\"status\":402,\"settled\":false}\n"
    "{\"route\":\"/server.json\",\"status\":200,\"settled\":false}\n"
    "{\"route\":\"-\",\"status\":404,\"settled\":false}\n"
    "{\"route\":\"-\",\"status\":408,\"settled\":false}\n"
    "{\"route\":\"/v1/verify-txn\",\"status\":200,\"settled\":true}\n";
  char sig10_json[1024];
  char sig10_b64[2048];
  char sig20_json[1024];
  char sig20_b64[2048];
  MockFacNet fac;
  NetOps ops = fac_make_ops(&fac);
  ServeIo io;
  FILE *fp;
  int rc = 0;
  size_t len = 0u;
  char *resp;
  char *got = NULL;
  size_t got_len = 0u;
  int ok;

  build_sig_for_amount("10000", sig10_json, sizeof sig10_json, sig10_b64, sizeof sig10_b64);
  build_sig_for_amount("20000", sig20_json, sizeof sig20_json, sig20_b64, sizeof sig20_b64);

  unlink(log_path);
  io = make_io(NULL, h->db_path, NULL);
  resp = run_raw_conn(&h->cfg_fac, &io, GET_SERVER, sizeof GET_SERVER - 1u, 1, &rc, &len);
  free(resp);
  fp = fopen(log_path, "rb");
  ok = rc == 1 && fp == NULL;
  if (fp != NULL) fclose(fp);
  record_row(h, "log-null-writes-nothing", ok, "log file created when io.log is NULL");

  fp = fopen(log_path, "a");
  if (fp == NULL) {
    record_row(h, "log-jsonl-append", 0, "cannot open log path");
    return;
  }
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  fac_add_http(&h->arena, &fac, 200, SETTLE_OK);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  fac_add_http(&h->arena, &fac, 200, SETTLE_NO);
  io = make_io(&ops, h->db_path, fp);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig10_b64,
                  "{\"source\":\"def a : Size := sz0\"}", &rc, &len);
  ok = rc == 1 && resp != NULL && http_status(resp) == 200;
  free(resp);
  resp = run_post(&h->cfg_fac, &io, "/v1/check-laws", sig10_b64,
                  "{\"source\":\"def a : Size := sz0\"}", &rc, &len);
  ok = ok && rc == 1 && resp != NULL && http_status(resp) == 402;
  free(resp);
  resp = run_raw_conn(&h->cfg_fac, &io, GET_SERVER, sizeof GET_SERVER - 1u, 1, &rc, &len);
  ok = ok && rc == 1 && resp != NULL && http_status(resp) == 200;
  free(resp);
  resp = run_raw_conn(&h->cfg_fac, &io, GET_404, sizeof GET_404 - 1u, 1, &rc, &len);
  ok = ok && rc == 1 && resp != NULL && http_status(resp) == 404;
  free(resp);
  resp = run_raw_conn(&h->cfg_fac, &io, PARTIAL, sizeof PARTIAL - 1u, 0, &rc, &len);
  ok = ok && rc == 1 && resp != NULL && http_status(resp) == 408;
  free(resp);
  fclose(fp);

  /* Reopen in append mode and log a settled /v1/verify-txn?kit=0 call. */
  fp = fopen(log_path, "a");
  if (fp == NULL) {
    record_row(h, "log-jsonl-append", 0, "cannot reopen log path");
    return;
  }
  fac_init(&fac);
  fac_add_http(&h->arena, &fac, 200, VERIFY_OK);
  fac_add_http(&h->arena, &fac, 200, SETTLE_OK);
  io = make_io(&ops, h->db_path, fp);
  resp = run_post(&h->cfg_fac, &io, "/v1/verify-txn?kit=0", sig20_b64, h->txn_valid, &rc, &len);
  ok = ok && rc == 1 && resp != NULL && http_status(resp) == 200;
  free(resp);
  fclose(fp);

  ok = ok && read_entire_file(log_path, &got, &got_len) && got != NULL && strcmp(got, WANT_LOG) == 0;
  free(got);
  record_row(h, "log-jsonl-append", ok, "JSONL log lines or append mismatch");
}

int main(int argc, char **argv) {
  Harness h;
  Diag diag;
  if (argc != 3 || argv[1][0] == '\0' || argv[2][0] == '\0') {
    fputs("usage: servetool PAYLOG SCRATCH_DIR\n", stderr);
    return 2;
  }
  signal(SIGPIPE, SIG_IGN);
  memset(&h, 0, sizeof h);
  arena_init(&h.arena, TEST_ARENA_BYTES);
  diag_init(&diag);
  if (!serve_config_parse(&h.arena, CFG_WITH_FAC, sizeof CFG_WITH_FAC - 1u, &h.cfg_fac, &diag) ||
      !serve_config_parse(&h.arena, CFG_NO_FAC, sizeof CFG_NO_FAC - 1u, &h.cfg_nofac, &diag) ||
      !setup_txn_fixture(&h, argv[2])) {
    printf("FAIL serve pay init: harness setup failed\n");
    free(h.txn_valid);
    free(h.txn_bad_claim);
    arena_release(&h.arena);
    return 1;
  }
  test_macros(&h);
  test_offers_and_503(&h);
  test_xpayment_and_prechecks(&h);
  test_paid_check_laws(&h);
  test_paid_verify_txn(&h);
  test_paid_replay_apply(&h);
  test_facilitator_failures(&h);
  test_bad_requests_and_limits(&h);
  test_config_refusals(&h);
  test_log(&h, argv[1]);

  unlink(h.db_path);
  free(h.txn_valid);
  free(h.txn_bad_claim);
  arena_release(&h.arena);
  if (h.fails != 0) return 1;
  printf("serve pay: %d rows checked\n", h.rows);
  return 0;
}
