/* Deterministic fault-injected test suite for S5 host models and HTTP shims
 * (M1, M2, M3, M7, D1 to D7). Zero live network, zero sleep, zero getenv. */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/sha256.h"
#include "checker_hash.h"
#include "db/db.h"
#include "db/store.h"
#include "db/txn.h"
#include "front/check.h"
#include "front/core.h"
#include "front/front.h"
#include "model/apply.h"
#include "model/bind.h"
#include "model/embed.h"
#include "model/http.h"
#include "model/model.h"
#include "model/rewrite.h"

#define TEST_ARENA_BYTES ((size_t)64 << 20)

/* ---- Scripted in-process NetOps mock ---- */

typedef struct {
  /* Call counters (1-based on entry). */
  uint32_t gai_calls;
  uint32_t socket_calls;
  uint32_t connect_calls;
  uint32_t getsockopt_calls;
  uint32_t poll_calls;
  uint32_t send_calls;
  uint32_t recv_calls;
  uint32_t close_calls;
  int open_fds;

  /* Fault triggers (0 = disabled). */
  uint32_t fail_gai_at;
  int fail_gai_code;
  uint32_t fail_socket_at;
  int fail_socket_errno;
  int fail_setsockopt_errno;
  uint32_t fail_connect_at;
  int fail_connect_errno;
  int connect_einprogress;
  int async_so_error;
  uint32_t timeout_poll_at;
  uint32_t eagain_recv_at;
  uint32_t eagain_send_at;
  uint32_t fail_recv_at;
  int fail_recv_errno;
  uint32_t eof_recv_at;

  /* Fragmentation caps (0 = unlimited). */
  size_t max_send_chunk;
  size_t max_recv_chunk;

  /* Fake monotonic clock in ns. */
  uint64_t now_ns;
  uint64_t poll_advance_ns;

  /* Recorded request bytes and canned response bytes. */
  unsigned char sent[16384];
  size_t sent_len;
  const unsigned char *resp;
  size_t resp_len;
  size_t resp_pos;

  /* Multi-response queue for multi-def embed tests. */
  const unsigned char **resp_list;
  const size_t *resp_lens;
  uint32_t resp_count;
  uint32_t resp_idx;
  uint32_t fail_req_at;
  int fail_req_timeout;

  struct sockaddr_in fake_addr;
  struct addrinfo fake_ai;
} MockNet;

static void mock_init(MockNet *m) {
  memset(m, 0, sizeof *m);
  m->now_ns = 1000000000ULL;
  m->fake_addr.sin_family = AF_INET;
  m->fake_addr.sin_port = htons(11434u);
  m->fake_addr.sin_addr.s_addr = htonl(0x7f000001u);
  m->fake_ai.ai_family = AF_INET;
  m->fake_ai.ai_socktype = SOCK_STREAM;
  m->fake_ai.ai_protocol = IPPROTO_TCP;
  m->fake_ai.ai_addrlen = (socklen_t)sizeof m->fake_addr;
  m->fake_ai.ai_addr = (struct sockaddr *)&m->fake_addr;
  m->fake_ai.ai_next = NULL;
}

static void mock_set_resp(MockNet *m, const char *raw) {
  m->resp = (const unsigned char *)raw;
  m->resp_len = strlen(raw);
  m->resp_pos = 0u;
  m->sent_len = 0u;
}

static int mock_gai(void *ctx, const char *node, const char *service,
                    const struct addrinfo *hints, struct addrinfo **res) {
  MockNet *m = ctx;
  (void)node; (void)service; (void)hints;
  m->gai_calls++;
  m->sent_len = 0u;
  if (m->resp_count > 0u) {
    uint32_t idx = m->resp_idx < m->resp_count ? m->resp_idx : m->resp_count - 1u;
    m->resp = m->resp_list[idx];
    m->resp_len = m->resp_lens[idx];
    m->resp_pos = 0u;
    m->resp_idx++;
    if (m->fail_req_at != 0u && m->resp_idx == m->fail_req_at) {
      if (m->fail_req_timeout) {
        m->timeout_poll_at = m->poll_calls + 1u;
        m->eagain_recv_at = m->recv_calls + 1u;
      } else {
        *res = NULL;
        return EAI_NONAME;
      }
    }
  } else {
    m->resp_pos = 0u;
  }
  if (m->fail_gai_at != 0u && m->gai_calls == m->fail_gai_at) {
    *res = NULL;
    return m->fail_gai_code != 0 ? m->fail_gai_code : EAI_NONAME;
  }
  *res = &m->fake_ai;
  return 0;
}

static void mock_freeai(void *ctx, struct addrinfo *res) {
  (void)ctx; (void)res;
}

static int mock_socket(void *ctx, int domain, int type, int protocol) {
  MockNet *m = ctx;
  (void)domain; (void)type; (void)protocol;
  m->socket_calls++;
  if (m->fail_socket_at != 0u && m->socket_calls == m->fail_socket_at) {
    errno = m->fail_socket_errno != 0 ? m->fail_socket_errno : EMFILE;
    return -1;
  }
  m->open_fds++;
  return 42;
}

static int mock_fcntl(void *ctx, int fd, int cmd, int arg) {
  (void)ctx; (void)fd; (void)cmd; (void)arg;
  return 0;
}

static int mock_setsockopt(void *ctx, int fd, int level, int optname,
                           const void *optval, socklen_t optlen) {
  MockNet *m = ctx;
  (void)fd; (void)level; (void)optname; (void)optval; (void)optlen;
  if (m->fail_setsockopt_errno != 0) {
    errno = m->fail_setsockopt_errno;
    return -1;
  }
  return 0;
}

static int mock_connect(void *ctx, int fd, const struct sockaddr *addr, socklen_t addrlen) {
  MockNet *m = ctx;
  (void)fd; (void)addr; (void)addrlen;
  m->connect_calls++;
  if (m->fail_connect_at != 0u && m->connect_calls == m->fail_connect_at) {
    errno = m->fail_connect_errno != 0 ? m->fail_connect_errno : ECONNREFUSED;
    return -1;
  }
  if (m->connect_einprogress) {
    errno = EINPROGRESS;
    return -1;
  }
  return 0;
}

static int mock_getsockopt(void *ctx, int fd, int level, int optname,
                           void *optval, socklen_t *optlen) {
  MockNet *m = ctx;
  (void)fd; (void)level; (void)optname;
  m->getsockopt_calls++;
  if (optval != NULL && optlen != NULL && *optlen >= (socklen_t)sizeof(int)) {
    int e = m->async_so_error;
    memcpy(optval, &e, sizeof e);
  }
  return 0;
}

static int mock_poll(void *ctx, struct pollfd *fds, nfds_t nfds, int timeout) {
  MockNet *m = ctx;
  (void)timeout;
  m->poll_calls++;
  if (m->poll_advance_ns > 0u) m->now_ns += m->poll_advance_ns;
  if (m->timeout_poll_at != 0u && m->poll_calls >= m->timeout_poll_at) {
    m->now_ns += 60000000000ULL;
    return 0;
  }
  if (nfds > 0u && fds != NULL) fds[0].revents = fds[0].events;
  return 1;
}

static ssize_t mock_send(void *ctx, int fd, const void *buf, size_t len, int flags) {
  MockNet *m = ctx;
  size_t n = len;
  (void)fd; (void)flags;
  m->send_calls++;
  if (m->eagain_send_at != 0u && m->send_calls == m->eagain_send_at) {
    errno = EAGAIN;
    return -1;
  }
  if (m->max_send_chunk > 0u && n > m->max_send_chunk) n = m->max_send_chunk;
  if (m->sent_len < sizeof m->sent) {
    size_t room = sizeof m->sent - m->sent_len;
    size_t cp = n < room ? n : room;
    memcpy(m->sent + m->sent_len, buf, cp);
    m->sent_len += cp;
  }
  return (ssize_t)n;
}

static ssize_t mock_recv(void *ctx, int fd, void *buf, size_t len, int flags) {
  MockNet *m = ctx;
  size_t rem;
  size_t n;
  (void)fd; (void)flags;
  m->recv_calls++;
  if (m->eagain_recv_at != 0u && m->recv_calls == m->eagain_recv_at) {
    errno = EAGAIN;
    return -1;
  }
  if (m->fail_recv_at != 0u && m->recv_calls == m->fail_recv_at) {
    errno = m->fail_recv_errno != 0 ? m->fail_recv_errno : ECONNRESET;
    return -1;
  }
  if (m->eof_recv_at != 0u && m->recv_calls == m->eof_recv_at) {
    return 0;
  }
  if (m->resp == NULL || m->resp_pos >= m->resp_len) return 0;
  rem = m->resp_len - m->resp_pos;
  n = len < rem ? len : rem;
  if (m->max_recv_chunk > 0u && n > m->max_recv_chunk) n = m->max_recv_chunk;
  memcpy(buf, m->resp + m->resp_pos, n);
  m->resp_pos += n;
  return (ssize_t)n;
}

static int mock_close(void *ctx, int fd) {
  MockNet *m = ctx;
  (void)fd;
  m->close_calls++;
  m->open_fds--;
  return 0;
}

static int mock_clock_ns(void *ctx, uint64_t *ns_out) {
  MockNet *m = ctx;
  *ns_out = m->now_ns;
  return 1;
}

static NetOps mock_ops(MockNet *m) {
  NetOps o;
  o.ctx = m;
  o.sh_getaddrinfo = mock_gai;
  o.sh_freeaddrinfo = mock_freeai;
  o.sh_socket = mock_socket;
  o.sh_fcntl = mock_fcntl;
  o.sh_setsockopt = mock_setsockopt;
  o.sh_connect = mock_connect;
  o.sh_getsockopt = mock_getsockopt;
  o.sh_poll = mock_poll;
  o.sh_recv = mock_recv;
  o.sh_send = mock_send;
  o.sh_close = mock_close;
  o.sh_clock_ns = mock_clock_ns;
  return o;
}

/* ---- Test helpers ---- */

static int g_checks = 0;
static int g_fails = 0;

static void check_cond(int ok, const char *name) {
  g_checks++;
  if (!ok) {
    fprintf(stderr, "FAIL modeltool: %s\n", name);
    g_fails++;
  }
}

static void hex32(const unsigned char d[32], char out[65]) {
  static const char H[] = "0123456789abcdef";
  unsigned i;
  for (i = 0u; i < 32u; i++) {
    out[2u * i] = H[(d[i] >> 4u) & 0xfu];
    out[2u * i + 1u] = H[d[i] & 0xfu];
  }
  out[64] = '\0';
}

/* Builds a valid HTTP/1.1 200 JSON /api/embed response with 768 numbers
 * where slot A has VAL_A and slot B has VAL_B (and rest 0). */
static char *build_embed_http(const char *val0, const char *val1,
                              uint32_t dims, int chunked) {
  ModelBuf json;
  ModelBuf http;
  uint32_t i;
  char hdr[256];
  char *res;
  model_buf_init(&json, 65536u);
  (void)model_buf_append_cstr(&json, "{\"model\":\"coderank\",\"embeddings\":[[");
  for (i = 0u; i < dims; i++) {
    if (i > 0u) (void)model_buf_append_byte(&json, ',');
    if (i == 0u && val0 != NULL) (void)model_buf_append_cstr(&json, val0);
    else if (i == 1u && val1 != NULL) (void)model_buf_append_cstr(&json, val1);
    else (void)model_buf_append_cstr(&json, "0");
  }
  (void)model_buf_append_cstr(&json, "]],\"total_duration\":123}");

  model_buf_init(&http, 131072u);
  if (chunked) {
    size_t mid = json.len / 2u;
    (void)model_buf_append_cstr(&http,
                                "HTTP/1.1 100 Continue\r\n\r\n"
                                "HTTP/1.1 200 OK\r\n"
                                "Transfer-Encoding: chunked\r\n"
                                "Content-Type: application/json\r\n\r\n");
    snprintf(hdr, sizeof hdr, "%x\r\n", (unsigned)mid);
    (void)model_buf_append_cstr(&http, hdr);
    (void)model_buf_append(&http, json.data, mid);
    (void)model_buf_append_cstr(&http, "\r\n");
    snprintf(hdr, sizeof hdr, "%x;ext=1\r\n", (unsigned)(json.len - mid));
    (void)model_buf_append_cstr(&http, hdr);
    (void)model_buf_append(&http, json.data + mid, json.len - mid);
    (void)model_buf_append_cstr(&http, "\r\n0\r\nX-Trail: ok\r\n\r\n");
  } else {
    snprintf(hdr, sizeof hdr,
             "HTTP/1.1 200 OK\r\n"
             "Content-Type: application/json\r\n"
             "Content-Length: %llu\r\n\r\n",
             (unsigned long long)json.len);
    (void)model_buf_append_cstr(&http, hdr);
    (void)model_buf_append(&http, json.data, json.len);
  }
  model_buf_free(&json);
  res = (char *)http.data;
  return res;
}

static void test_templates_and_utf8(const char *root) {
  char p_embed[512];
  char p_apply[512];
  ModelTemplate te;
  ModelTemplate ta;
  unsigned char d[32];
  unsigned char mh1[32];
  unsigned char mh2[32];
  unsigned char mh3[32];
  char hex[65];
  char host[64];
  uint16_t port = 0u;
  char ubuf[2060];

  snprintf(p_embed, sizeof p_embed, "%s/models/coderankembed.prompt", root);
  snprintf(p_apply, sizeof p_apply, "%s/models/fastapply.prompt", root);

  check_cond(model_template_load(p_embed, &te) == MODEL_OK && te.len == 59u, "load coderankembed.prompt");
  sha256(te.bytes, te.len, d);
  hex32(d, hex);
  check_cond(strcmp(hex, "e64d3adb9a1dd8048a8b64ec5499edd0fd19cbdd41333555055be6e54c0599ca") == 0,
             "coderankembed.prompt sha256");

  check_cond(model_template_load(p_apply, &ta) == MODEL_OK && ta.len == 596u, "load fastapply.prompt");
  sha256(ta.bytes, ta.len, d);
  hex32(d, hex);
  check_cond(strcmp(hex, "c9efad384642559bad7ed24536aa4afcd86ad66556f0daaf13ea10f6cbc5de49") == 0,
             "fastapply.prompt sha256");

  check_cond(model_template_load("/no/such/template.prompt", &te) == MODEL_FAULT_IO, "missing template IO");
  /* Reload te after negative test overwrote it. */
  check_cond(model_template_load(p_embed, &te) == MODEL_OK, "reload embed template");

  model_hash_compute(mh1, MODEL_DEFAULT_EMBED_ID, te.bytes, te.len);
  model_hash_compute(mh2, MODEL_DEFAULT_EMBED_ID, te.bytes, te.len);
  check_cond(memcmp(mh1, mh2, 32u) == 0, "model_hash deterministic");
  model_hash_compute(mh3, "other-model", te.bytes, te.len);
  check_cond(memcmp(mh1, mh3, 32u) != 0, "model_hash sensitive to id");
  if (te.len > 0u) {
    te.bytes[0] ^= 1u;
    model_hash_compute(mh3, MODEL_DEFAULT_EMBED_ID, te.bytes, te.len);
    te.bytes[0] ^= 1u;
    check_cond(memcmp(mh1, mh3, 32u) != 0, "model_hash sensitive to template byte");
  }

  /* Endpoint parser checks. */
  check_cond(model_parse_endpoint("http://127.0.0.1:11434", host, sizeof host, &port) == MODEL_OK
             && strcmp(host, "127.0.0.1") == 0 && port == 11434u, "parse http://host:port");
  check_cond(model_parse_endpoint("localhost", host, sizeof host, &port) == MODEL_OK
             && strcmp(host, "localhost") == 0 && port == 11434u, "parse default port");
  check_cond(model_parse_endpoint("https://127.0.0.1:11434", host, sizeof host, &port) == MODEL_FAULT_IO,
             "refuse https endpoint");
  check_cond(model_parse_endpoint("127.0.0.1:0", host, sizeof host, &port) == MODEL_FAULT_IO,
             "refuse port 0");

  /* UTF-8 boundary cap at 2046 bytes: 2045 ASCII + 3-byte UTF-8 char (U+20AC: E2 82 AC). */
  memset(ubuf, 'a', 2045u);
  ubuf[2045] = (char)0xe2;
  ubuf[2046] = (char)0x82;
  ubuf[2047] = (char)0xac;
  ubuf[2048] = 'z';
  check_cond(model_utf8_cap(ubuf, 2049u, MODEL_EMBED_INPUT_CAP) == 2045u, "utf8 cap avoids splitting 3-byte char");
  ubuf[2044] = (char)0xc3;
  ubuf[2045] = (char)0xa9;
  check_cond(model_utf8_cap(ubuf, 2046u, MODEL_EMBED_INPUT_CAP) == 2046u, "utf8 cap keeps complete 2-byte char");

  model_template_free(&te);
  model_template_free(&ta);
}

static void test_embed_faults_and_quantize(const char *root) {
  char p_embed[512];
  ModelTemplate te;
  EmbedConfig cfg;
  EmbedResult res;
  MockNet mn;
  NetOps ops;
  char *http_ok;
  char *http_chunk;
  char *http_bad_dim;
  char *http_nan;
  char *http_inf;
  char *http_ninf;
  char *http_exp_over;
  char *http_null;
  char *http_str;
  char *http_tiny;

  snprintf(p_embed, sizeof p_embed, "%s/models/coderankembed.prompt", root);
  check_cond(model_template_load(p_embed, &te) == MODEL_OK, "embed test template");
  memset(&cfg, 0, sizeof cfg);
  cfg.host = "127.0.0.1";
  cfg.port = 11434u;
  cfg.model_id = MODEL_DEFAULT_EMBED_ID;
  cfg.tpl = &te;
  cfg.timeout_ms = 5000u;

  /* 1. DNS fail */
  mock_init(&mn);
  mn.fail_gai_at = 1u;
  mn.fail_gai_code = EAI_NONAME;
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "def x : Unit := unit", 20u, &res) == MODEL_FAULT_DNS
             && mn.open_fds == 0, "embed DNS fail");

  /* 2. Connect refused (immediate) */
  mock_init(&mn);
  mn.fail_connect_at = 1u;
  mn.fail_connect_errno = ECONNREFUSED;
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "def x : Unit := unit", 20u, &res) == MODEL_FAULT_CONNECT
             && mn.open_fds == 0, "embed connect refused");

  /* 3. Connect refused (async EINPROGRESS + getsockopt SO_ERROR) */
  mock_init(&mn);
  mn.connect_einprogress = 1;
  mn.async_so_error = ECONNREFUSED;
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "def x : Unit := unit", 20u, &res) == MODEL_FAULT_CONNECT
             && mn.getsockopt_calls == 1u && mn.open_fds == 0, "embed async connect refused");

  /* 4. Socket EMFILE -> MODEL_FAULT_IO */
  mock_init(&mn);
  mn.fail_socket_at = 1u;
  mn.fail_socket_errno = EMFILE;
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "def x : Unit := unit", 20u, &res) == MODEL_FAULT_IO
             && mn.open_fds == 0, "embed socket EMFILE");

  /* 5. Timeout via poll advancing fake clock past deadline */
  mock_init(&mn);
  mn.eagain_recv_at = 1u;
  mn.timeout_poll_at = 1u;
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "def x : Unit := unit", 20u, &res) == MODEL_FAULT_TIMEOUT
             && mn.open_fds == 0, "embed timeout");

  /* 6. Premature EOF / reset -> MODEL_FAULT_CLOSED */
  mock_init(&mn);
  mock_set_resp(&mn, "HTTP/1.1 200 OK\r\nContent-Length: 500\r\n\r\n{\"embeddings\":");
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_CLOSED
             && mn.open_fds == 0, "embed early EOF");

  mock_init(&mn);
  mn.fail_recv_at = 1u;
  mn.fail_recv_errno = ECONNRESET;
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_CLOSED
             && mn.open_fds == 0, "embed ECONNRESET");

  /* 7. HTTP 500 */
  mock_init(&mn);
  mock_set_resp(&mn, "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 5\r\n\r\nerror");
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_HTTP_STATUS
             && res.http_status == 500u && mn.open_fds == 0, "embed HTTP 500");

  /* 8. Bad HTTP response head & response cap overflow */
  mock_init(&mn);
  mock_set_resp(&mn, "NOT_HTTP/1.1 200 OK\r\n\r\n");
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_RESPONSE
             && mn.open_fds == 0, "embed bad HTTP head");

  http_ok = build_embed_http("3.0", "4.0", 768u, 0);
  mock_init(&mn);
  mock_set_resp(&mn, http_ok);
  cfg.resp_cap = 64u;
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_OVER
             && mn.open_fds == 0, "embed response over cap");
  cfg.resp_cap = 0u;

  /* 9. Partial recv (3 bytes/call) + EAGAIN + short send + chunked + 100 Continue + [3, 4] exact L2 */
  http_chunk = build_embed_http("3.0", "4.0", 768u, 1);
  mock_init(&mn);
  mock_set_resp(&mn, http_chunk);
  mn.connect_einprogress = 1;
  mn.max_send_chunk = 13u;
  mn.max_recv_chunk = 3u;
  mn.eagain_send_at = 2u;
  mn.eagain_recv_at = 5u;
  ops = mock_ops(&mn);
  check_cond(model_embed_query(&ops, &cfg, "find code", 9u, &res) == MODEL_OK
             && mn.open_fds == 0 && mn.recv_calls > 100u && mn.send_calls > 5u,
             "embed partial recv + chunked + query");
  check_cond(res.comps[0] == 19660 && res.comps[1] == 26214 && res.comps[2] == 0,
             "embed exact L2 [3,4] -> [19660, 26214]");
  /* Verify query prefix from coderankembed.prompt was sent. */
  mn.sent[mn.sent_len < sizeof mn.sent ? mn.sent_len : sizeof mn.sent - 1u] = '\0';
  check_cond(strstr((const char *)mn.sent, "Represent this query for searching relevant code: find code") != NULL,
             "embed query prefix in request");

  /* Verify exact pack/unpack round-trip. */
  {
    int16_t back[EMBED_DIMS];
    embed_vec_unpack(res.blob, back);
    check_cond(memcmp(back, res.comps, sizeof back) == 0, "embed pack/unpack round-trip");
  }

  /* 10. Tiny numbers [-1e-6, 1e-6, 0, ...] normalize cleanly without float underflow. */
  http_tiny = build_embed_http("-0.000001", "1e-6", 768u, 0);
  mock_init(&mn);
  mock_set_resp(&mn, http_tiny);
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "tiny", 4u, &res) == MODEL_OK
             && res.comps[0] == -23170 && res.comps[1] == 23170 && res.comps[2] == 0,
             "embed tiny exponent L2 normalize");

  /* 11. Bad JSON */
  mock_init(&mn);
  mock_set_resp(&mn, "HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\n{bad json");
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_JSON, "embed bad JSON");

  mock_init(&mn);
  mock_set_resp(&mn, "HTTP/1.1 200 OK\r\nContent-Length: 16\r\n\r\n{\"other\":[1,2,3]}");
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_JSON, "embed missing embeddings key");

  /* 12. Wrong dimension (0, 767 and 769) and legacy /api/embeddings format */
  mock_init(&mn);
  mock_set_resp(&mn, "HTTP/1.1 200 OK\r\nContent-Length: 17\r\n\r\n{\"embeddings\":[]}");
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_DIMS, "embed empty embeddings list");

  http_bad_dim = build_embed_http("1", "0", 0u, 0);
  mock_init(&mn);
  mock_set_resp(&mn, http_bad_dim);
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_DIMS, "embed wrong dim 0");
  free(http_bad_dim);

  http_bad_dim = build_embed_http("1", "0", 767u, 0);
  mock_init(&mn);
  mock_set_resp(&mn, http_bad_dim);
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_DIMS, "embed wrong dim 767");
  free(http_bad_dim);

  http_bad_dim = build_embed_http("1", "0", 769u, 0);
  mock_init(&mn);
  mock_set_resp(&mn, http_bad_dim);
  ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_DIMS, "embed wrong dim 769");
  free(http_bad_dim);

  /* Legacy /api/embeddings single "embedding" array shape. */
  {
    ModelBuf leg;
    uint32_t k;
    int16_t comps[EMBED_DIMS];
    unsigned char blob[EMBED_VEC_BYTES];
    model_buf_init(&leg, 32768u);
    (void)model_buf_append_cstr(&leg, "{\"embedding\":[1");
    for (k = 1u; k < EMBED_DIMS; k++) (void)model_buf_append_cstr(&leg, ",0");
    (void)model_buf_append_cstr(&leg, "]}");
    check_cond(embed_parse_response(leg.data, leg.len, comps, blob) == MODEL_OK
               && comps[0] == 32767 && comps[1] == 0,
               "embed legacy embedding key");
    model_buf_free(&leg);
  }

  /* 13. NaN, Infinity, -Infinity, 1e400, null, string -> MODEL_FAULT_BAD_NUMBER */
  http_nan = build_embed_http("NaN", "0", 768u, 0);
  mock_init(&mn); mock_set_resp(&mn, http_nan); ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_NUMBER, "embed NaN refused");

  http_inf = build_embed_http("Infinity", "0", 768u, 0);
  mock_init(&mn); mock_set_resp(&mn, http_inf); ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_NUMBER, "embed Infinity refused");

  http_ninf = build_embed_http("-Infinity", "0", 768u, 0);
  mock_init(&mn); mock_set_resp(&mn, http_ninf); ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_NUMBER, "embed -Infinity refused");

  http_exp_over = build_embed_http("1e400", "0", 768u, 0);
  mock_init(&mn); mock_set_resp(&mn, http_exp_over); ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_NUMBER, "embed 1e400 refused");

  http_null = build_embed_http("null", "0", 768u, 0);
  mock_init(&mn); mock_set_resp(&mn, http_null); ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_NUMBER, "embed null refused");

  http_str = build_embed_http("\"0.5\"", "0", 768u, 0);
  mock_init(&mn); mock_set_resp(&mn, http_str); ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &cfg, "x", 1u, &res) == MODEL_FAULT_BAD_NUMBER, "embed string refused");

  free(http_ok);
  free(http_chunk);
  free(http_tiny);
  free(http_nan);
  free(http_inf);
  free(http_ninf);
  free(http_exp_over);
  free(http_null);
  free(http_str);
  model_template_free(&te);
}

static char *wrap_generate_http(const char *resp_json_literal) {
  ModelBuf body;
  ModelBuf http;
  char hdr[256];
  model_buf_init(&body, 65536u);
  (void)model_buf_append_cstr(&body, "{\"model\":\"fastapply\",\"response\":");
  (void)model_buf_append_cstr(&body, resp_json_literal);
  (void)model_buf_append_cstr(&body, ",\"done\":true}");
  model_buf_init(&http, 65536u);
  snprintf(hdr, sizeof hdr,
           "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %llu\r\n\r\n",
           (unsigned long long)body.len);
  (void)model_buf_append_cstr(&http, hdr);
  (void)model_buf_append(&http, body.data, body.len);
  model_buf_free(&body);
  return (char *)http.data;
}

static void test_apply_faults_and_l2(const char *root) {
  char p_apply[512];
  ModelTemplate ta;
  ApplyConfig cfg;
  ApplyInput in;
  ApplyResult res;
  MockNet mn;
  NetOps ops;
  const char *orig = "def a : Unit := unit\ndef b : Unit := unit\ndef c : Unit := unit\n";
  const char *snip = "def b : Unit := (fun (x : Unit) => x) unit";
  const char *want = "def a : Unit := unit\ndef b : Unit := (fun (x : Unit) => x) unit\ndef c : Unit := unit\n";
  char *http_raw;

  snprintf(p_apply, sizeof p_apply, "%s/models/fastapply.prompt", root);
  check_cond(model_template_load(p_apply, &ta) == MODEL_OK, "apply test template");
  memset(&cfg, 0, sizeof cfg);
  cfg.host = "127.0.0.1";
  cfg.port = 11434u;
  cfg.model_id = MODEL_DEFAULT_APPLY_ID;
  cfg.tpl = &ta;
  cfg.timeout_ms = 5000u;

  /* phi selects line 2 ("def b : Unit := unit", offset 21, len 20). */
  in.orig = orig;
  in.orig_len = strlen(orig);
  in.phi_off = 21u;
  in.phi_len = 20u;
  in.snippet = snip;
  in.snippet_len = strlen(snip);

  /* 1. Valid apply output (with Go/Ollama \u003c/\u003e tag escaping) -> MODEL accepted */
  http_raw = wrap_generate_http(
      "\"\\u003cupdated-code\\u003edef a : Unit := unit\\ndef b : Unit := (fun (x : Unit) => x) unit\\ndef c : Unit := unit\\n\\u003c/updated-code\\u003e\"");
  mock_init(&mn);
  mock_set_resp(&mn, http_raw);
  mn.max_recv_chunk = 5u;
  ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_MODEL
             && res.check == APPLY_CHECK_OK
             && res.fault == MODEL_OK
             && res.code_len == strlen(want)
             && strcmp(res.code, want) == 0
             && mn.open_fds == 0,
             "apply valid candidate accepted");
  /* Confirm ChatML prompt tags were sent in /api/generate request. */
  mn.sent[mn.sent_len < sizeof mn.sent ? mn.sent_len : sizeof mn.sent - 1u] = '\0';
  check_cond(strstr((const char *)mn.sent, "POST /api/generate HTTP/1.1") != NULL
             && strstr((const char *)mn.sent, "\\\"raw\\\":true") == NULL
             && strstr((const char *)mn.sent, "\"raw\":true") != NULL
             && strstr((const char *)mn.sent, "<|im_start|>assistant") != NULL,
             "apply ChatML raw generate request");
  apply_result_free(&res);
  free(http_raw);

  /* 2. Bad apply output corrupting outside phi -> SPLICE fallback (OFF_PHI) */
  http_raw = wrap_generate_http(
      "\"<updated-code>def a_CORRUPT : Unit := unit\\ndef b : Unit := (fun (x : Unit) => x) unit\\ndef c : Unit := unit\\n</updated-code>\"");
  mock_init(&mn);
  mock_set_resp(&mn, http_raw);
  ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_SPLICE
             && res.check == APPLY_CHECK_OFF_PHI
             && res.fault == MODEL_OK
             && strcmp(res.code, want) == 0
             && mn.open_fds == 0,
             "apply bad off-phi -> splice fallback");
  apply_result_free(&res);
  free(http_raw);

  /* 3. Bad apply output corrupting inside phi -> SPLICE fallback (ON_PHI) */
  http_raw = wrap_generate_http(
      "\"<updated-code>def a : Unit := unit\\ndef b : Unit := WRONG\\ndef c : Unit := unit\\n</updated-code>\"");
  mock_init(&mn);
  mock_set_resp(&mn, http_raw);
  ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_SPLICE
             && res.check == APPLY_CHECK_ON_PHI
             && res.fault == MODEL_OK
             && strcmp(res.code, want) == 0,
             "apply bad on-phi -> splice fallback");
  apply_result_free(&res);
  free(http_raw);

  /* 4. Missing / unclosed / reversed <updated-code> tags -> SPLICE fallback (BAD_TAGS) */
  http_raw = wrap_generate_http("\"def a : Unit := unit\\n\"");
  mock_init(&mn);
  mock_set_resp(&mn, http_raw);
  ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_SPLICE
             && res.check == APPLY_CHECK_TRANSPORT
             && res.fault == MODEL_FAULT_BAD_TAGS
             && strcmp(res.code, want) == 0,
             "apply missing tags -> splice fallback");
  apply_result_free(&res);
  free(http_raw);

  http_raw = wrap_generate_http("\"<updated-code>def a : Unit := unit\\n\"");
  mock_init(&mn); mock_set_resp(&mn, http_raw); ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_SPLICE
             && res.fault == MODEL_FAULT_BAD_TAGS
             && strcmp(res.code, want) == 0,
             "apply unclosed tag -> splice fallback");
  apply_result_free(&res);
  free(http_raw);

  http_raw = wrap_generate_http("\"</updated-code><updated-code>x\"");
  mock_init(&mn); mock_set_resp(&mn, http_raw); ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_SPLICE
             && res.fault == MODEL_FAULT_BAD_TAGS
             && strcmp(res.code, want) == 0,
             "apply reversed tags -> splice fallback");
  apply_result_free(&res);
  free(http_raw);

  /* 5. Transport & JSON faults (DNS, connect refused, timeout, HTTP 500, bad JSON) -> SPLICE */
  mock_init(&mn);
  mn.fail_gai_at = 1u;
  mn.fail_gai_code = EAI_NONAME;
  ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_SPLICE
             && res.check == APPLY_CHECK_TRANSPORT
             && res.fault == MODEL_FAULT_DNS
             && strcmp(res.code, want) == 0
             && mn.open_fds == 0,
             "apply DNS fail -> splice fallback");
  apply_result_free(&res);

  mock_init(&mn);
  mn.fail_connect_at = 1u;
  mn.fail_connect_errno = ECONNREFUSED;
  ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_SPLICE
             && res.check == APPLY_CHECK_TRANSPORT
             && res.fault == MODEL_FAULT_CONNECT
             && strcmp(res.code, want) == 0
             && mn.open_fds == 0,
             "apply connect refused -> splice fallback");
  apply_result_free(&res);

  mock_init(&mn);
  mn.eagain_recv_at = 1u;
  mn.timeout_poll_at = 1u;
  ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_SPLICE
             && res.check == APPLY_CHECK_TRANSPORT
             && res.fault == MODEL_FAULT_TIMEOUT
             && strcmp(res.code, want) == 0
             && mn.open_fds == 0,
             "apply timeout -> splice fallback");
  apply_result_free(&res);

  mock_init(&mn);
  mock_set_resp(&mn, "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\n\r\n");
  ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_SPLICE
             && res.check == APPLY_CHECK_TRANSPORT
             && res.fault == MODEL_FAULT_HTTP_STATUS
             && strcmp(res.code, want) == 0,
             "apply HTTP 500 -> splice fallback");
  apply_result_free(&res);

  mock_init(&mn);
  mock_set_resp(&mn, "HTTP/1.1 200 OK\r\nContent-Length: 8\r\n\r\n{badjson");
  ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &cfg, &in, &res) == 1
             && res.source == APPLY_SRC_SPLICE
             && res.check == APPLY_CHECK_TRANSPORT
             && res.fault == MODEL_FAULT_BAD_JSON
             && strcmp(res.code, want) == 0,
             "apply bad JSON -> splice fallback");
  apply_result_free(&res);

  model_template_free(&ta);
}

static void test_review_regressions(void) {
  MockNet mn;
  NetOps ops;
  EmbedConfig ecfg;
  EmbedResult eres;
  ApplyConfig acfg;
  ApplyInput in;
  ApplyResult ares;
  ModelTemplate tpl;
  char host[64] = {0};
  uint16_t port = 0u;
  char *http = build_embed_http("3", "4", EMBED_DIMS, 0);

  memset(&ecfg, 0, sizeof ecfg);
  ecfg.host = "127.0.0.1";
  ecfg.port = 11434u;
  http[strlen(http) - 1u] = ',';
  mock_init(&mn); mock_set_resp(&mn, http); ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &ecfg, "x", 1u, &eres) == MODEL_FAULT_BAD_JSON
             && mn.open_fds == 0, "embed refuses object truncated after comma");
  http[strlen(http) - 1u] = '}';

  check_cond(model_parse_endpoint("http://[::1]:11434", host, sizeof host, &port) == MODEL_OK,
             "parse IPv6 endpoint");
  ecfg.host = host;
  ecfg.port = port;
  mock_init(&mn); mock_set_resp(&mn, http); ops = mock_ops(&mn);
  check_cond(model_embed_doc(&ops, &ecfg, "x", 1u, &eres) == MODEL_OK
             && strstr((const char *)mn.sent, "\r\nHost: [::1]:11434\r\n") != NULL,
             "IPv6 request brackets Host address");

#ifdef SO_NOSIGPIPE
  mock_init(&mn); mock_set_resp(&mn, http); ops = mock_ops(&mn);
  mn.fail_setsockopt_errno = EIO;
  check_cond(model_embed_doc(&ops, &ecfg, "x", 1u, &eres) == MODEL_FAULT_IO
             && mn.send_calls == 0u && mn.open_fds == 0,
             "SIGPIPE setup failure closes socket before send");
#endif
  free(http);

  tpl.bytes = (unsigned char *)"{{code}}{{update}}";
  tpl.len = strlen((const char *)tpl.bytes);
  memset(&acfg, 0, sizeof acfg);
  acfg.host = "127.0.0.1";
  acfg.port = 11434u;
  acfg.tpl = &tpl;
  in.orig = "abc"; in.orig_len = 3u;
  in.phi_off = 1u; in.phi_len = 1u;
  in.snippet = "X"; in.snippet_len = 1u;
  http = wrap_generate_http("\"<updated-code>aXc</updated-code>\"");
  http[strlen(http) - 1u] = ',';
  mock_init(&mn); mock_set_resp(&mn, http); ops = mock_ops(&mn);
  check_cond(model_apply(&ops, &acfg, &in, &ares) == 1
             && ares.source == APPLY_SRC_SPLICE && ares.fault == MODEL_FAULT_BAD_JSON
             && strcmp(ares.code, "aXc") == 0 && mn.open_fds == 0,
             "apply refuses object truncated after comma");
  apply_result_free(&ares);
  free(http);

  {
    static const char SNIPPET[] = {'X', '\0', 'Y'};
    char json[64] = {0};
    FILE *sink = tmpfile();
    in.snippet = SNIPPET;
    in.snippet_len = sizeof SNIPPET;
    check_cond(model_apply(NULL, NULL, &in, &ares) == 1 && ares.code_len == 5u,
               "apply splice preserves embedded NUL byte");
    if (sink != NULL) {
      store_json_bytes(sink, ares.code, ares.code_len);
      rewind(sink);
      (void)fread(json, 1u, sizeof json - 1u, sink);
      fclose(sink);
    }
    check_cond(strcmp(json, "\"aX\\u0000Yc\"") == 0,
               "apply JSON preserves bytes after embedded NUL");
    apply_result_free(&ares);
  }
}

static void test_vectors_store_and_embed_lookup(const char *root, const char *db_path) {
  static const char PROG[] =
      "def sz1 : Size := szS sz0\n"
      "def sz2 : Size := szS sz1\n"
      "def a0 : Code := codeAtom sz0\n"
      "def a1 : Code := codeAtom sz1\n"
      "def a2 : Code := codeAtom sz2\n"
      "def seqLeft : Code := codeNode (codeNode a0 a1) a2\n"
      "def seqRight : Code := codeNode a0 (codeNode a1 a2)\n"
      "def vLeft : Vec := embed seqLeft\n"
      "def vRight : Vec := embed seqRight\n"
      "def vUnstored : Vec := embed (codeNode a2 a0)\n";
  char p_embed[512];
  ModelTemplate te;
  unsigned char model_hash[TREE_HASH_BYTES];
  Arena arena;
  Diag diag;
  DeclList decls;
  Machine m;
  EmbedConfig cfg;
  MockNet mn;
  NetOps ops;
  char *http_vec;
  const unsigned char *rlist[1];
  size_t rlens[1];
  StoreVector *items = NULL;
  uint32_t count = 0u;
  unsigned char fhash[TREE_HASH_BYTES];
  const char *fname = NULL;
  ModelFault mf = MODEL_OK;
  sqlite3 *db = NULL;
  DbFault dbf = DB_FAULT_OK;
  StoreVectors vecs;
  FILE *sink;
  char stub_left[4096];
  char stub_unstored[4096];
  char db_left[4096];
  char db_right[4096];
  char db_unstored[4096];
  EmbedStoreIndex idx;
  unsigned char got_blob[STORE_VEC_BYTES];
  int found = 0;

  snprintf(p_embed, sizeof p_embed, "%s/models/coderankembed.prompt", root);
  check_cond(model_template_load(p_embed, &te) == MODEL_OK, "store test template");
  model_hash_compute(model_hash, MODEL_DEFAULT_EMBED_ID, te.bytes, te.len);

  arena_init(&arena, TEST_ARENA_BYTES);
  diag_init(&diag);
  check_cond(front_load(&arena, "s5.lang", PROG, strlen(PROG), &decls, &diag)
             && check_program(&arena, &decls, &m, &diag, CHECK_GUEST),
             "store test program checks");
  check_cond(m.embed_lookup == NULL, "check_program keeps embed_lookup NULL");

  /* Capture S4 stub outputs before binding DB. */
  {
    uint32_t dL = 0u, dU = 0u, i;
    for (i = 0u; i < m.def_count; i++) {
      if (strcmp(m.defs[i].name, "vLeft") == 0) dL = i;
      if (strcmp(m.defs[i].name, "vUnstored") == 0) dU = i;
    }
    check_cond(value_print(&m, NULL, 0u, def_value(&m, dL), stub_left, sizeof stub_left)
               && value_print(&m, NULL, 0u, def_value(&m, dU), stub_unstored, sizeof stub_unstored),
               "print S4 stub vectors");
  }

  memset(&cfg, 0, sizeof cfg);
  cfg.host = "127.0.0.1";
  cfg.port = 11434u;
  cfg.model_id = MODEL_DEFAULT_EMBED_ID;
  cfg.tpl = &te;
  cfg.timeout_ms = 5000u;

  http_vec = build_embed_http("3.0", "4.0", 768u, 0);
  rlist[0] = (const unsigned char *)http_vec;
  rlens[0] = strlen(http_vec);

  /* Fault mid-batch: must refuse cleanly BEFORE DB write, returning exact fault. */
  mock_init(&mn);
  mn.resp_list = rlist;
  mn.resp_lens = rlens;
  mn.resp_count = 1u;
  mn.fail_req_at = 3u;
  mn.fail_req_timeout = 1;
  ops = mock_ops(&mn);
  check_cond(!model_embed_machine(&ops, &cfg, &m, CHECK_GUEST, &arena,
                                  &items, &count, fhash, &fname, &mf)
             && mf == MODEL_FAULT_TIMEOUT && items == NULL && mn.open_fds == 0,
             "embed_machine refuses on mid-batch timeout");

  /* Full batch success: compute all vectors before BEGIN IMMEDIATE, then add in 1 txn. */
  mock_init(&mn);
  mn.resp_list = rlist;
  mn.resp_lens = rlens;
  mn.resp_count = 1u;
  ops = mock_ops(&mn);
  check_cond(model_embed_machine(&ops, &cfg, &m, CHECK_GUEST, &arena,
                                 &items, &count, fhash, &fname, &mf)
             && mf == MODEL_OK && count == 10u && mn.open_fds == 0,
             "embed_machine computes all 10 vectors");

  check_cond(db_open_fault(&db, db_path, DB_OPEN_WRITE, &dbf) == DB_OK, "open test db");
  memset(&vecs, 0, sizeof vecs);
  memcpy(vecs.model_hash, model_hash, TREE_HASH_BYTES);
  vecs.items = items;
  vecs.count = count;
  sink = fopen("/dev/null", "wb");
  check_cond(sink != NULL
             && store_add_vectors(db, "s5", &m, CHECKER_HASH, &vecs, NULL, NULL, sink) == 0,
             "store_add_vectors commits defs + vectors atomically");
  if (sink != NULL) fclose(sink);

  /* Verify vectors table round-trip and FK check. */
  check_cond(store_vector_get(db, items[0].def_hash, model_hash, got_blob, &found) == SQLITE_OK
             && found == 1
             && memcmp(got_blob, items[0].vec, STORE_VEC_BYTES) == 0,
             "vectors round-trip exact 1536 bytes");
  {
    unsigned char fake_def[TREE_HASH_BYTES];
    memset(fake_def, 0xaa, sizeof fake_def);
    check_cond(store_vector_put(db, fake_def, model_hash, items[0].vec) != SQLITE_OK,
               "vectors FK refuses unknown def_hash");
  }

  /* Bind read-only EmbedStoreIndex to Machine and verify embed lookup + L1 + fallback. */
  check_cond(embed_store_build(db, &m, model_hash, &idx, &dbf) == 1 && idx.count >= 4u,
             "embed_store_build loads Code vectors");
  embed_store_attach(&m, &idx);
  {
    uint32_t dL = 0u, dR = 0u, dU = 0u, i;
    int16_t comps[EMBED_DIMS];
    char want_stored[4096];
    for (i = 0u; i < m.def_count; i++) {
      if (strcmp(m.defs[i].name, "vLeft") == 0) dL = i;
      if (strcmp(m.defs[i].name, "vRight") == 0) dR = i;
      if (strcmp(m.defs[i].name, "vUnstored") == 0) dU = i;
    }
    check_cond(value_print(&m, NULL, 0u, def_value(&m, dL), db_left, sizeof db_left)
               && value_print(&m, NULL, 0u, def_value(&m, dR), db_right, sizeof db_right)
               && value_print(&m, NULL, 0u, def_value(&m, dU), db_unstored, sizeof db_unstored),
               "print store-backed eval vectors");
    check_cond(strcmp(db_left, stub_left) != 0, "stored embed overrides S4 stub");
    check_cond(strcmp(db_left, db_right) == 0, "stored embed preserves L1 codeAssoc");
    check_cond(strcmp(db_unstored, stub_unstored) == 0, "missing row falls back to S4 stub");

    /* Confirm first 64-bit word of printed vecBits encodes [19660, 26214, 0, 0]:
     * 19660 = 0x4ccc (low 16 bits), 26214 = 0x6666 (bits 16..31) -> word 0 = 0000000066664ccc. */
    embed_vec_unpack(items[0].vec, comps);
    check_cond(comps[0] == 19660 && comps[1] == 26214, "stored blob unpacks [19660, 26214]");
    snprintf(want_stored, sizeof want_stored, "vecBits v0000000066664ccc");
    check_cond(strncmp(db_left, want_stored, strlen(want_stored)) == 0,
               "eval vecBits word 0 matches packed stored vector");
  }

  embed_store_free(&idx);
  free(items);
  free(http_vec);
  db_close(db);
  arena_release(&arena);
  model_template_free(&te);
}

typedef struct {
  const char *ns;
  const char *name;
  unsigned char alt_hash[TREE_HASH_BYTES];
} StaleHookCtx;

static int mutate_target_hook(void *ctx, sqlite3 *db) {
  StaleHookCtx *c = ctx;
  sqlite3_stmt *st = NULL;
  int rc = sqlite3_prepare_v2(
      db, "UPDATE names SET hash = ?1 WHERE namespace = ?2 AND name = ?3",
      -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, c->alt_hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 2, c->ns, -1, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_bind_text(st, 3, c->name, -1, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  sqlite3_finalize(st);
  return rc == SQLITE_DONE ? 0 : 1;
}

static int run_rewrite_capture(const NetOps *ops, const RewriteRequest *req,
                               const char *out_path,
                               char *buf, size_t buf_cap) {
  Arena local_arena;
  FILE *f = fopen(out_path, "wb+");
  int rc;
  size_t n;
  if (buf_cap > 0u) buf[0] = '\0';
  if (f == NULL) return -1;
  arena_init(&local_arena, TEST_ARENA_BYTES);
  rc = model_rewrite_run(ops, req, &local_arena, f);
  arena_release(&local_arena);
  fflush(f);
  rewind(f);
  n = fread(buf, 1u, buf_cap - 1u, f);
  buf[n] = '\0';
  fclose(f);
  return rc;
}

static int query_def_kind(sqlite3 *db, const unsigned char hash[TREE_HASH_BYTES],
                          char out[32]) {
  sqlite3_stmt *st = NULL;
  int rc;
  out[0] = '\0';
  rc = sqlite3_prepare_v2(db, "SELECT kind FROM defs WHERE hash = ?1", -1, &st, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_step(st);
  if (rc == SQLITE_ROW && sqlite3_column_text(st, 0) != NULL) {
    snprintf(out, 32u, "%s", (const char *)sqlite3_column_text(st, 0));
    sqlite3_finalize(st);
    return 1;
  }
  sqlite3_finalize(st);
  return 0;
}

static int query_law_ok(sqlite3 *db, const unsigned char hash[TREE_HASH_BYTES]) {
  sqlite3_stmt *st = NULL;
  int rc = sqlite3_prepare_v2(
      db,
      "SELECT 1 FROM checks WHERE hash = ?1 AND checker_hash = ?2"
      " AND kind = 'law' AND verdict = 'ok' AND cost >= 1",
      -1, &st, NULL);
  int ok = 0;
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 1, hash, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK) rc = sqlite3_bind_blob(st, 2, CHECKER_HASH, (int)TREE_HASH_BYTES, SQLITE_STATIC);
  if (rc == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) ok = 1;
  sqlite3_finalize(st);
  return ok;
}

static void test_rewrite_with_mocks(const char *root, const char *db_path) {
  static const char BASE_PROG[] =
      "def sz1 : Size := szS sz0\n"
      "def sz2 : Size := szS sz1\n"
      "def a0 : Code := codeAtom sz0\n"
      "def a1 : Code := codeAtom sz1\n"
      "def a2 : Code := codeAtom sz2\n"
      "def target : Code := codeNode (codeNode a0 a1) a2\n"
      "def wrap : Code := codeNode target a0\n"
      "def lawL1 : Path Vec (embed target) (embed (codeNode a0 (codeNode a1 a2))) := fun (i : I) => embed target\n"
      "def eqRef : Path Code (codeNode (codeNode a0 a1) a2) (codeNode a0 (codeNode a1 a2)) := fun (i : I) => codeAssoc a0 a1 a2 i\n"
      "def rotK : Kind -> Kind := fun (k : Kind) => fold typeKind testKind termKind k\n"
      "def unrotK : Kind -> Kind := fun (k : Kind) => fold testKind termKind typeKind k\n"
      "def rotUnrot : (k : Kind) -> Path Kind (rotK (unrotK k)) k := fun (k : Kind) => elim (fun (x : Kind) => Path Kind (rotK (unrotK x)) x) refl refl refl k\n"
      "def unrotRot : (k : Kind) -> Path Kind (unrotK (rotK k)) k := fun (k : Kind) => elim (fun (x : Kind) => Path Kind (unrotK (rotK x)) x) refl refl refl k\n"
      "def eqKind : Equiv Kind Kind := isoToEquiv Kind Kind rotK unrotK rotUnrot unrotRot\n"
      "def uaKind : Path (Type 0) Kind Kind := ua Kind Kind eqKind\n";
  static const char PROP_GOOD[] = "def target : Code := codeNode a0 (codeNode a1 a2)\n";
  static const char PROP_BACK[] = "def target : Code := codeNode (codeNode a0 a1) a2\n";
  static const char PROP_LAW_BAD[] = "def target : Code := codeAtom sz2\n";
  static const char PROP_TYPE_BAD[] = "def target : Size := sz0\n";
  static const char PROP_UNRETRIEVED[] = "def a0 : Code := codeLeaf\n";

  char s6_db[512];
  char out_path[512];
  char p_embed[512];
  char p_apply[512];
  char outbuf[4096];
  ModelTemplate te;
  unsigned char model_hash[TREE_HASH_BYTES];
  Arena arena;
  Diag diag;
  DeclList decls;
  Machine m;
  sqlite3 *db = NULL;
  DbFault dbf = DB_FAULT_OK;
  MockNet mn;
  NetOps ops;
  EmbedConfig ecfg;
  StoreVector *items = NULL;
  uint32_t count = 0u;
  StoreVectors vecs;
  unsigned char fhash[TREE_HASH_BYTES];
  const char *fname = "";
  ModelFault mf = MODEL_OK;
  char *http_emb;
  char *http_good;
  char *http_bad_on;
  char *http_bad_off;
  const unsigned char *rlist[2];
  size_t rlens[2];
  unsigned char h_target0[TREE_HASH_BYTES];
  unsigned char h_target1[TREE_HASH_BYTES];
  unsigned char h_target2[TREE_HASH_BYTES];
  unsigned char h_wrap1[TREE_HASH_BYTES];
  unsigned char h_law1[TREE_HASH_BYTES];
  unsigned char h_a0[TREE_HASH_BYTES];
  unsigned char h_eq1[TREE_HASH_BYTES];
  unsigned char h_eq2[TREE_HASH_BYTES];
  unsigned char h_eq3[TREE_HASH_BYTES];
  unsigned char vec_buf[STORE_VEC_BYTES];
  char kbuf[32];
  int found = 0;
  FILE *sink;

  /* Direct public apply_splice check (F6). */
  {
    ApplyInput in;
    ApplyResult res;
    const char *orig = "def x : Code := codeLeaf\n";
    const char *snip = "codeAtom sz0";
    memset(&in, 0, sizeof in);
    in.orig = orig;
    in.orig_len = strlen(orig);
    in.phi_off = 16u;
    in.phi_len = 8u;
    in.snippet = snip;
    in.snippet_len = strlen(snip);
    check_cond(apply_splice(&in, &res) == 1
               && res.source == APPLY_SRC_SPLICE
               && res.check == APPLY_CHECK_OK
               && res.fault == MODEL_OK
               && res.code != NULL
               && strcmp(res.code, "def x : Code := codeAtom sz0\n") == 0,
               "apply_splice builds L2-checked deterministic splice");
    apply_result_free(&res);
  }

  snprintf(s6_db, sizeof s6_db, "%s.s6", db_path);
  snprintf(out_path, sizeof out_path, "%s.s6.out", db_path);
  snprintf(p_embed, sizeof p_embed, "%s/models/coderankembed.prompt", root);
  snprintf(p_apply, sizeof p_apply, "%s/models/fastapply.prompt", root);
  remove(s6_db);
  remove(out_path);

  check_cond(model_template_load(p_embed, &te) == MODEL_OK, "s6 embed template");
  model_hash_compute(model_hash, MODEL_DEFAULT_EMBED_ID, te.bytes, te.len);

  arena_init(&arena, TEST_ARENA_BYTES);
  diag_init(&diag);
  check_cond(front_load(&arena, "rw.lang", BASE_PROG, strlen(BASE_PROG), &decls, &diag)
             && check_program(&arena, &decls, &m, &diag, CHECK_GUEST),
             "s6 base rewrite program checks");

  http_emb = build_embed_http("0.0", "1.0", 768u, 0);
  rlist[0] = (const unsigned char *)http_emb;
  rlens[0] = strlen(http_emb);
  mock_init(&mn);
  mn.resp_list = rlist;
  mn.resp_lens = rlens;
  mn.resp_count = 1u;
  ops = mock_ops(&mn);
  memset(&ecfg, 0, sizeof ecfg);
  ecfg.host = "127.0.0.1";
  ecfg.port = 11434u;
  ecfg.model_id = MODEL_DEFAULT_EMBED_ID;
  ecfg.tpl = &te;
  ecfg.timeout_ms = 5000u;
  check_cond(model_embed_machine(&ops, &ecfg, &m, CHECK_GUEST, &arena,
                                 &items, &count, fhash, &fname, &mf)
             && mf == MODEL_OK && count == 15u,
             "s6 embed base program");

  check_cond(db_open_fault(&db, s6_db, DB_OPEN_WRITE, &dbf) == DB_OK, "s6 open db");
  memset(&vecs, 0, sizeof vecs);
  memcpy(vecs.model_hash, model_hash, TREE_HASH_BYTES);
  vecs.items = items;
  vecs.count = count;
  sink = fopen("/dev/null", "wb");
  check_cond(sink != NULL
             && store_add_vectors(db, "rw", &m, CHECKER_HASH, &vecs, NULL, NULL, sink) == 0,
             "s6 seed add_vectors");
  if (sink != NULL) fclose(sink);
  free(items);
  items = NULL;

  /* Verify L5 defs.kind = 'equiv' on all three shapes (Path Code, Equiv, ua). */
  check_cond(store_lookup_name(db, "rw", "eqRef", h_eq1, &found) == SQLITE_OK && found
             && query_def_kind(db, h_eq1, kbuf) && strcmp(kbuf, "equiv") == 0,
             "s6 Path Code stored as kind=equiv");
  check_cond(store_lookup_name(db, "rw", "eqKind", h_eq2, &found) == SQLITE_OK && found
             && query_def_kind(db, h_eq2, kbuf) && strcmp(kbuf, "equiv") == 0,
             "s6 Equiv A B stored as kind=equiv");
  check_cond(store_lookup_name(db, "rw", "uaKind", h_eq3, &found) == SQLITE_OK && found
             && query_def_kind(db, h_eq3, kbuf) && strcmp(kbuf, "equiv") == 0,
             "s6 ua Glue path stored as kind=equiv");
  check_cond(store_lookup_name(db, "rw", "target", h_target0, &found) == SQLITE_OK && found
             && query_def_kind(db, h_target0, kbuf) && strcmp(kbuf, "term") == 0,
             "s6 ordinary Code def stored as kind=term");
  check_cond(store_lookup_name(db, "rw", "a0", h_a0, &found) == SQLITE_OK && found,
             "s6 lookup a0");

  /* Give target a unique axis-0 vector so --query target --k 1 selects only target. */
  {
    int16_t comps[EMBED_DIMS];
    memset(comps, 0, sizeof comps);
    comps[0] = 20000;
    embed_vec_pack(comps, vec_buf);
    check_cond(store_vector_put(db, h_target0, model_hash, vec_buf) == SQLITE_OK,
               "s6 pin target query vector");
  }

  /* 1. FastApply accepted candidate + --embed-url atomic commit. */
  http_good = wrap_generate_http(
      "\"<updated-code>def target : Code := codeNode a0 (codeNode a1 a2)\\n</updated-code>\"");
  rlist[0] = (const unsigned char *)http_good;
  rlens[0] = strlen(http_good);
  rlist[1] = (const unsigned char *)http_emb;
  rlens[1] = strlen(http_emb);
  mock_init(&mn);
  mn.resp_list = rlist;
  mn.resp_lens = rlens;
  mn.resp_count = 2u;
  ops = mock_ops(&mn);
  {
    RewriteRequest req;
    int rrc;
    memset(&req, 0, sizeof req);
    req.db = db;
    req.ns = "rw";
    req.prog_path = "rw.lang";
    req.proposal_text = PROP_GOOD;
    req.proposal_len = strlen(PROP_GOOD);
    req.query_name = "target";
    req.k = 1u;
    req.mode = CHECK_GUEST;
    req.checker_hash = CHECKER_HASH;
    req.apply_url = "http://127.0.0.1:11434";
    req.apply_template = p_apply;
    req.embed_url = "http://127.0.0.1:11434";
    req.embed_template = p_embed;
    rrc = run_rewrite_capture(&ops, &req, out_path, outbuf, sizeof outbuf);
    check_cond(rrc == 0
               && strstr(outbuf, "\"verb\":\"rewrite\"") != NULL
               && strstr(outbuf, "\"laws\":") != NULL
               && strstr(outbuf, "\"vectors\":3") != NULL
               && mn.open_fds == 0,
               "s6 rewrite FastApply accepted + embed-url commits");
  }
  check_cond(store_lookup_name(db, "rw", "target", h_target1, &found) == SQLITE_OK && found
             && memcmp(h_target1, h_target0, TREE_HASH_BYTES) != 0
             && query_law_ok(db, h_target1),
             "s6 rewrite updates target hash and writes law check row");
  check_cond(store_lookup_name(db, "rw", "wrap", h_wrap1, &found) == SQLITE_OK && found
             && query_law_ok(db, h_wrap1)
             && store_vector_get(db, h_wrap1, model_hash, vec_buf, &found) == SQLITE_OK && found,
             "s6 rewrite rehashes wrap with law check and stored vector");
  check_cond(store_lookup_name(db, "rw", "lawL1", h_law1, &found) == SQLITE_OK && found
             && query_law_ok(db, h_law1),
             "s6 rewrite rechecks lawL1 and writes law check row");
  check_cond(store_vector_get(db, h_law1, model_hash, vec_buf, &found) == SQLITE_OK && found,
             "s6 rewrite embeds rechecked law at its new hash");
  check_cond(store_vector_get(db, h_target1, model_hash, vec_buf, &found) == SQLITE_OK && found,
             "s6 rewrite stores vector for new target hash");

  /* Re-pin target1 axis-0 vector so subsequent queries select target cleanly. */
  {
    int16_t comps[EMBED_DIMS];
    memset(comps, 0, sizeof comps);
    comps[0] = 20000;
    embed_vec_pack(comps, vec_buf);
    check_cond(store_vector_put(db, h_target1, model_hash, vec_buf) == SQLITE_OK,
               "s6 pin target1 query vector");
  }

  /* 2. FastApply L2-violating candidate (on-phi bad) falls back to splice and commits. */
  http_bad_on = wrap_generate_http(
      "\"<updated-code>def target : Code := codeAtom sz2\\n</updated-code>\"");
  http_bad_off = wrap_generate_http(
      "\"<updated-code>def HACKED : Code := codeNode (codeNode a0 a1) a2\\n</updated-code>\"");
  mock_init(&mn);
  mock_set_resp(&mn, http_bad_on);
  ops = mock_ops(&mn);
  {
    RewriteRequest req;
    int rrc;
    memset(&req, 0, sizeof req);
    req.db = db;
    req.ns = "rw";
    req.prog_path = "rw.lang";
    req.proposal_text = PROP_BACK;
    req.proposal_len = strlen(PROP_BACK);
    req.query_name = "target";
    req.k = 1u;
    req.mode = CHECK_GUEST;
    req.checker_hash = CHECKER_HASH;
    req.apply_url = "http://127.0.0.1:11434";
    req.apply_template = p_apply;
    req.embed_template = p_embed;
    rrc = run_rewrite_capture(&ops, &req, out_path, outbuf, sizeof outbuf);
    check_cond(rrc == 0 && strstr(outbuf, "\"verb\":\"rewrite\"") != NULL && mn.open_fds == 0,
               "s6 rewrite L2-bad candidate falls back to splice and commits");
  }
  check_cond(store_lookup_name(db, "rw", "target", h_target2, &found) == SQLITE_OK && found
             && memcmp(h_target2, h_target0, TREE_HASH_BYTES) == 0,
             "s6 splice fallback restores original seqLeft hash");

  /* Also verify off-phi violation triggers splice fallback. */
  mock_init(&mn);
  mock_set_resp(&mn, http_bad_off);
  ops = mock_ops(&mn);
  {
    RewriteRequest req;
    int rrc;
    memset(&req, 0, sizeof req);
    req.db = db;
    req.ns = "rw";
    req.prog_path = "rw.lang";
    req.proposal_text = PROP_GOOD;
    req.proposal_len = strlen(PROP_GOOD);
    req.query_name = "target";
    req.k = 1u;
    req.mode = CHECK_GUEST;
    req.checker_hash = CHECKER_HASH;
    req.apply_url = "http://127.0.0.1:11434";
    req.apply_template = p_apply;
    req.embed_template = p_embed;
    rrc = run_rewrite_capture(&ops, &req, out_path, outbuf, sizeof outbuf);
    check_cond(rrc == 0 && strstr(outbuf, "\"verb\":\"rewrite\"") != NULL && mn.open_fds == 0,
               "s6 rewrite off-phi bad candidate falls back to splice and commits");
  }

  /* 3. Law violation rollback: breaks lawL1 (re-check PATH_END -> kind law). */
  {
    RewriteRequest req;
    unsigned char h_after[TREE_HASH_BYTES];
    int rrc;
    memset(&req, 0, sizeof req);
    req.db = db;
    req.ns = "rw";
    req.prog_path = "rw.lang";
    req.proposal_text = PROP_LAW_BAD;
    req.proposal_len = strlen(PROP_LAW_BAD);
    req.query_name = "target";
    req.k = 1u;
    req.mode = CHECK_GUEST;
    req.checker_hash = CHECKER_HASH;
    req.embed_template = p_embed;
    rrc = run_rewrite_capture(NULL, &req, out_path, outbuf, sizeof outbuf);
    check_cond(rrc == 1
               && strstr(outbuf, "\"fault\":\"rewrite\"") != NULL
               && strstr(outbuf, "\"name\":\"lawL1\"") != NULL
               && strstr(outbuf, "\"kind\":\"law\"") != NULL
               && store_lookup_name(db, "rw", "target", h_after, &found) == SQLITE_OK && found
               && memcmp(h_after, h_target1, TREE_HASH_BYTES) == 0,
               "s6 law violation rolls back with kind=law naming lawL1");
  }

  /* 4. Type-breaking rewrite without dependent update rolls back with type constraint. */
  {
    RewriteRequest req;
    unsigned char h_after[TREE_HASH_BYTES];
    int rrc;
    memset(&req, 0, sizeof req);
    req.db = db;
    req.ns = "rw";
    req.prog_path = "rw.lang";
    req.proposal_text = PROP_TYPE_BAD;
    req.proposal_len = strlen(PROP_TYPE_BAD);
    req.query_name = "target";
    req.k = 1u;
    req.mode = CHECK_GUEST;
    req.checker_hash = CHECKER_HASH;
    req.embed_template = p_embed;
    rrc = run_rewrite_capture(NULL, &req, out_path, outbuf, sizeof outbuf);
    check_cond(rrc == 1
               && strstr(outbuf, "\"kind\":\"type constraint\"") != NULL
               && strstr(outbuf, "type change with dependents:") != NULL
               && store_lookup_name(db, "rw", "target", h_after, &found) == SQLITE_OK && found
               && memcmp(h_after, h_target1, TREE_HASH_BYTES) == 0,
               "s6 type-breaking rewrite refuses and rolls back");
  }

  /* 5. Proposal name not in top-k set refuses with not retrieved. */
  {
    RewriteRequest req;
    int rrc;
    memset(&req, 0, sizeof req);
    req.db = db;
    req.ns = "rw";
    req.prog_path = "rw.lang";
    req.proposal_text = PROP_UNRETRIEVED;
    req.proposal_len = strlen(PROP_UNRETRIEVED);
    req.query_name = "target";
    req.k = 1u;
    req.mode = CHECK_GUEST;
    req.checker_hash = CHECKER_HASH;
    req.embed_template = p_embed;
    rrc = run_rewrite_capture(NULL, &req, out_path, outbuf, sizeof outbuf);
    check_cond(rrc == 1
               && strstr(outbuf, "\"name\":\"a0\"") != NULL
               && strstr(outbuf, "\"constraint\":\"not retrieved\"") != NULL
               && strstr(outbuf, "\"kind\":\"definition\"") != NULL,
               "s6 unretrieved proposal name refused");
  }

  /* A concurrent context update must survive the refused rewrite. */
  {
    RewriteRequest req;
    StaleHookCtx hctx;
    unsigned char h_after[TREE_HASH_BYTES];
    int rrc;
    hctx.ns = "rw";
    hctx.name = "eqRef";
    memcpy(hctx.alt_hash, h_a0, TREE_HASH_BYTES);
    memset(&req, 0, sizeof req);
    req.db = db;
    req.ns = "rw";
    req.prog_path = "rw.lang";
    req.proposal_text = PROP_BACK;
    req.proposal_len = strlen(PROP_BACK);
    req.query_name = "target";
    req.k = 1u;
    req.mode = CHECK_GUEST;
    req.checker_hash = CHECKER_HASH;
    req.embed_template = p_embed;
    req.before_commit = mutate_target_hook;
    req.before_commit_ctx = &hctx;
    rrc = run_rewrite_capture(NULL, &req, out_path, outbuf, sizeof outbuf);
    check_cond(rrc == 1 && strstr(outbuf, "\"kind\":\"db\"") != NULL
               && store_lookup_name(db, "rw", "eqRef", h_after, &found) == SQLITE_OK && found
               && memcmp(h_after, h_a0, TREE_HASH_BYTES) == 0,
               "s6 concurrent context update survives rewrite refusal");
    memcpy(hctx.alt_hash, h_eq1, TREE_HASH_BYTES);
    check_cond(mutate_target_hook(&hctx, db) == 0, "s6 restore context after concurrency check");
  }

  /* 6. TOCTOU stale target inside BEGIN IMMEDIATE refuses with stale target. */
  {
    RewriteRequest req;
    StaleHookCtx hctx;
    int rrc;
    hctx.ns = "rw";
    hctx.name = "target";
    memcpy(hctx.alt_hash, h_a0, TREE_HASH_BYTES);
    memset(&req, 0, sizeof req);
    req.db = db;
    req.ns = "rw";
    req.prog_path = "rw.lang";
    req.proposal_text = PROP_BACK;
    req.proposal_len = strlen(PROP_BACK);
    req.query_name = "target";
    req.k = 1u;
    req.mode = CHECK_GUEST;
    req.checker_hash = CHECKER_HASH;
    req.embed_template = p_embed;
    req.before_commit = mutate_target_hook;
    req.before_commit_ctx = &hctx;
    rrc = run_rewrite_capture(NULL, &req, out_path, outbuf, sizeof outbuf);
    check_cond(rrc == 1
               && strstr(outbuf, "\"constraint\":\"stale target\"") != NULL
               && strstr(outbuf, "\"kind\":\"db\"") != NULL,
               "s6 TOCTOU stale target detected inside BEGIN IMMEDIATE");
  }

  free(http_emb);
  free(http_good);
  free(http_bad_on);
  free(http_bad_off);
  db_close(db);
  remove(s6_db);
  remove(out_path);
  arena_release(&arena);
  model_template_free(&te);
}

static int run_apply_txn_capture(const TxnApplyRequest *req,
                                 const char *out_path, char *outbuf, size_t outcap) {
  Arena a;
  FILE *f;
  size_t n = 0u;
  int rc;
  outbuf[0] = '\0';
  f = fopen(out_path, "wb");
  if (f == NULL) return -1;
  arena_init(&a, TEST_ARENA_BYTES);
  rc = txn_apply_run(req, &a, f);
  arena_release(&a);
  fclose(f);
  f = fopen(out_path, "rb");
  if (f != NULL) {
    n = fread(outbuf, 1u, outcap - 1u, f);
    fclose(f);
  }
  outbuf[n] = '\0';
  return rc;
}

static int replace_first_cstr(const char *src, const char *needle, const char *repl,
                              char *dst, size_t dst_cap) {
  const char *p = strstr(src, needle);
  size_t pre;
  size_t nlen;
  size_t rlen;
  size_t tail;
  if (p == NULL) return 0;
  pre = (size_t)(p - src);
  nlen = strlen(needle);
  rlen = strlen(repl);
  tail = strlen(p + nlen);
  if (pre + rlen + tail + 1u > dst_cap) return 0;
  memcpy(dst, src, pre);
  memcpy(dst + pre, repl, rlen);
  memcpy(dst + pre + rlen, p + nlen, tail + 1u);
  return 1;
}

static int read_file_all(const char *path, char *buf, size_t cap, size_t *len_out) {
  FILE *f = fopen(path, "rb");
  size_t n;
  if (f == NULL) return 0;
  n = fread(buf, 1u, cap - 1u, f);
  fclose(f);
  buf[n] = '\0';
  if (len_out != NULL) *len_out = n;
  return 1;
}

static void test_txn_emit_and_apply(const char *root, const char *db_path) {
  static const char BASE_PROG[] =
      "def sz1 : Size := szS sz0\n"
      "def sz2 : Size := szS sz1\n"
      "def a0 : Code := codeAtom sz0\n"
      "def a1 : Code := codeAtom sz1\n"
      "def a2 : Code := codeAtom sz2\n"
      "def target : Code := codeNode (codeNode a0 a1) a2\n"
      "def wrap : Code := codeNode target a0\n"
      "def lawL1 : Path Vec (embed target) (embed (codeNode a0 (codeNode a1 a2))) := fun (i : I) => embed target\n";
  static const char PROP_GOOD[] = "def target : Code := codeNode a0 (codeNode a1 a2)\n";
  static const char PROP_NOOP[] = "def target : Code := codeNode (codeNode a0 a1) a2\n";
  char s7_db[512];
  char out_path[512];
  char txn_path1[512];
  char txn_path2[512];
  char txn_noop[512];
  char p_embed[512];
  char outbuf[8192];
  char txn1[16384];
  char txn2[16384];
  char tampered[16384];
  size_t txn1_len = 0u;
  size_t txn2_len = 0u;
  ModelTemplate te;
  unsigned char model_hash[TREE_HASH_BYTES];
  unsigned char root0[TREE_HASH_BYTES];
  unsigned char root_now[TREE_HASH_BYTES];
  unsigned char h_target0[TREE_HASH_BYTES];
  unsigned char h_target1[TREE_HASH_BYTES];
  unsigned char h_wrap1[TREE_HASH_BYTES];
  unsigned char h_law1[TREE_HASH_BYTES];
  unsigned char h_a0[TREE_HASH_BYTES];
  unsigned char vec_buf[STORE_VEC_BYTES];
  int16_t comps[EMBED_DIMS];
  Arena arena;
  DeclList decls;
  Machine m;
  Diag diag;
  sqlite3 *db = NULL;
  DbFault dbf = DB_FAULT_CORRUPT;
  FILE *sink;
  int found = 0;

  snprintf(s7_db, sizeof s7_db, "%s.s7", db_path);
  snprintf(out_path, sizeof out_path, "%s.s7.out", db_path);
  snprintf(txn_path1, sizeof txn_path1, "%s.s7.1.txn", db_path);
  snprintf(txn_path2, sizeof txn_path2, "%s.s7.2.txn", db_path);
  snprintf(txn_noop, sizeof txn_noop, "%s.s7.noop.txn", db_path);
  snprintf(p_embed, sizeof p_embed, "%s/models/coderankembed.prompt", root);
  remove(s7_db);
  remove(out_path);
  remove(txn_path1);
  remove(txn_path2);
  remove(txn_noop);

  check_cond(model_template_load(p_embed, &te) == MODEL_OK, "s7 embed template");
  model_hash_compute(model_hash, MODEL_DEFAULT_EMBED_ID, te.bytes, te.len);

  arena_init(&arena, TEST_ARENA_BYTES);
  diag_init(&diag);
  check_cond(front_load(&arena, "rw.lang", BASE_PROG, strlen(BASE_PROG), &decls, &diag)
             && check_program(&arena, &decls, &m, &diag, CHECK_GUEST),
             "s7 base program checks");
  check_cond(db_open_fault(&db, s7_db, DB_OPEN_WRITE, &dbf) == DB_OK, "s7 open db");
  sink = fopen("/dev/null", "wb");
  check_cond(sink != NULL && store_add(db, "rw", &m, CHECKER_HASH, NULL, NULL, sink) == 0,
             "s7 seed add");
  if (sink != NULL) fclose(sink);
  check_cond(store_lookup_name(db, "rw", "target", h_target0, &found) == SQLITE_OK && found
             && store_lookup_name(db, "rw", "a0", h_a0, &found) == SQLITE_OK && found,
             "s7 lookup base hashes");
  memset(comps, 0, sizeof comps);
  comps[0] = 20000;
  embed_vec_pack(comps, vec_buf);
  check_cond(store_vector_put(db, h_target0, model_hash, vec_buf) == SQLITE_OK,
             "s7 seed target vector");
  check_cond(store_root_hash(db, root0) == SQLITE_OK, "s7 base root hash");

  /* 1. Dry-run --txn emit writes deterministic graft-lang/txn/v1 and leaves DB unchanged. */
  {
    RewriteRequest req;
    int rrc1;
    int rrc2;
    memset(&req, 0, sizeof req);
    req.db = db;
    req.ns = "rw";
    req.prog_path = "rw.lang";
    req.proposal_text = PROP_GOOD;
    req.proposal_len = strlen(PROP_GOOD);
    req.query_name = "target";
    req.k = 1u;
    req.mode = CHECK_GUEST;
    req.checker_hash = CHECKER_HASH;
    req.embed_template = p_embed;
    req.txn_out_path = txn_path1;
    rrc1 = run_rewrite_capture(NULL, &req, out_path, outbuf, sizeof outbuf);
    req.txn_out_path = txn_path2;
    rrc2 = run_rewrite_capture(NULL, &req, out_path, outbuf, sizeof outbuf);
    check_cond(rrc1 == 0 && rrc2 == 0
               && read_file_all(txn_path1, txn1, sizeof txn1, &txn1_len)
               && read_file_all(txn_path2, txn2, sizeof txn2, &txn2_len)
               && txn1_len == txn2_len && memcmp(txn1, txn2, txn1_len) == 0
               && strstr(txn1, "{\"schema\":\"graft-lang/txn/v1\",\"checker_hash\":\"") == txn1
               && store_root_hash(db, root_now) == SQLITE_OK
               && memcmp(root_now, root0, TREE_HASH_BYTES) == 0,
               "s7 --txn dry run deterministic bytes and DB unchanged");
  }

  /* 2. No-op proposal (0 repoints) refused with empty transaction and writes no file. */
  {
    RewriteRequest req;
    FILE *probe;
    int rrc;
    memset(&req, 0, sizeof req);
    req.db = db;
    req.ns = "rw";
    req.prog_path = "rw.lang";
    req.proposal_text = PROP_NOOP;
    req.proposal_len = strlen(PROP_NOOP);
    req.query_name = "target";
    req.k = 1u;
    req.mode = CHECK_GUEST;
    req.checker_hash = CHECKER_HASH;
    req.embed_template = p_embed;
    req.txn_out_path = txn_noop;
    rrc = run_rewrite_capture(NULL, &req, out_path, outbuf, sizeof outbuf);
    probe = fopen(txn_noop, "rb");
    if (probe != NULL) fclose(probe);
    check_cond(rrc == 1 && probe == NULL
               && strstr(outbuf, "\"constraint\":\"empty transaction\"") != NULL
               && strstr(outbuf, "\"kind\":\"txn\"") != NULL
               && store_root_hash(db, root_now) == SQLITE_OK
               && memcmp(root_now, root0, TREE_HASH_BYTES) == 0,
               "s7 --txn refuses 0-repoint rewrite with empty transaction");
  }

  /* 3. Malformed, truncated, schema, checker_hash, empty repoints, claim mismatch,
   *    law verdict, law failure, type failure, and TOCTOU rollbacks. */
  {
    TxnApplyRequest areq;
    int arc;

    /* Malformed JSON */
    memset(&areq, 0, sizeof areq);
    areq.db = db;
    areq.txn_path = "bad.txn";
    areq.txn_bytes = "{not json}";
    areq.txn_len = strlen(areq.txn_bytes);
    areq.mode = CHECK_GUEST;
    areq.checker_hash = CHECKER_HASH;
    arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
    check_cond(arc == 1 && strstr(outbuf, "\"constraint\":\"malformed\"") != NULL
               && strstr(outbuf, "\"kind\":\"txn\"") != NULL,
               "s7 apply-txn refuses malformed JSON");

    /* Truncated JSON (cut mid-document) */
    areq.txn_bytes = txn1;
    areq.txn_len = txn1_len / 2u;
    arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
    check_cond(arc == 1 && strstr(outbuf, "\"constraint\":\"truncated\"") != NULL
               && strstr(outbuf, "\"kind\":\"txn\"") != NULL,
               "s7 apply-txn refuses truncated JSON");

    /* Empty input is truncated */
    areq.txn_bytes = "";
    areq.txn_len = 0u;
    arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
    check_cond(arc == 1 && strstr(outbuf, "\"constraint\":\"truncated\"") != NULL
               && strstr(outbuf, "\"kind\":\"txn\"") != NULL,
               "s7 apply-txn refuses empty input as truncated");

    /* Wrong schema */
    check_cond(replace_first_cstr(txn1, "graft-lang/txn/v1", "graft-lang/txn/v2",
                                  tampered, sizeof tampered), "s7 tamper schema");
    areq.txn_bytes = tampered;
    areq.txn_len = strlen(tampered);
    arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
    check_cond(arc == 1 && strstr(outbuf, "\"constraint\":\"schema\"") != NULL
               && strstr(outbuf, "\"kind\":\"txn\"") != NULL,
               "s7 apply-txn refuses unknown schema");

    /* Wrong checker_hash */
    {
      const char *ch_pos = strstr(txn1, "\"checker_hash\":\"");
      check_cond(ch_pos != NULL, "s7 locate checker_hash");
      memcpy(tampered, txn1, txn1_len + 1u);
      if (ch_pos != NULL) {
        size_t off = (size_t)(ch_pos - txn1) + 16u;
        tampered[off] = tampered[off] == '0' ? '1' : '0';
      }
      areq.txn_bytes = tampered;
      areq.txn_len = txn1_len;
      arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
      check_cond(arc == 1 && strstr(outbuf, "\"constraint\":\"checker hash\"") != NULL
                 && strstr(outbuf, "\"kind\":\"txn\"") != NULL,
                 "s7 apply-txn refuses mismatched checker_hash");
    }

    /* Empty repoints array */
    {
      const char *rp_start = strstr(txn1, "\"repoints\":[");
      const char *rp_end = rp_start != NULL ? strstr(rp_start, "],\"post_root\"") : NULL;
      check_cond(rp_start != NULL && rp_end != NULL, "s7 locate repoints");
      if (rp_start != NULL && rp_end != NULL) {
        size_t pre = (size_t)(rp_start - txn1) + 12u;
        memcpy(tampered, txn1, pre);
        strcpy(tampered + pre, rp_end);
        areq.txn_bytes = tampered;
        areq.txn_len = strlen(tampered);
        arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
        check_cond(arc == 1 && strstr(outbuf, "\"constraint\":\"empty transaction\"") != NULL
                   && strstr(outbuf, "\"kind\":\"txn\"") != NULL,
                   "s7 apply-txn refuses 0-repoint document");
      }
    }

    /* Claim mismatch on post_root */
    {
      const char *pr_pos = strstr(txn1, "\"post_root\":\"");
      check_cond(pr_pos != NULL, "s7 locate post_root");
      memcpy(tampered, txn1, txn1_len + 1u);
      if (pr_pos != NULL) {
        size_t off = (size_t)(pr_pos - txn1) + 13u;
        tampered[off] = tampered[off] == '0' ? '1' : '0';
      }
      areq.txn_bytes = tampered;
      areq.txn_len = txn1_len;
      arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
      check_cond(arc == 1 && strstr(outbuf, "\"constraint\":\"claim mismatch\"") != NULL
                 && strstr(outbuf, "\"kind\":\"txn\"") != NULL,
                 "s7 apply-txn refuses post_root claim mismatch");
    }

    /* Claim mismatch on counts */
    check_cond(replace_first_cstr(txn1, "\"repointed\":", "\"repointed\":9",
                                  tampered, sizeof tampered), "s7 tamper counts");
    areq.txn_bytes = tampered;
    areq.txn_len = strlen(tampered);
    arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
    check_cond(arc == 1 && strstr(outbuf, "\"constraint\":\"claim mismatch\"") != NULL
               && strstr(outbuf, "\"kind\":\"txn\"") != NULL,
               "s7 apply-txn refuses counts claim mismatch");

    /* Tampered law verdict */
    check_cond(replace_first_cstr(txn1, "\"verdict\":\"ok\"", "\"verdict\":\"fail\"",
                                  tampered, sizeof tampered), "s7 tamper verdict");
    areq.txn_bytes = tampered;
    areq.txn_len = strlen(tampered);
    arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
    check_cond(arc == 1 && strstr(outbuf, "\"kind\":\"law\"") != NULL,
               "s7 apply-txn refuses non-ok law verdict");

    /* Tampered def text breaking dependent law lawL1 */
    check_cond(replace_first_cstr(txn1, "codeNode a0 (codeNode a1 a2)", "codeAtom sz2",
                                  tampered, sizeof tampered), "s7 tamper def for law");
    areq.txn_bytes = tampered;
    areq.txn_len = strlen(tampered);
    arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
    check_cond(arc == 1 && strstr(outbuf, "\"name\":\"lawL1\"") != NULL
               && strstr(outbuf, "\"kind\":\"law\"") != NULL,
               "s7 apply-txn rolls back on dependent law violation");

    /* Tampered def text breaking type constraint */
    check_cond(replace_first_cstr(txn1, "def target : Code := codeNode a0 (codeNode a1 a2)",
                                  "def target : Size := sz0",
                                  tampered, sizeof tampered), "s7 tamper def for type");
    areq.txn_bytes = tampered;
    areq.txn_len = strlen(tampered);
    arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
    check_cond(arc == 1 && strstr(outbuf, "\"kind\":\"type constraint\"") != NULL,
               "s7 apply-txn rolls back on type-breaking def");

    /* DB untouched after all 10 refusals */
    check_cond(store_root_hash(db, root_now) == SQLITE_OK
               && memcmp(root_now, root0, TREE_HASH_BYTES) == 0,
               "s7 DB root unchanged after all apply-txn refusals");

    /* TOCTOU stale codebase via before_commit */
    {
      StaleHookCtx hctx;
      hctx.ns = "rw";
      hctx.name = "target";
      memcpy(hctx.alt_hash, h_a0, TREE_HASH_BYTES);
      areq.txn_bytes = txn1;
      areq.txn_len = txn1_len;
      areq.before_commit = mutate_target_hook;
      areq.before_commit_ctx = &hctx;
      arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
      check_cond(arc == 1 && strstr(outbuf, "\"constraint\":\"stale codebase\"") != NULL
                 && strstr(outbuf, "\"kind\":\"db\"") != NULL,
                 "s7 apply-txn TOCTOU detects stale codebase inside BEGIN IMMEDIATE");
      memcpy(hctx.alt_hash, h_target0, TREE_HASH_BYTES);
      check_cond(mutate_target_hook(&hctx, db) == 0, "s7 restore target after TOCTOU");
    }

    /* 4. Valid apply-txn commits atomically with law rows and matches claimed post_root. */
    areq.txn_bytes = txn1;
    areq.txn_len = txn1_len;
    areq.before_commit = NULL;
    areq.before_commit_ctx = NULL;
    arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
    check_cond(arc == 0
               && strstr(outbuf, "\"verb\":\"apply-txn\"") != NULL
               && strstr(outbuf, "\"laws\":") != NULL
               && store_lookup_name(db, "rw", "target", h_target1, &found) == SQLITE_OK && found
               && memcmp(h_target1, h_target0, TREE_HASH_BYTES) != 0
               && query_law_ok(db, h_target1)
               && store_lookup_name(db, "rw", "wrap", h_wrap1, &found) == SQLITE_OK && found
               && query_law_ok(db, h_wrap1)
               && store_lookup_name(db, "rw", "lawL1", h_law1, &found) == SQLITE_OK && found
               && query_law_ok(db, h_law1),
               "s7 apply-txn commits atomically with law rows");

    /* 5. Replay / second apply of the same document faults stale codebase and leaves DB unchanged. */
    check_cond(store_root_hash(db, root_now) == SQLITE_OK
               && memcmp(root_now, root0, TREE_HASH_BYTES) != 0,
               "s7 post-apply root differs from base root");
    arc = run_apply_txn_capture(&areq, out_path, outbuf, sizeof outbuf);
    {
      unsigned char root_after_replay[TREE_HASH_BYTES];
      check_cond(arc == 1
                 && strstr(outbuf, "\"constraint\":\"stale codebase\"") != NULL
                 && strstr(outbuf, "\"kind\":\"db\"") != NULL
                 && store_root_hash(db, root_after_replay) == SQLITE_OK
                 && memcmp(root_after_replay, root_now, TREE_HASH_BYTES) == 0,
                 "s7 second apply-txn faults stale codebase with DB unchanged");
    }
  }

  db_close(db);
  remove(s7_db);
  remove(out_path);
  remove(txn_path1);
  remove(txn_path2);
  remove(txn_noop);
  arena_release(&arena);
  model_template_free(&te);
}

int main(int argc, char **argv) {
  const char *root;
  const char *db_path;
  if (argc != 3) {
    fputs("usage: modeltool REPO_ROOT TMP_DB\n", stderr);
    return 2;
  }
  root = argv[1];
  db_path = argv[2];
  test_templates_and_utf8(root);
  test_embed_faults_and_quantize(root);
  test_apply_faults_and_l2(root);
  test_review_regressions();
  test_vectors_store_and_embed_lookup(root, db_path);
  test_rewrite_with_mocks(root, db_path);
  test_txn_emit_and_apply(root, db_path);
  printf("modeltool: %d checks, %d failed\n", g_checks, g_fails);
  return g_fails == 0 ? 0 : 1;
}
