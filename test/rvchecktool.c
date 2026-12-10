/* In-process fixture runner for the RISC-V zkVM ELF64 writer (src/riscv.c,
 * graft-lang S8 U2). Exercises every RISCV_DEPTH, RISCV_LIMIT and IO writer
 * refusal site on synthetic IrProgram values, plus positive invariants:
 * 0-entry module, determinism (2 writes, identical bytes), GRAFT PT_NOTE
 * table layout and padding, .rodata SHA-256 constants, .bss layout, 255-local
 * frame boundary, and large (>= 2048 B) alloc/load offsets.
 * Prints `ok LABEL: CODE` per row and `riscv check rows: 28 checked`; exits 0
 * when all 28 rows pass, 1 on any miss. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include "ir.h"
#include "riscv.h"

#define RVCHECK_ROWS 28u
#define RVCHECK_INST_MAX (1u << 22)

static unsigned rv_checked;

static uint32_t rv_rd16(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t rv_rd32(const unsigned char *p) {
  return rv_rd16(p) | (rv_rd16(p + 2) << 16);
}

static uint64_t rv_rd64(const unsigned char *p) {
  return (uint64_t)rv_rd32(p) | ((uint64_t)rv_rd32(p + 4) << 32);
}

static int rv_read_all(FILE *f, unsigned char **buf_out, size_t *len_out) {
  long pos;
  size_t len;
  unsigned char *buf;
  if (fseek(f, 0, SEEK_END) != 0) return 0;
  pos = ftell(f);
  if (pos < 0) return 0;
  len = (size_t)pos;
  rewind(f);
  buf = (unsigned char *)malloc(len > 0u ? len : 1u);
  if (buf == NULL) return 0;
  if (len > 0u && fread(buf, 1u, len, f) != len) {
    free(buf);
    return 0;
  }
  *buf_out = buf;
  *len_out = len;
  return 1;
}

static int rv_capture(const IrProgram *prog, int use_out,
                      unsigned char **out_buf, size_t *out_len,
                      char *err_buf, size_t err_cap) {
  FILE *fout = NULL;
  FILE *ferr = tmpfile();
  unsigned char *ebuf = NULL;
  size_t elen = 0u;
  int rc;

  if (out_buf != NULL) *out_buf = NULL;
  if (out_len != NULL) *out_len = 0u;
  if (err_cap > 0u) err_buf[0] = '\0';

  if (ferr == NULL) return -1;
  if (use_out) {
    fout = tmpfile();
    if (fout == NULL) {
      fclose(ferr);
      return -1;
    }
  }

  rc = riscv_write(prog, fout, ferr);

  if (rv_read_all(ferr, &ebuf, &elen)) {
    size_t n = elen < err_cap - 1u ? elen : err_cap - 1u;
    if (n > 0u) memcpy(err_buf, ebuf, n);
    err_buf[n] = '\0';
    free(ebuf);
  }
  fclose(ferr);

  if (fout != NULL) {
    unsigned char *obuf = NULL;
    size_t olen = 0u;
    if (!rv_read_all(fout, &obuf, &olen)) {
      fclose(fout);
      return -1;
    }
    fclose(fout);
    if (out_buf != NULL) {
      *out_buf = obuf;
    } else {
      free(obuf);
    }
    if (out_len != NULL) *out_len = olen;
  }
  return rc;
}

static int rv_expect_fail(const IrProgram *prog, int use_out,
                          const char *label, const char *code, const char *part) {
  char err[512];
  char prefix[64];
  size_t out_len = 0u;
  int rc = rv_capture(prog, use_out, NULL, &out_len, err, sizeof err);
  rv_checked++;
  if (rc < 0) {
    printf("FAIL %s: tmpfile failed\n", label);
    return 0;
  }
  if (rc != 0) {
    printf("FAIL %s: expected %s, got ok (%lu bytes)\n", label, code, (unsigned long)out_len);
    return 0;
  }
  if (out_len != 0u) {
    printf("FAIL %s: writer wrote %lu bytes on refusal\n", label, (unsigned long)out_len);
    return 0;
  }
  snprintf(prefix, sizeof prefix, "langc: %s: -: ", code);
  if (strncmp(err, prefix, strlen(prefix)) != 0) {
    printf("FAIL %s: expected prefix '%s', got '%s'\n", label, prefix, err);
    return 0;
  }
  if (strstr(err, part) == NULL) {
    printf("FAIL %s: message '%s' lacks '%s'\n", label, err, part);
    return 0;
  }
  printf("ok %s: %s\n", label, code);
  return 1;
}

static int rv_expect_ok(const IrProgram *prog, const char *label,
                        unsigned char **buf_out, size_t *len_out) {
  char err[512];
  unsigned char *buf = NULL;
  size_t len = 0u;
  int rc = rv_capture(prog, 1, &buf, &len, err, sizeof err);
  rv_checked++;
  if (rc < 0) {
    printf("FAIL %s: tmpfile failed\n", label);
    return 0;
  }
  if (rc != 1 || len == 0u || err[0] != '\0') {
    printf("FAIL %s: expected ok, got rc=%d len=%lu err='%s'\n",
           label, rc, (unsigned long)len, err);
    free(buf);
    return 0;
  }
  if (buf_out != NULL) {
    *buf_out = buf;
  } else {
    free(buf);
  }
  if (len_out != NULL) *len_out = len;
  printf("ok %s: pass\n", label);
  return 1;
}

static int rv_record(int cond, const char *label, const char *why) {
  rv_checked++;
  if (!cond) {
    printf("FAIL %s: %s\n", label, why);
    return 0;
  }
  printf("ok %s: pass\n", label);
  return 1;
}

static IrFunc rv_simple_func(const char *name, uint32_t locals,
                             const IrStmt *const *items, size_t count) {
  IrFunc fn;
  memset(&fn, 0, sizeof fn);
  fn.name = name;
  fn.result = IR_SCALAR_NAT;
  fn.local_count = locals;
  fn.body.items = items;
  fn.body.count = count;
  return fn;
}

static int rv_check_depth_rows(void) {
  static IrExpr chain[202];
  static IrStmt ifs[102];
  static const IrStmt *if_items[102];
  IrStmt ret;
  const IrStmt *ret_item[1];
  IrFunc fn;
  IrProgram prog;
  size_t i;
  int ok = 1;

  memset(chain, 0, sizeof chain);
  chain[0].kind = IR_EXPR_CONST;
  chain[0].value = 1u;
  for (i = 1u; i < 202u; i++) {
    chain[i].kind = IR_EXPR_BINARY;
    chain[i].op = IR_OP_ADD;
    chain[i].left = &chain[i - 1u];
    chain[i].right = &chain[0];
  }

  /* 199 binary nodes: root at depth 2, leaf at depth 201 > 200 -> RISCV_DEPTH. */
  memset(&ret, 0, sizeof ret);
  ret.kind = IR_STMT_RETURN;
  ret.expr = &chain[199];
  ret_item[0] = &ret;
  fn = rv_simple_func("deepExpr", 0u, ret_item, 1u);
  prog.funcs = &fn;
  prog.func_count = 1u;
  ok &= rv_expect_fail(&prog, 1, "depth-expr", "RISCV_DEPTH", "200 levels");

  /* 100 nested IF blocks around RETURN: inner stmt at depth 201 > 200 -> RISCV_DEPTH. */
  ret.expr = &chain[0];
  memset(ifs, 0, sizeof ifs);
  for (i = 0u; i < 100u; i++) {
    ifs[i].kind = IR_STMT_IF;
    ifs[i].expr = &chain[0];
    if_items[i] = i == 0u ? &ret : &ifs[i - 1u];
    ifs[i].body.items = &if_items[i];
    ifs[i].body.count = 1u;
  }
  ret_item[0] = &ifs[99];
  fn = rv_simple_func("deepStmt", 0u, ret_item, 1u);
  ok &= rv_expect_fail(&prog, 1, "depth-stmt", "RISCV_DEPTH", "200 levels");

  /* Exact legal boundary: 198 binary nodes -> deepest call at depth 200 <= 200. */
  ret.expr = &chain[198];
  ret_item[0] = &ret;
  fn = rv_simple_func("okDepth", 0u, ret_item, 1u);
  ok &= rv_expect_ok(&prog, "depth-ok-boundary", NULL, NULL);
  return ok;
}

static int rv_check_limit_rows(void) {
  static IrExpr big_chain[101];
  IrExpr c0, c1, loc_bad;
  IrStmt s_ret, s_set, s_alloc, s_rep, s_while, s_big, s_if;
  const IrStmt *items1[1];
  const IrStmt *items2[2];
  IrFunc fn;
  IrProgram prog;
  IrProgram empty;
  size_t i;
  int ok = 1;

  memset(&empty, 0, sizeof empty);
  memset(&c0, 0, sizeof c0);
  c0.kind = IR_EXPR_CONST;
  c0.value = 0u;
  memset(&c1, 0, sizeof c1);
  c1.kind = IR_EXPR_CONST;
  c1.value = 1u;
  memset(&loc_bad, 0, sizeof loc_bad);
  loc_bad.kind = IR_EXPR_LOCAL;
  loc_bad.local = 1u;

  memset(&s_ret, 0, sizeof s_ret);
  s_ret.kind = IR_STMT_RETURN;
  s_ret.expr = &c0;
  items1[0] = &s_ret;

  /* IO checks: NULL prog, NULL out. */
  ok &= rv_expect_fail(NULL, 1, "io-null-prog", "IO", "cannot write");
  ok &= rv_expect_fail(&empty, 0, "io-null-out", "IO", "cannot write");

  /* Entry count above RV_INST_MAX (src/riscv.c:902). */
  prog.funcs = NULL;
  prog.func_count = (size_t)RVCHECK_INST_MAX + 1u;
  ok &= rv_expect_fail(&prog, 1, "limit-entries", "RISCV_LIMIT", "entry count");

  /* Entry frame > 255 locals (src/riscv.c:909). */
  fn = rv_simple_func("manyLocals", 256u, items1, 1u);
  prog.funcs = &fn;
  prog.func_count = 1u;
  ok &= rv_expect_fail(&prog, 1, "limit-locals", "RISCV_LIMIT", "255 locals");

  /* param_count > local_count (src/riscv.c:909). */
  fn = rv_simple_func("badParams", 1u, items1, 1u);
  fn.param_count = 2u;
  ok &= rv_expect_fail(&prog, 1, "limit-params-gt-locals", "RISCV_LIMIT", "255 locals");

  /* Heap bound > IR_HEAP_WORDS_MAX (src/riscv.c:913). */
  fn = rv_simple_func("bigHeap", 0u, items1, 1u);
  fn.heap_words = IR_HEAP_WORDS_MAX + 1u;
  ok &= rv_expect_fail(&prog, 1, "limit-heap", "RISCV_LIMIT", "static heap limit");

  /* GRAFT note name length > 0x01000000 (src/riscv.c:913). */
  {
    size_t nlen = (size_t)0x01000001u;
    char *big_name = (char *)malloc(nlen + 1u);
    if (big_name == NULL) {
      ok &= rv_record(0, "limit-note-name", "malloc failed");
    } else {
      memset(big_name, 'a', nlen);
      big_name[nlen] = '\0';
      fn = rv_simple_func(big_name, 0u, items1, 1u);
      ok &= rv_expect_fail(&prog, 1, "limit-note-name", "RISCV_LIMIT", "GRAFT note");
      free(big_name);
    }
  }

  /* IR_EXPR_LOCAL index >= local_count (src/riscv.c:553). */
  s_ret.expr = &loc_bad;
  fn = rv_simple_func("badExprLocal", 1u, items1, 1u);
  ok &= rv_expect_fail(&prog, 1, "limit-expr-local", "RISCV_LIMIT", "local index");
  s_ret.expr = &c0;

  /* IR_STMT_SET index >= local_count (src/riscv.c:633). */
  memset(&s_set, 0, sizeof s_set);
  s_set.kind = IR_STMT_SET;
  s_set.local = 1u;
  s_set.expr = &c0;
  items2[0] = &s_set;
  items2[1] = &s_ret;
  fn = rv_simple_func("badSetLocal", 1u, items2, 2u);
  ok &= rv_expect_fail(&prog, 1, "limit-set-local", "RISCV_LIMIT", "local index");

  /* IR_STMT_ALLOC local >= local_count and field_count > IR_HEAP_WORDS_MAX (src/riscv.c:643). */
  memset(&s_alloc, 0, sizeof s_alloc);
  s_alloc.kind = IR_STMT_ALLOC;
  s_alloc.local = 1u;
  s_alloc.field_count = 0u;
  items2[0] = &s_alloc;
  fn = rv_simple_func("badAllocLocal", 1u, items2, 2u);
  ok &= rv_expect_fail(&prog, 1, "limit-alloc-local", "RISCV_LIMIT", "allocation");

  s_alloc.local = 0u;
  s_alloc.field_count = (size_t)(IR_HEAP_WORDS_MAX + 1u);
  fn = rv_simple_func("badAllocFields", 1u, items2, 2u);
  ok &= rv_expect_fail(&prog, 1, "limit-alloc-fields", "RISCV_LIMIT", "allocation");

  /* IR_STMT_REPEAT counter >= local_count (src/riscv.c:703). */
  memset(&s_rep, 0, sizeof s_rep);
  s_rep.kind = IR_STMT_REPEAT;
  s_rep.counter = 1u;
  s_rep.expr = &c0;
  items2[0] = &s_rep;
  fn = rv_simple_func("badRepeatCounter", 1u, items2, 2u);
  ok &= rv_expect_fail(&prog, 1, "limit-repeat-counter", "RISCV_LIMIT", "counter index");

  /* IR_STMT_WHILE counter >= local_count and local >= local_count (src/riscv.c:723). */
  memset(&s_while, 0, sizeof s_while);
  s_while.kind = IR_STMT_WHILE;
  s_while.counter = 1u;
  s_while.local = 0u;
  s_while.expr = &c0;
  items2[0] = &s_while;
  fn = rv_simple_func("badWhileCounter", 1u, items2, 2u);
  ok &= rv_expect_fail(&prog, 1, "limit-while-counter", "RISCV_LIMIT", "loop local index");

  s_while.counter = 0u;
  s_while.local = 1u;
  fn = rv_simple_func("badWhileLocal", 1u, items2, 2u);
  ok &= rv_expect_fail(&prog, 1, "limit-while-local", "RISCV_LIMIT", "loop local index");

  /* Build a 100-add expression (~602 insns per SET) for jal-range and text-size limits. */
  memset(big_chain, 0, sizeof big_chain);
  big_chain[0].kind = IR_EXPR_CONST;
  big_chain[0].value = 1u;
  for (i = 1u; i <= 100u; i++) {
    big_chain[i].kind = IR_EXPR_BINARY;
    big_chain[i].op = IR_OP_ADD;
    big_chain[i].left = &big_chain[i - 1u];
    big_chain[i].right = &big_chain[0];
  }
  memset(&s_big, 0, sizeof s_big);
  s_big.kind = IR_STMT_SET;
  s_big.local = 0u;
  s_big.expr = &big_chain[100];

  /* Forward jal across 440 * 602 = 264,880 > 262,144 insns (src/riscv.c:290). */
  {
    const IrStmt **many = (const IrStmt **)malloc(440u * sizeof *many);
    if (many == NULL) {
      ok &= rv_record(0, "limit-jal-range", "malloc failed");
    } else {
      for (i = 0u; i < 440u; i++) many[i] = &s_big;
      memset(&s_if, 0, sizeof s_if);
      s_if.kind = IR_STMT_IF;
      s_if.expr = &c1;
      s_if.body.items = many;
      s_if.body.count = 440u;
      items1[0] = &s_if;
      fn = rv_simple_func("farJal", 1u, items1, 1u);
      ok &= rv_expect_fail(&prog, 1, "limit-jal-range", "RISCV_LIMIT", "jal range");
      free(many);
    }
  }

  /* Text length across 7,000 * 602 = 4,214,000 > 4,194,304 insns (src/riscv.c:156). */
  {
    const IrStmt **many = (const IrStmt **)malloc(7000u * sizeof *many);
    if (many == NULL) {
      ok &= rv_record(0, "limit-text-insts", "malloc failed");
    } else {
      for (i = 0u; i < 7000u; i++) many[i] = &s_big;
      fn = rv_simple_func("hugeText", 1u, many, 7000u);
      ok &= rv_expect_fail(&prog, 1, "limit-text-insts", "RISCV_LIMIT", "4194304 instructions");
      free(many);
    }
  }
  return ok;
}

static int rv_check_elf_layout(const unsigned char *buf, size_t len,
                               uint64_t *ro_off_out, uint64_t *ro_vaddr_out,
                               uint64_t *bss_vaddr_out, uint64_t *bss_memsz_out,
                               uint64_t *note_off_out, uint64_t *note_sz_out) {
  static const unsigned char IDENT[16] = {
    0x7Fu, 'E', 'L', 'F', 2u, 1u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u
  };
  static const uint32_t WANT_TYPE[4] = {1u, 1u, 1u, 4u};
  static const uint32_t WANT_FLAGS[4] = {5u, 4u, 6u, 4u};
  uint64_t entry, text_vaddr, text_sz;
  unsigned i;

  if (len < 288u) return 0;
  if (memcmp(buf, IDENT, 16u) != 0) return 0;
  if (rv_rd16(buf + 16) != 2u || rv_rd16(buf + 18) != 243u || rv_rd32(buf + 20) != 1u) return 0;
  if (rv_rd64(buf + 32) != 64u || rv_rd64(buf + 40) != 0u || rv_rd32(buf + 48) != 0u) return 0;
  if (rv_rd16(buf + 52) != 64u || rv_rd16(buf + 54) != 56u || rv_rd16(buf + 56) != 4u) return 0;
  if (rv_rd16(buf + 58) != 0u || rv_rd16(buf + 60) != 0u || rv_rd16(buf + 62) != 0u) return 0;

  for (i = 0u; i < 4u; i++) {
    const unsigned char *p = buf + 64u + 56u * i;
    if (rv_rd32(p) != WANT_TYPE[i] || rv_rd32(p + 4) != WANT_FLAGS[i]) return 0;
  }
  text_vaddr = rv_rd64(buf + 64u + 16u);
  text_sz = rv_rd64(buf + 64u + 32u);
  entry = rv_rd64(buf + 24u);
  if (text_vaddr != 0x78001000ULL || text_sz == 0u || (text_sz & 3u) != 0u) return 0;
  if (rv_rd64(buf + 64u + 40u) != text_sz || rv_rd64(buf + 64u + 48u) != 4096u) return 0;
  if (entry < text_vaddr || entry - text_vaddr >= text_sz || (entry & 3u) != 0u) return 0;

  if (rv_rd64(buf + 120u + 32u) != 288u || rv_rd64(buf + 120u + 40u) != 288u) return 0;
  if (rv_rd64(buf + 176u + 32u) != 0u || rv_rd64(buf + 176u + 40u) == 0u) return 0;
  if (rv_rd64(buf + 232u + 16u) != 0u || rv_rd64(buf + 232u + 48u) != 4u) return 0;

  if (ro_off_out != NULL) *ro_off_out = rv_rd64(buf + 120u + 8u);
  if (ro_vaddr_out != NULL) *ro_vaddr_out = rv_rd64(buf + 120u + 16u);
  if (bss_vaddr_out != NULL) *bss_vaddr_out = rv_rd64(buf + 176u + 16u);
  if (bss_memsz_out != NULL) *bss_memsz_out = rv_rd64(buf + 176u + 40u);
  if (note_off_out != NULL) *note_off_out = rv_rd64(buf + 232u + 8u);
  if (note_sz_out != NULL) *note_sz_out = rv_rd64(buf + 232u + 32u);
  return 1;
}

static int rv_check_note_entry(const unsigned char *d, size_t dlen, size_t *pos,
                               const char *want_name, const unsigned char *want_params,
                               size_t param_count, uint32_t want_res) {
  size_t nlen = strlen(want_name);
  size_t npad = (nlen + 3u) & ~(size_t)3u;
  size_t ppad = (param_count + 3u) & ~(size_t)3u;
  size_t k;

  if (*pos + 4u + npad + 8u + ppad > dlen) return 0;
  if (rv_rd32(d + *pos) != (uint32_t)nlen) return 0;
  *pos += 4u;
  if (memcmp(d + *pos, want_name, nlen) != 0) return 0;
  for (k = nlen; k < npad; k++) {
    if (d[*pos + k] != 0u) return 0;
  }
  *pos += npad;
  if (rv_rd32(d + *pos) != (uint32_t)param_count || rv_rd32(d + *pos + 4u) != want_res) return 0;
  *pos += 8u;
  for (k = 0u; k < param_count; k++) {
    if (d[*pos + k] != want_params[k]) return 0;
  }
  for (k = param_count; k < ppad; k++) {
    if (d[*pos + k] != 0u) return 0;
  }
  *pos += ppad;
  return 1;
}

static int rv_check_positive_rows(void) {
  IrProgram empty;
  unsigned char *z1 = NULL, *z2 = NULL;
  size_t z1_len = 0u, z2_len = 0u;
  uint64_t ro_off = 0u, ro_vaddr = 0u, bss_vaddr = 0u, bss_memsz = 0u;
  uint64_t note_off = 0u, note_sz = 0u;
  int ok = 1;

  /* 0-entry module: ELF header/Phdrs, GRAFT note, and byte determinism. */
  memset(&empty, 0, sizeof empty);
  {
    static const unsigned char note_name[8] = {'G', 'R', 'A', 'F', 'T', 0u, 0u, 0u};
    char err[256];
    int rc1 = rv_capture(&empty, 1, &z1, &z1_len, err, sizeof err);
    int rc2 = rv_capture(&empty, 1, &z2, &z2_len, err, sizeof err);
    int elf_ok = rc1 == 1 && z1 != NULL &&
                 rv_check_elf_layout(z1, z1_len, &ro_off, &ro_vaddr,
                                     &bss_vaddr, &bss_memsz, &note_off, &note_sz) &&
                 bss_memsz == 280u && note_sz == 28u;
    ok &= rv_record(elf_ok, "zero-entry-elf", "0-entry ELF headers or Phdrs invalid");

    {
      int note_ok = 0;
      if (elf_ok && note_off + 28u <= z1_len) {
        const unsigned char *n = z1 + note_off;
        note_ok = rv_rd32(n) == 6u && rv_rd32(n + 4) == 8u && rv_rd32(n + 8) == 1u &&
                  memcmp(n + 12, note_name, 8u) == 0 &&
                  rv_rd32(n + 20) == 1u && rv_rd32(n + 24) == 0u;
      }
      ok &= rv_record(note_ok, "zero-entry-note", "0-entry GRAFT note mismatch");
    }

    ok &= rv_record(rc1 == 1 && rc2 == 1 && z1_len == z2_len &&
                    memcmp(z1, z2, z1_len) == 0,
                    "zero-entry-det", "0-entry writes differed");
    free(z1);
    free(z2);
  }

  /* 3-entry synthetic program: note padding/kinds, determinism, .rodata, .bss layout. */
  {
    static const IrScalar p1[3] = {IR_SCALAR_NAT, IR_SCALAR_FLAG, IR_SCALAR_NAT};
    static const IrScalar p2[4] = {IR_SCALAR_FLAG, IR_SCALAR_FLAG, IR_SCALAR_NAT, IR_SCALAR_FLAG};
    static const unsigned char b1[3] = {0u, 1u, 0u};
    static const unsigned char b2[4] = {1u, 1u, 0u, 1u};
    IrExpr c0;
    IrStmt ret;
    const IrStmt *ritems[1];
    IrFunc funcs[3];
    IrProgram prog;
    unsigned char *m1 = NULL, *m2 = NULL;
    size_t m1_len = 0u, m2_len = 0u;
    char err[256];
    int rc1, rc2, elf_ok;

    memset(&c0, 0, sizeof c0);
    c0.kind = IR_EXPR_CONST;
    memset(&ret, 0, sizeof ret);
    ret.kind = IR_STMT_RETURN;
    ret.expr = &c0;
    ritems[0] = &ret;

    funcs[0] = rv_simple_func("a", 0u, ritems, 1u);
    funcs[1] = rv_simple_func("ab", 3u, ritems, 1u);
    funcs[1].params = p1;
    funcs[1].param_count = 3u;
    funcs[1].result = IR_SCALAR_FLAG;
    funcs[1].heap_words = 5u;
    funcs[2] = rv_simple_func("abcd", 4u, ritems, 1u);
    funcs[2].params = p2;
    funcs[2].param_count = 4u;
    funcs[2].result = IR_SCALAR_NAT;
    funcs[2].heap_words = 2u;

    prog.funcs = funcs;
    prog.func_count = 3u;

    rc1 = rv_capture(&prog, 1, &m1, &m1_len, err, sizeof err);
    rc2 = rv_capture(&prog, 1, &m2, &m2_len, err, sizeof err);
    elf_ok = rc1 == 1 && m1 != NULL &&
             rv_check_elf_layout(m1, m1_len, &ro_off, &ro_vaddr,
                                 &bss_vaddr, &bss_memsz, &note_off, &note_sz);

    {
      static const unsigned char note_name[8] = {'G', 'R', 'A', 'F', 'T', 0u, 0u, 0u};
      int note_ok = 0;
      if (elf_ok && note_sz == 84u && note_off + 84u <= m1_len) {
        const unsigned char *n = m1 + note_off;
        size_t pos = 8u;
        note_ok = rv_rd32(n) == 6u && rv_rd32(n + 4) == 64u && rv_rd32(n + 8) == 1u &&
                  memcmp(n + 12, note_name, 8u) == 0 &&
                  rv_rd32(n + 20) == 1u && rv_rd32(n + 24) == 3u &&
                  rv_check_note_entry(n + 20, 64u, &pos, "a", NULL, 0u, 0u) &&
                  rv_check_note_entry(n + 20, 64u, &pos, "ab", b1, 3u, 1u) &&
                  rv_check_note_entry(n + 20, 64u, &pos, "abcd", b2, 4u, 0u) &&
                  pos == 64u;
      }
      ok &= rv_record(note_ok, "multi-entry-note", "3-entry GRAFT note mismatch");
    }

    ok &= rv_record(rc1 == 1 && rc2 == 1 && m1_len == m2_len &&
                    memcmp(m1, m2, m1_len) == 0,
                    "multi-entry-det", "3-entry writes differed");

    {
      int ro_ok = 0;
      if (elf_ok && ro_off + 288u <= m1_len) {
        const unsigned char *r = m1 + ro_off;
        ro_ok = rv_rd32(r) == 0x428a2f98u &&
                rv_rd32(r + 63u * 4u) == 0xc67178f2u &&
                rv_rd32(r + 64u * 4u) == 0x6a09e667u &&
                rv_rd32(r + 71u * 4u) == 0x5be0cd19u;
      }
      ok &= rv_record(ro_ok, "rodata-sha256", ".rodata SHA-256 constants mismatch");
    }

    ok &= rv_record(elf_ok && bss_vaddr == ro_vaddr + 4096u && bss_memsz == 312u,
                    "bss-layout", ".bss vaddr or memsz mismatch");

    free(m1);
    free(m2);
  }

  /* Legal boundary: 255 params/locals (frame=2048, in_bytes=2048, hint page=4096). */
  {
    static IrScalar params255[255];
    IrExpr loc254;
    IrStmt ret;
    const IrStmt *ritems[1];
    IrFunc fn;
    IrProgram prog;
    size_t i;

    for (i = 0u; i < 255u; i++) params255[i] = IR_SCALAR_NAT;
    memset(&loc254, 0, sizeof loc254);
    loc254.kind = IR_EXPR_LOCAL;
    loc254.local = 254u;
    memset(&ret, 0, sizeof ret);
    ret.kind = IR_STMT_RETURN;
    ret.expr = &loc254;
    ritems[0] = &ret;
    fn = rv_simple_func("maxLocals", 255u, ritems, 1u);
    fn.params = params255;
    fn.param_count = 255u;
    prog.funcs = &fn;
    prog.func_count = 1u;
    ok &= rv_expect_ok(&prog, "locals-255-boundary", NULL, NULL);
  }

  /* Legal large offsets: ALLOC field_count=300 (2400 B) and LOAD field=300 (2400 B). */
  {
    static const IrExpr *fields300[300];
    IrExpr c1, loc0, ld300;
    IrStmt alloc, ret;
    const IrStmt *items[2];
    IrFunc fn;
    IrProgram prog;
    size_t i;

    memset(&c1, 0, sizeof c1);
    c1.kind = IR_EXPR_CONST;
    c1.value = 1u;
    for (i = 0u; i < 300u; i++) fields300[i] = &c1;
    memset(&loc0, 0, sizeof loc0);
    loc0.kind = IR_EXPR_LOCAL;
    loc0.local = 0u;
    memset(&ld300, 0, sizeof ld300);
    ld300.kind = IR_EXPR_LOAD;
    ld300.left = &loc0;
    ld300.field = 300u;
    memset(&alloc, 0, sizeof alloc);
    alloc.kind = IR_STMT_ALLOC;
    alloc.local = 0u;
    alloc.fields = fields300;
    alloc.field_count = 300u;
    memset(&ret, 0, sizeof ret);
    ret.kind = IR_STMT_RETURN;
    ret.expr = &ld300;
    items[0] = &alloc;
    items[1] = &ret;
    fn = rv_simple_func("bigAllocLoad", 1u, items, 2u);
    fn.heap_words = 301u;
    prog.funcs = &fn;
    prog.func_count = 1u;
    ok &= rv_expect_ok(&prog, "large-field-alloc", NULL, NULL);
  }

  return ok;
}

static FILE *rv_cli_file(const char *dir, const char *name, const char *mode) {
  char path[4096];
  int len = snprintf(path, sizeof path, "%s/%s", dir, name);
  if (len < 0 || (size_t)len >= sizeof path) return NULL;
  return fopen(path, mode);
}

static int rv_cli_output(const char *dir, const char *name, const char *want) {
  FILE *file = rv_cli_file(dir, name, "rb");
  unsigned char *data = NULL;
  size_t len = 0u;
  int ok;
  if (file == NULL) return 0;
  ok = rv_read_all(file, &data, &len) && len == strlen(want) && memcmp(data, want, len) == 0;
  free(data);
  fclose(file);
  return ok;
}

static int rv_cli_large_note(const char *dir) {
  char name[8193];
  FILE *source = rv_cli_file(dir, "rv-large.lang", "wb");
  FILE *calls;
  unsigned i;
  if (source == NULL) return 0;
  memset(name, 'x', sizeof name - 1u);
  name[sizeof name - 1u] = '\0';
  fprintf(source, "def %s : Nat := 17\n", name);
  for (i = 0u; i < 4096u; i++) fprintf(source, "def item%u : Nat := %u\n", i, i);
  if (fclose(source) != 0) return 0;
  calls = rv_cli_file(dir, "rv-large.calls", "wb");
  if (calls == NULL) return 0;
  fprintf(calls, "%s\nitem4095\n", name);
  if (fclose(calls) != 0) return 0;
  return system("build/langc --kit build \"$GRAFT_RV_TEST_DIR/rv-large.lang\""
                " --riscv -o \"$GRAFT_RV_TEST_DIR/rv-large.elf\" &&"
                " build/rvtool \"$GRAFT_RV_TEST_DIR/rv-large.elf\" --run"
                " < \"$GRAFT_RV_TEST_DIR/rv-large.calls\" > \"$GRAFT_RV_TEST_DIR/rv-large.out\"") == 0
      && rv_cli_output(dir, "rv-large.out", "17\n4095\n");
}

static int rv_cli_preserve_output(const char *dir) {
  FILE *source = rv_cli_file(dir, "rv-frame.lang", "wb");
  FILE *out;
  unsigned i;
  int status;
  if (source == NULL) return 0;
  fputs("def overFrame : Flag -> Nat := fun f => ", source);
  for (i = 0u; i < 255u; i++) fprintf(source, "flagIf f %u (", i);
  fputc('0', source);
  for (i = 0u; i < 255u; i++) fputc(')', source);
  fputc('\n', source);
  if (fclose(source) != 0) return 0;
  out = rv_cli_file(dir, "rv-previous.elf", "wb");
  if (out == NULL) return 0;
  fputs("previous output\n", out);
  if (fclose(out) != 0) return 0;
  status = system("build/langc --kit build \"$GRAFT_RV_TEST_DIR/rv-frame.lang\""
                  " --riscv -o \"$GRAFT_RV_TEST_DIR/rv-previous.elf\""
                  " 2> \"$GRAFT_RV_TEST_DIR/rv-frame.err\"");
  return status >= 0 && WIFEXITED(status) && WEXITSTATUS(status) == 1
      && rv_cli_output(dir, "rv-frame.err", "langc: RISCV_LIMIT: -: entry frame exceeds 255 locals\n")
      && rv_cli_output(dir, "rv-previous.elf", "previous output\n");
}

int main(int argc, char **argv) {
  int ok = 1;
  if (argc == 2 && strcmp(argv[1], "--cli") == 0) {
    const char *dir = getenv("GRAFT_RV_TEST_DIR");
    if (dir == NULL) return 1;
    ok &= rv_record(rv_cli_large_note(dir), "cli-large-note", "could not run both entries");
    ok &= rv_record(rv_cli_preserve_output(dir), "cli-preserve-output", "refusal did not preserve the output");
    return ok ? 0 : 1;
  }
  ok &= rv_check_depth_rows();
  ok &= rv_check_limit_rows();
  ok &= rv_check_positive_rows();
  printf("riscv check rows: %u checked\n", rv_checked);
  return (ok && rv_checked == RVCHECK_ROWS) ? 0 : 1;
}
