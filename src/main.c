/* The langc command line.
   Exit 0: ok. Exit 1: the program or store verb is refused. Exit 2: usage or IO. */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "checker_hash.h"
#include "check_json.h"
#include "db/db.h"
#include "db/export.h"
#include "db/query.h"
#include "db/store.h"
#include "db/txn.h"
#include "esm.h"
#include "evm.h"
#include "fmt.h"
#include "front/check.h"
#include "front/front.h"
#include "front/lexer.h"
#include "front/lower.h"
#include "mcp.h"
#include "model/apply.h"
#include "model/bind.h"
#include "model/embed.h"
#include "model/http.h"
#include "model/model.h"
#include "model/rewrite.h"
#include "riscv.h"
#include "serve.h"
#include "target.h"

#define ARENA_LIMIT_BYTES ((size_t)1 << 30)

typedef enum {
  CMD_CHECK,
  CMD_EVAL,
  CMD_IR,
  CMD_ABI,
  CMD_BUILD,
  CMD_ADD,
  CMD_RENAME,
  CMD_EXPORT,
  CMD_QUERY,
  CMD_APPLY,
  CMD_REWRITE,
  CMD_APPLY_TXN,
  CMD_FMT,
  CMD_MCP,
  CMD_SERVE,
} Command;

/* S7/S8 build targets (Q-S7-1 (a), Q-S8-1 (a)). BUILD_WASM is 0, so the memset
   default keeps the seed form `build PROG -o OUT`. */
typedef enum {
  BUILD_WASM = 0,
  BUILD_ESM,
  BUILD_RISCV,
  BUILD_EVM,
} BuildTarget;

typedef struct {
  Command command;
  const char *prog_path;
  const char *db_path;
  const char *ns;
  const char *old_name;
  const char *new_name;
  const char *query_kind;
  const char *query_arg;
  const char *entry;
  char **args;
  int arg_count;
  const char *out_path;
  int runtime;
  BuildTarget target;
  CheckMode mode; /* orbit-lang S3: --kit selects the kit mode */
  /* S5 host model options (M1, M2, M7). */
  const char *model_url;
  const char *model_id;
  const char *model_template;
  const char *snippet_path;
  size_t phi_off;
  size_t phi_len;
  int has_phi_off;
  int has_phi_len;
  /* S6 atomic rewrite options (M4, M5, Q-S6-4 (a)). */
  const char *rewrite_query;
  size_t rewrite_k;
  int has_rewrite_k;
  const char *apply_url;
  const char *apply_model;
  const char *apply_template;
  /* S7 JSON transaction path (M4, Q-S7-3 (a)). */
  const char *txn_path;
  /* S10 agent CLI flags (Q-S10-1 (a), Q-S10-2 (a)). */
  int fmt_check;
  int json;
  /* S12 HTTP/x402 serve flags (Q-S12-1 (a)). */
  const char *serve_config;
  int serve_has_port;
  unsigned short serve_port;
  const char *serve_log;
} Options;

static const struct {
  const char *word;
  Command command;
} COMMANDS[] = {
  {"check", CMD_CHECK},
  {"eval", CMD_EVAL},
  {"ir", CMD_IR},
  {"abi", CMD_ABI},
  {"build", CMD_BUILD},
  {"add", CMD_ADD},
  {"rename", CMD_RENAME},
  {"export", CMD_EXPORT},
  {"query", CMD_QUERY},
  {"apply", CMD_APPLY},
  {"rewrite", CMD_REWRITE},
  {"apply-txn", CMD_APPLY_TXN},
  {"fmt", CMD_FMT},
  {"mcp", CMD_MCP},
  {"serve", CMD_SERVE},
};

static int usage(FILE *err) {
  fputs("usage: langc [--kit] check [--json] PROG\n"
        "       langc [--kit] fmt [--check] PROG\n"
        "       langc [--kit] [--db DB] mcp\n"
        "       langc [--kit] [--db DB] serve (--stdio | --port N) --config FILE [--log FILE]\n"
        "       langc [--kit] eval [--db DB [--embed-model ID] [--embed-template PATH]] PROG NAME [ARGS...]\n"
        "       langc [--kit] ir PROG\n"
        "       langc [--kit] abi PROG\n"
        "       langc [--kit] build PROG [--wasm | --esm | --riscv | --evm] -o OUT [--runtime]\n"
        "       langc [--kit] add DB FILE [--embed-url URL] [--embed-model ID] [--embed-template PATH]\n"
        "       langc [--kit] rename DB NS OLD NEW\n"
        "       langc [--kit] export DB DIR\n"
        "       langc [--kit] query DB KIND [ARG]\n"
        "       langc [--kit] apply --url URL --orig FILE --snippet FILE --phi-off N --phi-len N [--model ID] [--template PATH]\n"
        "       langc [--kit] rewrite DB FILE --query NAME --k N [--apply-url URL] [--apply-model ID] [--apply-template PATH] [--embed-url URL] [--embed-model ID] [--embed-template PATH] [--txn OUT]\n"
        "       langc [--kit] apply-txn DB TXN\n"
        "--kit: the kit mode, the trusted test scope of the kit gate\n"
        "--db: the codebase database for mcp (default graft.db) or serve (/v1/verify-txn)\n", err);
  return 2;
}

static int find_command(const char *word, Command *out) {
  for (size_t i = 0; i < sizeof COMMANDS / sizeof COMMANDS[0]; i++) {
    if (strcmp(COMMANDS[i].word, word) == 0) {
      *out = COMMANDS[i].command;
      return 1;
    }
  }
  return 0;
}

static int parse_build_options(int argc, char **argv, Options *opt, Diag *diag) {
  int has_wasm = 0;
  int has_esm = 0;
  int has_riscv = 0;
  int has_evm = 0;
  for (int i = 3; i < argc; i++) {
    int is_out = strcmp(argv[i], "-o") == 0 && i + 1 < argc;
    int is_runtime = strcmp(argv[i], "--runtime") == 0;
    int is_wasm = strcmp(argv[i], "--wasm") == 0;
    int is_esm = strcmp(argv[i], "--esm") == 0;
    int is_riscv = strcmp(argv[i], "--riscv") == 0;
    int is_evm = strcmp(argv[i], "--evm") == 0;
    if (strcmp(argv[i], "--txn") == 0) {
      return diag_fail(diag, "USAGE", NULL, "--txn is only valid on rewrite, not build");
    }
    if (!is_out && !is_runtime && !is_wasm && !is_esm && !is_riscv && !is_evm) {
      return diag_fail(diag, "USAGE", NULL, "unknown build argument '%s'", argv[i]);
    }
    opt->out_path = is_out ? argv[i + 1] : opt->out_path;
    opt->runtime |= is_runtime;
    has_wasm |= is_wasm;
    has_esm |= is_esm;
    has_riscv |= is_riscv;
    has_evm |= is_evm;
    i += is_out;
  }
  if (has_wasm && has_esm) return diag_fail(diag, "USAGE", NULL, "cannot combine --wasm and --esm");
  if (has_wasm && has_riscv) return diag_fail(diag, "USAGE", NULL, "cannot combine --wasm and --riscv");
  if (has_esm && has_riscv) return diag_fail(diag, "USAGE", NULL, "cannot combine --esm and --riscv");
  if (has_evm && has_wasm) return diag_fail(diag, "USAGE", NULL, "cannot combine --evm and --wasm");
  if (has_evm && has_esm) return diag_fail(diag, "USAGE", NULL, "cannot combine --evm and --esm");
  if (has_evm && has_riscv) return diag_fail(diag, "USAGE", NULL, "cannot combine --evm and --riscv");
  if ((has_esm || has_riscv || has_evm) && opt->runtime) return diag_fail(diag, "USAGE", NULL, "--runtime is only valid with --wasm");
  opt->target = has_evm ? BUILD_EVM : (has_riscv ? BUILD_RISCV : (has_esm ? BUILD_ESM : BUILD_WASM));
  return opt->out_path != NULL ? 1 : diag_fail(diag, "USAGE", NULL, "build needs -o OUT");
}

static int parse_size_arg(const char *s, size_t *out) {
  size_t v = 0u;
  size_t i;
  if (s == NULL || s[0] == '\0') return 0;
  for (i = 0u; s[i] != '\0'; i++) {
    size_t d;
    if (s[i] < '0' || s[i] > '9') return 0;
    d = (size_t)(s[i] - '0');
    if (v > (SIZE_MAX - d) / 10u) return 0;
    v = v * 10u + d;
  }
  *out = v;
  return 1;
}

static int parse_add_options(int argc, char **argv, Options *opt, Diag *diag) {
  int i;
  if (argc < 4) return diag_fail(diag, "USAGE", NULL, "add needs DB FILE");
  opt->db_path = argv[2];
  opt->prog_path = argv[3];
  for (i = 4; i < argc; i++) {
    if (strcmp(argv[i], "--embed-url") == 0 && i + 1 < argc) {
      opt->model_url = argv[++i];
    } else if (strcmp(argv[i], "--embed-model") == 0 && i + 1 < argc) {
      opt->model_id = argv[++i];
    } else if (strcmp(argv[i], "--embed-template") == 0 && i + 1 < argc) {
      opt->model_template = argv[++i];
    } else {
      return diag_fail(diag, "USAGE", NULL, "unknown add argument '%s'", argv[i]);
    }
  }
  return 1;
}

static int parse_eval_options(int argc, char **argv, Options *opt, Diag *diag) {
  int i = 2;
  while (i < argc) {
    if (strcmp(argv[i], "--db") == 0 && i + 1 < argc) {
      opt->db_path = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--embed-model") == 0 && i + 1 < argc) {
      opt->model_id = argv[i + 1];
      i += 2;
    } else if (strcmp(argv[i], "--embed-template") == 0 && i + 1 < argc) {
      opt->model_template = argv[i + 1];
      i += 2;
    } else {
      break;
    }
  }
  if (i >= argc) return diag_fail(diag, "USAGE", NULL, "eval needs PROG NAME");
  opt->prog_path = argv[i++];
  if (i >= argc) return diag_fail(diag, "USAGE", NULL, "eval needs a definition name");
  opt->entry = argv[i++];
  opt->args = argv + i;
  opt->arg_count = argc - i;
  return 1;
}

static int parse_apply_options(int argc, char **argv, Options *opt, Diag *diag) {
  int i;
  for (i = 2; i < argc; i++) {
    if (strcmp(argv[i], "--url") == 0 && i + 1 < argc) {
      opt->model_url = argv[++i];
    } else if (strcmp(argv[i], "--orig") == 0 && i + 1 < argc) {
      opt->prog_path = argv[++i];
    } else if (strcmp(argv[i], "--snippet") == 0 && i + 1 < argc) {
      opt->snippet_path = argv[++i];
    } else if (strcmp(argv[i], "--phi-off") == 0 && i + 1 < argc) {
      if (!parse_size_arg(argv[++i], &opt->phi_off))
        return diag_fail(diag, "USAGE", NULL, "bad --phi-off value");
      opt->has_phi_off = 1;
    } else if (strcmp(argv[i], "--phi-len") == 0 && i + 1 < argc) {
      if (!parse_size_arg(argv[++i], &opt->phi_len))
        return diag_fail(diag, "USAGE", NULL, "bad --phi-len value");
      opt->has_phi_len = 1;
    } else if (strcmp(argv[i], "--model") == 0 && i + 1 < argc) {
      opt->model_id = argv[++i];
    } else if (strcmp(argv[i], "--template") == 0 && i + 1 < argc) {
      opt->model_template = argv[++i];
    } else {
      return diag_fail(diag, "USAGE", NULL, "unknown apply argument '%s'", argv[i]);
    }
  }
  if (opt->model_url == NULL || opt->prog_path == NULL || opt->snippet_path == NULL
      || !opt->has_phi_off || !opt->has_phi_len)
    return diag_fail(diag, "USAGE", NULL, "apply needs --url --orig --snippet --phi-off --phi-len");
  return 1;
}

static int parse_rewrite_options(int argc, char **argv, Options *opt, Diag *diag) {
  int i;
  if (argc < 4) return diag_fail(diag, "USAGE", NULL, "rewrite needs DB FILE --query NAME --k N");
  opt->db_path = argv[2];
  opt->prog_path = argv[3];
  for (i = 4; i < argc; i++) {
    if (strcmp(argv[i], "--query") == 0 && i + 1 < argc) {
      opt->rewrite_query = argv[++i];
    } else if (strcmp(argv[i], "--k") == 0 && i + 1 < argc) {
      if (!parse_size_arg(argv[++i], &opt->rewrite_k) || opt->rewrite_k > UINT32_MAX)
        return diag_fail(diag, "USAGE", NULL, "bad --k value");
      opt->has_rewrite_k = 1;
    } else if (strcmp(argv[i], "--apply-url") == 0 && i + 1 < argc) {
      opt->apply_url = argv[++i];
    } else if (strcmp(argv[i], "--apply-model") == 0 && i + 1 < argc) {
      opt->apply_model = argv[++i];
    } else if (strcmp(argv[i], "--apply-template") == 0 && i + 1 < argc) {
      opt->apply_template = argv[++i];
    } else if (strcmp(argv[i], "--embed-url") == 0 && i + 1 < argc) {
      opt->model_url = argv[++i];
    } else if (strcmp(argv[i], "--embed-model") == 0 && i + 1 < argc) {
      opt->model_id = argv[++i];
    } else if (strcmp(argv[i], "--embed-template") == 0 && i + 1 < argc) {
      opt->model_template = argv[++i];
    } else if (strcmp(argv[i], "--txn") == 0 && i + 1 < argc) {
      opt->txn_path = argv[++i];
      if (opt->txn_path[0] == '\0')
        return diag_fail(diag, "USAGE", NULL, "--txn OUT must not be empty");
    } else {
      return diag_fail(diag, "USAGE", NULL, "unknown rewrite argument '%s'", argv[i]);
    }
  }
  if (opt->rewrite_query == NULL || opt->rewrite_query[0] == '\0' || !opt->has_rewrite_k)
    return diag_fail(diag, "USAGE", NULL, "rewrite needs --query NAME --k N");
  return 1;
}

static const char SERVE_USAGE_MSG[] =
  "serve takes --stdio or --port N, --config FILE and optional --log FILE";

static int parse_serve_port(const char *s, unsigned short *out) {
  unsigned long port = 0u;
  size_t i;
  if (s == NULL || s[0] < '1' || s[0] > '9') return 0;
  for (i = 0u; s[i] != '\0'; i++) {
    if (i >= 5u || s[i] < '0' || s[i] > '9') return 0;
    port = port * 10u + (unsigned long)(s[i] - '0');
  }
  if (port == 0u || port > 65535u) return 0;
  *out = (unsigned short)port;
  return 1;
}

static int parse_serve_flag(int argc, char **argv, int *idx, int *stdio, Options *opt) {
  const char *arg = argv[*idx];
  int has_next = *idx + 1 < argc;
  if (strcmp(arg, "--stdio") == 0 && !*stdio) {
    *stdio = 1;
    return 1;
  }
  if (strcmp(arg, "--port") == 0 && !opt->serve_has_port && has_next &&
      parse_serve_port(argv[*idx + 1], &opt->serve_port)) {
    opt->serve_has_port = 1;
    (*idx)++;
    return 1;
  }
  if (strcmp(arg, "--config") == 0 && opt->serve_config == NULL && has_next &&
      argv[*idx + 1][0] != '\0') {
    opt->serve_config = argv[++(*idx)];
    return 1;
  }
  if (strcmp(arg, "--log") == 0 && opt->serve_log == NULL && has_next &&
      argv[*idx + 1][0] != '\0') {
    opt->serve_log = argv[++(*idx)];
    return 1;
  }
  return 0;
}

static int parse_serve_options(int argc, char **argv, Options *opt, Diag *diag) {
  int stdio = 0;
  for (int i = 2; i < argc; i++) {
    if (!parse_serve_flag(argc, argv, &i, &stdio, opt)) {
      return diag_fail(diag, "USAGE", NULL, "%s", SERVE_USAGE_MSG);
    }
  }
  if (stdio == opt->serve_has_port || opt->serve_config == NULL) {
    return diag_fail(diag, "USAGE", NULL, "%s", SERVE_USAGE_MSG);
  }
  return 1;
}

static int is_prefix_flag(const char *arg) {
  return strcmp(arg, "--kit") == 0 || strcmp(arg, "--db") == 0;
}

static int parse_options(int argc, char **argv, Options *opt, Diag *diag) {
  int pos = 1;
  int has_kit = 0;
  int has_db = 0;
  memset(opt, 0, sizeof *opt);
  opt->mode = CHECK_GUEST;
  while (pos < argc && is_prefix_flag(argv[pos])) {
    if (strcmp(argv[pos], "--kit") == 0) {
      if (has_kit) return diag_fail(diag, "USAGE", NULL, "duplicate --kit");
      has_kit = 1;
      opt->mode = CHECK_KIT;
      pos++;
      continue;
    }
    if (strcmp(argv[pos], "--db") == 0) {
      if (has_db) return diag_fail(diag, "USAGE", NULL, "duplicate --db");
      if (pos + 1 >= argc || is_prefix_flag(argv[pos + 1]) || argv[pos + 1][0] == '\0') {
        return diag_fail(diag, "USAGE", NULL, "--db needs a path");
      }
      has_db = 1;
      opt->db_path = argv[pos + 1];
      pos += 2;
      continue;
    }
  }
  argc -= pos - 1;
  argv += pos - 1;
  if (argc < 2 || !find_command(argv[1], &opt->command)) {
    return diag_fail(diag, "USAGE", NULL, "expected a command and arguments");
  }
  if (has_db && opt->command != CMD_MCP && opt->command != CMD_SERVE) {
    return diag_fail(diag, "USAGE", NULL, "prefix --db is valid only with mcp or serve");
  }
  if (opt->command == CMD_SERVE) {
    return parse_serve_options(argc, argv, opt, diag);
  }
  if (opt->command != CMD_MCP && argc < 3) {
    return diag_fail(diag, "USAGE", NULL, "expected a command and arguments");
  }
  for (int i = 2; i < argc; i++) {
    if (opt->command != CMD_CHECK && strcmp(argv[i], "--json") == 0) {
      return diag_fail(diag, "USAGE", NULL, "--json is valid only with check");
    }
    if (opt->command != CMD_FMT && strcmp(argv[i], "--check") == 0) {
      return diag_fail(diag, "USAGE", NULL, "--check is valid only with fmt");
    }
  }
  switch (opt->command) {
    case CMD_MCP:
      return argc == 2 ? 1 : diag_fail(diag, "USAGE", NULL, "mcp takes no positional arguments");
    case CMD_SERVE:
      return parse_serve_options(argc, argv, opt, diag);
    case CMD_FMT:
      if (strcmp(argv[2], "--check") == 0) {
        for (int i = 3; i < argc; i++) {
          if (strcmp(argv[i], "--check") == 0) {
            return diag_fail(diag, "USAGE", NULL, "duplicate --check");
          }
        }
        if (argc < 4) return diag_fail(diag, "USAGE", NULL, "fmt --check needs a program path");
        if (argc > 4) return diag_fail(diag, "USAGE", NULL, "too many arguments");
        opt->fmt_check = 1;
        opt->prog_path = argv[3];
        return 1;
      }
      if (argc != 3) return diag_fail(diag, "USAGE", NULL, "too many arguments");
      opt->prog_path = argv[2];
      return 1;
    case CMD_CHECK:
      if (strcmp(argv[2], "--json") == 0) {
        for (int i = 3; i < argc; i++) {
          if (strcmp(argv[i], "--json") == 0) {
            return diag_fail(diag, "USAGE", NULL, "duplicate --json");
          }
        }
        if (argc < 4) return diag_fail(diag, "USAGE", NULL, "check --json needs a program path");
        if (argc > 4) return diag_fail(diag, "USAGE", NULL, "too many arguments");
        opt->json = 1;
        opt->prog_path = argv[3];
        return 1;
      }
      if (argc != 3) return diag_fail(diag, "USAGE", NULL, "too many arguments");
      opt->prog_path = argv[2];
      return 1;
    case CMD_IR:
    case CMD_ABI:
      opt->prog_path = argv[2];
      /* abi has one form: the name of each entry, one for each line. */
      return argc == 3 ? 1 : diag_fail(diag, "USAGE", NULL, "too many arguments");
    case CMD_EVAL:
      return parse_eval_options(argc, argv, opt, diag);
    case CMD_BUILD:
      opt->prog_path = argv[2];
      return parse_build_options(argc, argv, opt, diag);
    case CMD_ADD:
      return parse_add_options(argc, argv, opt, diag);
    case CMD_RENAME:
      if (argc != 6) return diag_fail(diag, "USAGE", NULL, "rename needs DB NS OLD NEW");
      opt->db_path = argv[2];
      opt->ns = argv[3];
      opt->old_name = argv[4];
      opt->new_name = argv[5];
      return 1;
    case CMD_EXPORT:
      if (argc != 4) return diag_fail(diag, "USAGE", NULL, "export needs DB DIR");
      if (argv[3][0] == '\0') return diag_fail(diag, "USAGE", NULL, "export DIR must not be empty");
      opt->db_path = argv[2];
      opt->out_path = argv[3];
      return 1;
    case CMD_QUERY:
      if (argc < 4 || argc > 5) return diag_fail(diag, "USAGE", NULL, "query needs DB KIND [ARG]");
      opt->db_path = argv[2];
      opt->query_kind = argv[3];
      opt->query_arg = argc == 5 ? argv[4] : NULL;
      if (!query_form_known(opt->query_kind))
        return diag_fail(diag, "USAGE", NULL, "unknown query kind '%s'", opt->query_kind);
      if (opt->query_arg == NULL && !query_form_optional_arg(opt->query_kind))
        return diag_fail(diag, "USAGE", NULL, "query '%s' needs an argument", opt->query_kind);
      return 1;
    case CMD_APPLY:
      return parse_apply_options(argc, argv, opt, diag);
    case CMD_REWRITE:
      return parse_rewrite_options(argc, argv, opt, diag);
    case CMD_APPLY_TXN:
      if (argc != 4) return diag_fail(diag, "USAGE", NULL, "apply-txn needs DB TXN");
      opt->db_path = argv[2];
      opt->txn_path = argv[3];
      return 1;
  }
  return 0;
}

static int read_source(Arena *arena, const char *path, char **out, size_t *len, Diag *diag) {
  FILE *file = fopen(path, "rb");
  if (file == NULL) return diag_fail(diag, "IO", NULL, "cannot open %s", path);
  char *buf = arena_alloc(arena, SOURCE_MAX_BYTES + 1);
  size_t count = buf == NULL ? 0 : fread(buf, 1, SOURCE_MAX_BYTES + 1, file);
  int read_error = ferror(file);
  fclose(file);
  if (buf == NULL) return diag_fail(diag, "OOM", NULL, "no memory for %s", path);
  if (read_error) return diag_fail(diag, "IO", NULL, "cannot read %s", path);
  if (count > SOURCE_MAX_BYTES) return diag_fail(diag, "IO_SIZE", NULL, "%s is larger than %zu bytes", path, SOURCE_MAX_BYTES);
  *out = buf;
  *len = count;
  return 1;
}

/* Extracts the namespace stem from FILE: "dir/codebase.lang" -> "codebase". */
static const char *file_namespace(Arena *arena, const char *path) {
  const char *base = path;
  const char *p;
  size_t len;
  if (path == NULL) return NULL;
  for (p = path; *p != '\0'; p++) {
    if (*p == '/' || *p == '\\') base = p + 1;
  }
  len = strlen(base);
  if (len > 5u && strcmp(base + len - 5u, ".lang") == 0) {
    len -= 5u;
  } else {
    const char *dot = strrchr(base, '.');
    if (dot != NULL && dot > base) len = (size_t)(dot - base);
  }
  if (len == 0u) return NULL;
  if ((len == 1u && base[0] == '.') || (len == 2u && base[0] == '.' && base[1] == '.')) return NULL;
  return arena_strndup(arena, base, len);
}

typedef struct {
  Arena *arena;
  const char *path;
  const char *text;
  size_t len;
  CheckMode mode;
  Machine m2;
  Diag diag;
} AddCtx;

static const char *diag_fault_name(const Diag *diag) {
  if (diag == NULL || strcmp(diag->def, "-") == 0) return "";
  return diag->def;
}

static Machine *add_recheck(void *ctx, sqlite3 *db, const char *ns, const Machine *m,
                            const unsigned char *keep, uint32_t keep_count,
                            FILE *out, int *printed_flag) {
  AddCtx *c = ctx;
  char *printed = NULL;
  size_t printed_len = 0;
  char *joined;
  size_t joined_len;
  char constraint[128];
  DeclList decls;
  int rc = export_text(db, m, c->mode, c->arena, ns, keep, keep_count, "add",
                       &printed, &printed_len, out);
  if (rc == 1) {
    if (printed_flag != NULL) *printed_flag = 1;
    return NULL;
  }
  joined = rc == 0 ? arena_alloc(c->arena, c->len + printed_len + 2u) : NULL;
  if (joined == NULL) {
    free(printed);
    store_fault_line(out, "add", NULL, "", "Full", STORE_KIND_DB);
    if (printed_flag != NULL) *printed_flag = 1;
    return NULL;
  }
  joined_len = c->len + 1u + printed_len;
  memcpy(joined, c->text, c->len);
  joined[c->len] = '\n';
  if (printed_len != 0u) memcpy(joined + c->len + 1u, printed, printed_len);
  joined[joined_len] = '\0';
  free(printed);
  diag_init(&c->diag);
  if (front_load(c->arena, c->path, joined, joined_len, &decls, &c->diag)
      && check_program(c->arena, &decls, &c->m2, &c->diag, c->mode)) {
    return &c->m2;
  }
  snprintf(constraint, sizeof constraint, "re-check: %s", c->diag.code == NULL ? "?" : c->diag.code);
  store_fault_line(out, "add", NULL, diag_fault_name(&c->diag), constraint, STORE_KIND_DEFINITION);
  if (printed_flag != NULL) *printed_flag = 1;
  return NULL;
}

static int add_command(const Options *opt, Arena *arena, Diag *diag) {
  char *text = NULL;
  size_t len = 0;
  const char *ns = file_namespace(arena, opt->prog_path);
  DeclList decls;
  Machine machine;
  sqlite3 *db = NULL;
  DbFault fault = DB_FAULT_CORRUPT;
  AddCtx ctx;
  StoreVector *vec_items = NULL;
  uint32_t vec_count = 0u;
  StoreVectors vecs;
  const StoreVectors *vecs_ptr = NULL;
  int rc;
  if (!read_source(arena, opt->prog_path, &text, &len, diag)) return 2;
  if (ns == NULL) {
    store_fault_line(stdout, "add", NULL, "", "bad namespace", STORE_KIND_DEFINITION);
    return 1;
  }
  if (!front_load(arena, opt->prog_path, text, len, &decls, diag)
      || !check_program(arena, &decls, &machine, diag, opt->mode)) {
    store_fault_line(stdout, "add", NULL, diag_fault_name(diag),
                     diag->code != NULL ? diag->code : "CHECK", STORE_KIND_DEFINITION);
    return 1;
  }
  /* D6: compute all embedding vectors BEFORE opening or writing the DB. */
  if (opt->model_url != NULL) {
    char host[256];
    uint16_t port = MODEL_DEFAULT_PORT;
    const char *tpl_path = opt->model_template != NULL ? opt->model_template : MODEL_DEFAULT_EMBED_TEMPLATE;
    const char *model_id = opt->model_id != NULL ? opt->model_id : MODEL_DEFAULT_EMBED_ID;
    ModelTemplate tpl;
    EmbedConfig ecfg;
    unsigned char fault_hash[TREE_HASH_BYTES];
    const char *fault_name = "";
    ModelFault mf;
    mf = model_parse_endpoint(opt->model_url, host, sizeof host, &port);
    if (mf != MODEL_OK) {
      store_fault_line(stdout, "add", NULL, "", model_fault_text(mf), STORE_KIND_MODEL);
      return 1;
    }
    mf = model_template_load(tpl_path, &tpl);
    if (mf != MODEL_OK) {
      store_fault_line(stdout, "add", NULL, "", model_fault_text(mf), STORE_KIND_MODEL);
      return 1;
    }
    memset(&vecs, 0, sizeof vecs);
    model_hash_compute(vecs.model_hash, model_id, tpl.bytes, tpl.len);
    memset(&ecfg, 0, sizeof ecfg);
    ecfg.host = host;
    ecfg.port = port;
    ecfg.model_id = model_id;
    ecfg.tpl = &tpl;
    if (!model_embed_machine(NULL, &ecfg, &machine, opt->mode, arena,
                             &vec_items, &vec_count, fault_hash, &fault_name, &mf)) {
      model_template_free(&tpl);
      store_fault_line(stdout, "add", fault_hash, fault_name, model_fault_text(mf), STORE_KIND_MODEL);
      return 1;
    }
    model_template_free(&tpl);
    vecs.items = vec_items;
    vecs.count = vec_count;
    vecs_ptr = &vecs;
  }
  if (db_open_fault(&db, opt->db_path, DB_OPEN_WRITE, &fault) != DB_OK) {
    free(vec_items);
    store_fault_line(stdout, "add", NULL, "", db_fault_text(fault), STORE_KIND_DB);
    return 1;
  }
  memset(&ctx, 0, sizeof ctx);
  ctx.arena = arena;
  ctx.path = opt->prog_path;
  ctx.text = text;
  ctx.len = len;
  ctx.mode = opt->mode;
  rc = store_add_vectors(db, ns, &machine, CHECKER_HASH, vecs_ptr, add_recheck, &ctx, stdout);
  free(vec_items);
  db_close(db);
  return rc;
}

static int rewrite_command(const Options *opt, Arena *arena, Diag *diag) {
  char *text = NULL;
  size_t len = 0u;
  const char *ns = file_namespace(arena, opt->prog_path);
  RewriteRequest req;
  if (!read_source(arena, opt->prog_path, &text, &len, diag)) return 2;
  if (ns == NULL) {
    store_fault_line(stdout, "rewrite", NULL, "", "bad namespace", STORE_KIND_DEFINITION);
    return 1;
  }
  memset(&req, 0, sizeof req);
  req.db_path = opt->db_path;
  req.ns = ns;
  req.prog_path = opt->prog_path;
  req.proposal_text = text;
  req.proposal_len = len;
  req.query_name = opt->rewrite_query;
  req.k = (uint32_t)opt->rewrite_k;
  req.mode = opt->mode;
  req.checker_hash = CHECKER_HASH;
  req.apply_url = opt->apply_url;
  req.apply_model = opt->apply_model;
  req.apply_template = opt->apply_template;
  req.embed_url = opt->model_url;
  req.embed_model = opt->model_id;
  req.embed_template = opt->model_template;
  req.txn_out_path = opt->txn_path;
  return model_rewrite_run(NULL, &req, arena, stdout);
}

static int apply_txn_command(const Options *opt, Arena *arena, Diag *diag) {
  FILE *file = fopen(opt->txn_path, "rb");
  char *buf;
  size_t count;
  int read_error;
  TxnApplyRequest req;
  if (file == NULL) return diag_fail(diag, "IO", NULL, "cannot open %s", opt->txn_path) + 2;
  buf = arena_alloc(arena, TXN_MAX_BYTES + 1u);
  count = buf == NULL ? 0u : fread(buf, 1u, TXN_MAX_BYTES + 1u, file);
  read_error = ferror(file);
  fclose(file);
  if (buf == NULL) return diag_fail(diag, "OOM", NULL, "no memory for %s", opt->txn_path) + 2;
  if (read_error) return diag_fail(diag, "IO", NULL, "cannot read %s", opt->txn_path) + 2;
  if (count > TXN_MAX_BYTES) {
    store_fault_line(stdout, "apply-txn", NULL, "", "malformed", STORE_KIND_TXN);
    return 1;
  }
  buf[count] = '\0';
  memset(&req, 0, sizeof req);
  req.db_path = opt->db_path;
  req.txn_path = opt->txn_path;
  req.txn_bytes = buf;
  req.txn_len = count;
  req.mode = opt->mode;
  req.checker_hash = CHECKER_HASH;
  return txn_apply_run(&req, arena, stdout);
}

typedef struct {
  Arena *arena;
  CheckMode mode;
} RenameCheckCtx;

/* Checks that NEW_NAME is one valid non-reserved guest identifier without any
 * SQLite writes, so rename keeps its 1-row metadata update. */
static int rename_name_check(void *ctx, const char *new_name) {
  static const char pre[] = "def ";
  static const char suf[] = " : Unit := unit\n";
  RenameCheckCtx *c = ctx;
  size_t nlen;
  TokenList toks;
  Diag local_diag;
  char *probe;
  size_t probe_len;
  DeclList decls;
  Machine m;
  if (new_name == NULL || new_name[0] == '\0') return 0;
  nlen = strlen(new_name);
  diag_init(&local_diag);
  if (!lex_source(c->arena, "<rename>", new_name, nlen, &toks, &local_diag)) return 0;
  if (toks.count != 2u || toks.items[0].kind != TOK_IDENT || toks.items[0].len != nlen) return 0;
  probe_len = (sizeof pre - 1u) + nlen + (sizeof suf - 1u);
  probe = arena_alloc(c->arena, probe_len + 1u);
  if (probe == NULL) return 0;
  snprintf(probe, probe_len + 1u, "%s%s%s", pre, new_name, suf);
  diag_init(&local_diag);
  return front_load(c->arena, "<rename>", probe, probe_len, &decls, &local_diag)
      && check_program(c->arena, &decls, &m, &local_diag, c->mode);
}

static int rename_command(const Options *opt, Arena *arena) {
  sqlite3 *db = NULL;
  DbFault fault = DB_FAULT_CORRUPT;
  RenameCheckCtx rctx;
  int rc;
  if (db_open_fault(&db, opt->db_path, DB_OPEN_WRITE_EXISTING, &fault) != DB_OK) {
    store_fault_line(stdout, "rename", NULL, "", db_fault_text(fault), STORE_KIND_DB);
    return 1;
  }
  rctx.arena = arena;
  rctx.mode = opt->mode;
  rc = store_rename(db, opt->ns, opt->old_name, opt->new_name, rename_name_check, &rctx, stdout);
  db_close(db);
  return rc;
}

static int load_domain_only(Arena *arena, CheckMode mode, Machine *machine, Diag *diag) {
  DeclList decls;
  return front_load(arena, "<domain>", "", 0u, &decls, diag)
      && check_program(arena, &decls, machine, diag, mode);
}

static int export_command(const Options *opt, Arena *arena, Diag *diag) {
  Machine machine;
  sqlite3 *db = NULL;
  DbFault fault = DB_FAULT_CORRUPT;
  int rc;
  if (!load_domain_only(arena, opt->mode, &machine, diag)) {
    store_fault_line(stdout, "export", NULL, "", diag->code != NULL ? diag->code : "CHECK", STORE_KIND_DEFINITION);
    return 1;
  }
  if (db_open_fault(&db, opt->db_path, DB_OPEN_READ, &fault) != DB_OK) {
    store_fault_line(stdout, "export", NULL, "", db_fault_text(fault), STORE_KIND_DB);
    return 1;
  }
  rc = export_program(db, &machine, opt->mode, arena, opt->out_path, stdout);
  db_close(db);
  return rc;
}

static int query_command(const Options *opt, Arena *arena, Diag *diag) {
  Machine machine;
  sqlite3 *db = NULL;
  DbFault fault = DB_FAULT_CORRUPT;
  QueryEnv env;
  int rc;
  if (!load_domain_only(arena, opt->mode, &machine, diag)) {
    store_fault_line(stdout, "query", NULL, "", diag->code != NULL ? diag->code : "CHECK", STORE_KIND_DEFINITION);
    return 1;
  }
  if (db_open_fault(&db, opt->db_path, DB_OPEN_READ, &fault) != DB_OK) {
    store_fault_line(stdout, "query", NULL, "", db_fault_text(fault), STORE_KIND_DB);
    return 1;
  }
  env.arena = arena;
  env.domain = &machine;
  env.mode = opt->mode;
  env.diag = NULL;
  env.out_limit = 0u;
  rc = query_run_env(db, &env, opt->query_kind, opt->query_arg, stdout);
  db_close(db);
  return rc;
}

static int apply_command(const Options *opt, Arena *arena, Diag *diag) {
  char *orig = NULL;
  size_t orig_len = 0u;
  char *snip = NULL;
  size_t snip_len = 0u;
  char host[256];
  uint16_t port = MODEL_DEFAULT_PORT;
  const char *tpl_path = opt->model_template != NULL ? opt->model_template : MODEL_DEFAULT_APPLY_TEMPLATE;
  const char *model_id = opt->model_id != NULL ? opt->model_id : MODEL_DEFAULT_APPLY_ID;
  ModelTemplate tpl;
  ApplyConfig cfg;
  ApplyInput in;
  ApplyResult res;
  ModelFault mf;

  if (!read_source(arena, opt->prog_path, &orig, &orig_len, diag)) return 2;
  if (!read_source(arena, opt->snippet_path, &snip, &snip_len, diag)) return 2;
  mf = model_parse_endpoint(opt->model_url, host, sizeof host, &port);
  if (mf != MODEL_OK) {
    diag_fail(diag, "MODEL_URL", NULL, "bad apply endpoint '%s'", opt->model_url);
    return 2;
  }
  mf = model_template_load(tpl_path, &tpl);
  if (mf != MODEL_OK) {
    diag_fail(diag, "IO", NULL, "cannot load template '%s'", tpl_path);
    return 2;
  }
  memset(&cfg, 0, sizeof cfg);
  cfg.host = host;
  cfg.port = port;
  cfg.model_id = model_id;
  cfg.tpl = &tpl;
  in.orig = orig;
  in.orig_len = orig_len;
  in.phi_off = opt->phi_off;
  in.phi_len = opt->phi_len;
  in.snippet = snip;
  in.snippet_len = snip_len;
  if (!model_apply(NULL, &cfg, &in, &res)) {
    model_template_free(&tpl);
    diag_fail(diag, "OOM", NULL, "no memory for apply output");
    return 2;
  }
  model_template_free(&tpl);
  fputs("{\"source\":", stdout);
  store_json(stdout, apply_source_text(res.source));
  fputs(",\"check\":", stdout);
  store_json(stdout, apply_check_text(res.check));
  fputs(",\"fault\":", stdout);
  store_json(stdout, model_fault_text(res.fault));
  fputs(",\"code\":", stdout);
  store_json_bytes(stdout, res.code, res.code_len);
  fputs("}\n", stdout);
  apply_result_free(&res);
  return 0;
}

static int eval_with_store(const Options *opt, Machine *machine, Diag *diag) {
  if (opt->db_path == NULL)
    return eval_command(machine, opt->entry, opt->args, opt->arg_count, stdout, stderr);
  {
    const char *tpl_path = opt->model_template != NULL ? opt->model_template : MODEL_DEFAULT_EMBED_TEMPLATE;
    const char *model_id = opt->model_id != NULL ? opt->model_id : MODEL_DEFAULT_EMBED_ID;
    ModelTemplate tpl;
    unsigned char model_hash[TREE_HASH_BYTES];
    sqlite3 *db = NULL;
    DbFault fault = DB_FAULT_CORRUPT;
    EmbedStoreIndex idx;
    ModelFault mf;
    int rc;

    mf = model_template_load(tpl_path, &tpl);
    if (mf != MODEL_OK) {
      diag_fail(diag, "IO", NULL, "cannot load template '%s'", tpl_path);
      return 2;
    }
    model_hash_compute(model_hash, model_id, tpl.bytes, tpl.len);
    model_template_free(&tpl);
    if (db_open_fault(&db, opt->db_path, DB_OPEN_READ, &fault) != DB_OK) {
      diag_fail(diag, "DB", NULL, "cannot open %s (%s)", opt->db_path, db_fault_text(fault));
      return 1;
    }
    if (!embed_store_build(db, machine, model_hash, &idx, &fault)) {
      db_close(db);
      diag_fail(diag, "DB", NULL, "cannot read vectors from %s (%s)", opt->db_path, db_fault_text(fault));
      return 1;
    }
    db_close(db);
    embed_store_attach(machine, &idx);
    rc = eval_command(machine, opt->entry, opt->args, opt->arg_count, stdout, stderr);
    embed_store_free(&idx);
    return rc;
  }
}

/* Writes an RV64IM ELF64 image (Q-S8-1 (a)) or the EVM anchor creation code
   (Q-S9-1 (a)) to a sibling temp file and renames on success, so a refused
   build keeps any existing file at PATH. */
static int build_sealed(const IrProgram *prog, BuildTarget target, const char *path, Diag *diag) {
  const char *suffix = target == BUILD_EVM ? ".graft-evm.XXXXXX" : ".graft-riscv.XXXXXX";
  size_t suffix_size = strlen(suffix) + 1u;
  const char *slash = strrchr(path, '/');
  size_t dir_len = slash == NULL ? 0u : (size_t)(slash - path) + 1u;
  char *temp = malloc(dir_len + suffix_size);
  FILE *out;
  int fd;
  int ok;

  if (temp == NULL) return diag_fail(diag, "OOM", NULL, "out of memory") + 1;
  memcpy(temp, path, dir_len);
  memcpy(temp + dir_len, suffix, suffix_size);
  fd = mkstemp(temp);
  if (fd < 0) {
    free(temp);
    return diag_fail(diag, "IO", NULL, "cannot write '%s'", path) + 1;
  }
  out = fdopen(fd, "wb");
  if (out == NULL) {
    close(fd);
    ok = diag_fail(diag, "IO", NULL, "cannot write '%s'", path);
  } else {
    ok = target == BUILD_EVM ? evm_write(prog, out, stderr) : riscv_write(prog, out, stderr);
    if (fclose(out) != 0 && ok) {
      ok = diag_fail(diag, "IO", NULL, "cannot close '%s'", path);
    }
  }
  if (ok && rename(temp, path) != 0) {
    ok = diag_fail(diag, "IO", NULL, "cannot replace '%s'", path);
  }
  if (!ok) unlink(temp);
  free(temp);
  return ok ? 0 : 1;
}

/* Lowers the entries, then runs the ir, abi or build command. */
static int run_target(const Options *opt, Machine *machine, Diag *diag) {
  IrProgram prog;
  FILE *out;
  size_t i;
  int ok = 1;
  if (!lower_program(machine, &prog)) return 1;
  switch (opt->command) {
    case CMD_IR:
      ir_print(&prog, stdout);
      return 0;
    case CMD_ABI:
      for (i = 0; i < prog.func_count && ok; i++) ok = target_abi_line(&prog.funcs[i], stdout, stderr);
      return ok ? 0 : 1;
    case CMD_CHECK:
    case CMD_EVAL:
    case CMD_BUILD:
    case CMD_ADD:
    case CMD_RENAME:
    case CMD_EXPORT:
    case CMD_QUERY:
    case CMD_APPLY:
    case CMD_REWRITE:
    case CMD_APPLY_TXN:
    case CMD_FMT:
    case CMD_MCP:
    case CMD_SERVE:
      break;
  }
  switch (opt->target) {
    case BUILD_WASM:
      out = fopen(opt->out_path, "wb");
      if (out == NULL) return diag_fail(diag, "IO", NULL, "cannot write '%s'", opt->out_path) + 1;
      ok = target_write(&prog, opt->runtime ? TARGET_PART_RUNTIME : TARGET_PART_MAIN, out, stderr);
      return fclose(out) == 0 && ok ? 0 : 1;
    case BUILD_ESM:
      out = fopen(opt->out_path, "wb");
      if (out == NULL) return diag_fail(diag, "IO", NULL, "cannot write '%s'", opt->out_path) + 1;
      ok = esm_write(&prog, out, stderr);
      return fclose(out) == 0 && ok ? 0 : 1;
    case BUILD_RISCV:
    case BUILD_EVM:
      return build_sealed(&prog, opt->target, opt->out_path, diag);
  }
  return 1;
}

static int run(const Options *opt, Arena *arena, Diag *diag) {
  char *text = NULL;
  size_t len = 0;
  DeclList decls;
  Machine machine;
  switch (opt->command) {
    case CMD_ADD:
      return add_command(opt, arena, diag);
    case CMD_RENAME:
      return rename_command(opt, arena);
    case CMD_EXPORT:
      return export_command(opt, arena, diag);
    case CMD_QUERY:
      return query_command(opt, arena, diag);
    case CMD_APPLY:
      return apply_command(opt, arena, diag);
    case CMD_REWRITE:
      return rewrite_command(opt, arena, diag);
    case CMD_APPLY_TXN:
      return apply_txn_command(opt, arena, diag);
    case CMD_MCP: {
      McpConfig cfg;
      cfg.db_path = opt->db_path != NULL ? opt->db_path : "graft.db";
      cfg.mode = opt->mode;
      signal(SIGPIPE, SIG_IGN);
      return mcp_serve(&cfg, stdin, stdout);
    }
    case CMD_SERVE: {
      ServeConfig scfg;
      ServeIo sio;
      NetOps libc_ops;
      int rc;
      signal(SIGPIPE, SIG_IGN);
      if (!serve_config_load(arena, opt->serve_config, &scfg, diag)) return 2;
      if (!serve_check_offers(&scfg, diag)) return 2;
      memset(&sio, 0, sizeof sio);
      if (opt->serve_has_port) {
        libc_ops = net_ops_libc();
        sio.fac_ops = &libc_ops;
      }
      sio.client_deadline_ms = SERVE_CLIENT_DEADLINE_MS;
      sio.fac_deadline_ms = SERVE_FAC_DEADLINE_MS;
      sio.db_path = opt->db_path;
      sio.default_mode = opt->mode;
      sio.log = opt->serve_log != NULL ? fopen(opt->serve_log, "a") : NULL;
      if (opt->serve_log != NULL && sio.log == NULL) {
        return diag_fail(diag, "IO", NULL, "cannot open %s", opt->serve_log) + 2;
      }
      rc = opt->serve_has_port ? serve_listen(opt->serve_port, &scfg, &sio, diag)
                               : serve_stdio(stdin, stdout, &scfg, &sio, diag);
      if (sio.log != NULL && fclose(sio.log) != 0 && rc == 0) {
        return diag_fail(diag, "IO", NULL, "cannot close %s", opt->serve_log) + 2;
      }
      return rc;
    }
    case CMD_FMT: {
      FmtBuf out;
      if (!read_source(arena, opt->prog_path, &text, &len, diag)) return 2;
      if (!fmt_source(arena, opt->prog_path, text, len, &out, diag)) return 1;
      if (opt->fmt_check) {
        if (out.len == len && (len == 0u || memcmp(out.data, text, len) == 0)) return 0;
        diag_fail(diag, "FMT_DIFF", NULL, "%s is not in the canonical form", opt->prog_path);
        return 1;
      }
      if ((out.len > 0u && fwrite(out.data, 1u, out.len, stdout) != out.len) || fflush(stdout) != 0) {
        return diag_fail(diag, "IO", NULL, "cannot write formatted output") + 2;
      }
      return 0;
    }
    case CMD_CHECK:
      if (opt->json) {
        FmtBuf out;
        int rc;
        if (!read_source(arena, opt->prog_path, &text, &len, diag)) {
          CheckCounts zero = {0u, 0u, 0u};
          fmt_buf_init(&out, arena);
          check_json_line(&out, 0, &zero, diag, NULL);
          if (!out.failed && ((out.len > 0u && fwrite(out.data, 1u, out.len, stdout) != out.len) || fflush(stdout) != 0)) {
            return 2;
          }
          return 2;
        }
        rc = check_json_run(arena, opt->mode, opt->prog_path, text, len, &out, diag);
        if (out.failed) {
          diag_fail(diag, "OOM", NULL, "out of memory");
          return 1;
        }
        if ((out.len > 0u && fwrite(out.data, 1u, out.len, stdout) != out.len) || fflush(stdout) != 0) {
          return diag_fail(diag, "IO", NULL, "cannot write check json") + 2;
        }
        return rc;
      }
      break;
    case CMD_EVAL:
    case CMD_IR:
    case CMD_ABI:
    case CMD_BUILD:
      break;
  }
  if (!read_source(arena, opt->prog_path, &text, &len, diag)) return 2;
  if (!front_load(arena, opt->prog_path, text, len, &decls, diag)) return 1;
  if (!check_program(arena, &decls, &machine, diag, opt->mode)) return 1;
  switch (opt->command) {
    case CMD_CHECK:
      puts("ok");
      return 0;
    case CMD_EVAL:
      return eval_with_store(opt, &machine, diag);
    case CMD_IR:
    case CMD_ABI:
    case CMD_BUILD:
    case CMD_ADD:
    case CMD_RENAME:
    case CMD_EXPORT:
    case CMD_QUERY:
    case CMD_APPLY:
    case CMD_REWRITE:
    case CMD_APPLY_TXN:
    case CMD_FMT:
    case CMD_MCP:
    case CMD_SERVE:
      break;
  }
  return run_target(opt, &machine, diag);
}

int main(int argc, char **argv) {
  Diag diag;
  diag_init(&diag);
  Options opt;
  if (!parse_options(argc, argv, &opt, &diag)) {
    diag_print(&diag, stderr);
    return usage(stderr);
  }
  Arena arena;
  arena_init(&arena, ARENA_LIMIT_BYTES);
  int status = run(&opt, &arena, &diag);
  arena_release(&arena);
  if (status != 0 && diag.set) diag_print(&diag, stderr);
  return status;
}
