/* Thin CLI wrapper over src/rvexec.{c,h} for the RISC-V zkVM ELF64 files of
 * `langc build PROG --riscv -o OUT` (S8 U2, refactored in S12 U1b, SP1 v6.3.1
 * layout). Standalone C99 (libc, src/rvexec.c, src/base/sha256.c), TinyCC clean.
 *
 * Usage:
 *   rvtool FILE --check
 *   rvtool FILE --run             (one `NAME [ARGS...]` line on stdin per call)
 *   rvtool FILE --no-hint         (one call, no hint)
 *   rvtool FILE --raw-hint HEX    (one call, the hint is the bytes of HEX)
 *
 * Each mode does the ELF check and the E-7 allowlist check first.
 * Exit 0:
 *   --check: stdout `ok: N words, F entries`
 *   call modes: one stdout line per call in the form of test/run-wasm.mjs
 *   (a number, `Refused`, or `status 2` for a bad host call)
 * Exit 1: stderr `rvtool: CODE: MSG` (codes: RV_ELF, RV_OPCODE, RV_ECALL,
 *   RV_MEM, RV_FUEL, RV_COMMIT, RV_EXIT)
 * Exit 2: stderr `rvtool: USAGE: MSG`
 */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rvexec.h"

static int cli_err_usage(RvError *err, const char *msg) {
  err->exit_code = 2;
  err->code = "USAGE";
  snprintf(err->msg, sizeof err->msg, "%s", msg);
  return 0;
}

static int cli_err_fail(RvError *err, const char *code, const char *msg) {
  err->exit_code = 1;
  err->code = code;
  snprintf(err->msg, sizeof err->msg, "%s", msg);
  return 0;
}

static void cli_print_err(const RvError *err) {
  fprintf(stderr, "rvtool: %s: %s\n", err->code, err->msg);
}

static void cli_print_result(const RvResult *res) {
  char line[64];
  size_t n = rvexec_format_result(res, line, sizeof line);
  if (n > 0u) {
    fwrite(line, 1u, n, stdout);
    putchar('\n');
  }
}

static int rv_read(const char *path, RvImage *im, RvError *err) {
  FILE *f = fopen(path, "rb");
  size_t cap = 1u << 16;
  size_t len = 0u;
  unsigned char *buf;
  size_t got;
  if (f == NULL)
    return cli_err_usage(err, "cannot open FILE");
  buf = malloc(cap);
  if (buf == NULL) {
    fclose(f);
    return cli_err_fail(err, "RV_MEM", "out of memory");
  }
  while ((got = fread(buf + len, 1u, cap - len, f)) > 0u) {
    len += got;
    if (len > RV_FILE_MAX) {
      free(buf);
      fclose(f);
      err->exit_code = 1;
      err->code = "RV_ELF";
      snprintf(err->msg, sizeof err->msg, "the file has more than %lu bytes",
               (unsigned long)RV_FILE_MAX);
      return 0;
    }
    if (len == cap) {
      size_t next_cap = cap <= RV_FILE_MAX / 2u ? cap * 2u : RV_FILE_MAX + 1u;
      unsigned char *next = realloc(buf, next_cap);
      if (next == NULL) {
        free(buf);
        fclose(f);
        return cli_err_fail(err, "RV_MEM", "out of memory");
      }
      buf = next;
      cap = next_cap;
    }
  }
  if (ferror(f)) {
    free(buf);
    fclose(f);
    return cli_err_fail(err, "RV_MEM", "out of memory");
  }
  fclose(f);
  return rvexec_adopt(im, buf, len, err);
}

static int rv_batch(RvImage *im, RvError *err) {
  char *line = NULL;
  size_t cap = 0u;
  ssize_t len;
  int ok = 1;
  while (ok && (len = getline(&line, &cap, stdin)) > 0) {
    size_t n = (size_t)len - (line[len - 1] == '\n' ? 1u : 0u);
    if (n > 0u) {
      RvResult res;
      ok = rvexec_call_line(im, line, n, &res, err);
      if (ok) cli_print_result(&res);
    }
  }
  free(line);
  if (ok && !feof(stdin))
    return cli_err_usage(err, "cannot read a call line");
  return ok;
}

static int rv_hex(int ch) {
  if (ch >= '0' && ch <= '9')
    return ch - '0';
  if (ch >= 'a' && ch <= 'f')
    return ch - 'a' + 10;
  if (ch >= 'A' && ch <= 'F')
    return ch - 'A' + 10;
  return -1;
}

static int rv_raw(RvImage *im, const char *hex, RvError *err) {
  unsigned char hint[RV_HINT_MAX_BYTES];
  RvResult res;
  size_t n = strlen(hex);
  size_t i;
  if (n == 0u || (n & 1u) != 0u || n > 2u * sizeof hint)
    return cli_err_usage(err, "HEX must have an even number of digits, 2 or more");
  for (i = 0u; i < n; i += 2u) {
    int hi = rv_hex((unsigned char)hex[i]);
    int lo = rv_hex((unsigned char)hex[i + 1u]);
    if (hi < 0 || lo < 0)
      return cli_err_usage(err, "HEX has a character that is not a hex digit");
    hint[i / 2u] = (unsigned char)(hi * 16 + lo);
  }
  if (!rvexec_call_raw(im, hint, (uint64_t)(n / 2u), 1, &res, err))
    return 0;
  cli_print_result(&res);
  return 1;
}

static int rv_no_hint(RvImage *im, RvError *err) {
  unsigned char empty[1] = {0u};
  RvResult res;
  if (!rvexec_call_raw(im, empty, 0u, 0, &res, err))
    return 0;
  cli_print_result(&res);
  return 1;
}

int main(int argc, char **argv) {
  RvImage im;
  RvError err;
  const char *mode = argc >= 3 ? argv[2] : "";
  int check = argc == 3 && strcmp(mode, "--check") == 0;
  int run = argc == 3 && strcmp(mode, "--run") == 0;
  int none = argc == 3 && strcmp(mode, "--no-hint") == 0;
  int raw = argc == 4 && strcmp(mode, "--raw-hint") == 0;
  int ok;
  rvexec_init(&im);
  rvexec_err_init(&err);
  if (!check && !run && !none && !raw) {
    cli_err_usage(&err, "rvtool FILE --check | --run | --no-hint | --raw-hint HEX");
    cli_print_err(&err);
    return 2;
  }
  if (!rv_read(argv[1], &im, &err) || !rvexec_parse(&im, &err) || !rvexec_check_text(&im, &err)) {
    cli_print_err(&err);
    rvexec_free(&im);
    return err.exit_code;
  }
  if (check) {
    printf("ok: %lu words, %lu entries\n",
           (unsigned long)(im.filesz[0] / 4u), (unsigned long)im.entry_count);
    rvexec_free(&im);
    return 0;
  }
  if (!rvexec_load(&im, &err)) {
    cli_print_err(&err);
    rvexec_free(&im);
    return err.exit_code;
  }
  ok = run ? rv_batch(&im, &err) : (raw ? rv_raw(&im, argv[3], &err) : rv_no_hint(&im, &err));
  rvexec_free(&im);
  if (!ok) {
    cli_print_err(&err);
    return err.exit_code;
  }
  if (fflush(stdout) != 0)
    return 1;
  return 0;
}
