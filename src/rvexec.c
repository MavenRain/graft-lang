/* Static checker and emulator for SP1 v6.3.1 RV64IM ELF64 files (S12 U1b).
 * See rvexec.h. Pure C99, integer-only, zero R1 hazards, no mutable globals. */
#include "rvexec.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/sha256.h"

/* ---- Errors ---- */

void rvexec_err_init(RvError *err) {
  if (err == NULL) return;
  err->exit_code = 0;
  err->code = "";
  err->msg[0] = '\0';
}

static int rv_fail(RvError *err, const char *code, const char *fmt, ...) {
  if (err != NULL) {
    va_list ap;
    err->exit_code = 1;
    err->code = code;
    va_start(ap, fmt);
    vsnprintf(err->msg, sizeof err->msg, fmt, ap);
    va_end(ap);
  }
  return 0;
}

static int rv_usage(RvError *err, const char *msg) {
  if (err != NULL) {
    err->exit_code = 2;
    err->code = "USAGE";
    snprintf(err->msg, sizeof err->msg, "%s", msg);
  }
  return 0;
}

/* ---- Little-endian bytes ---- */

static uint32_t rv_u16(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t rv_u32(const unsigned char *p) {
  return rv_u16(p) | (rv_u16(p + 2) << 16);
}

static uint64_t rv_u64(const unsigned char *p) {
  return (uint64_t)rv_u32(p) | ((uint64_t)rv_u32(p + 4) << 32);
}

static void rv_put(unsigned char *p, uint64_t v, unsigned n) {
  unsigned i;
  for (i = 0; i < n; i++)
    p[i] = (unsigned char)(v >> (8u * i));
}

/* ---- Image lifecycle ---- */

static const unsigned char rv_ident[16] = {
  0x7F, 'E', 'L', 'F', 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0
};
static const uint32_t rv_flags[4] = {5u, 4u, 6u, 4u};

void rvexec_init(RvImage *im) {
  if (im == NULL) return;
  memset(im, 0, sizeof *im);
}

void rvexec_free(RvImage *im) {
  unsigned i;
  if (im == NULL) return;
  for (i = 0; i < 5u; i++) {
    free(im->region[i].mem);
    im->region[i].mem = NULL;
  }
  free(im->entries);
  im->entries = NULL;
  free(im->owned_file);
  im->owned_file = NULL;
  memset(im, 0, sizeof *im);
}

int rvexec_attach(RvImage *im, const unsigned char *bytes, size_t len, RvError *err) {
  rvexec_init(im);
  if (len > RV_FILE_MAX)
    return rv_fail(err, "RV_ELF", "the file has more than %lu bytes", (unsigned long)RV_FILE_MAX);
  if (len > 0u && bytes == NULL)
    return rv_fail(err, "RV_ELF", "the file bytes are absent");
  im->file = bytes;
  im->file_size = len;
  return 1;
}

int rvexec_adopt(RvImage *im, unsigned char *bytes, size_t len, RvError *err) {
  rvexec_init(im);
  if (len > RV_FILE_MAX) {
    free(bytes);
    return rv_fail(err, "RV_ELF", "the file has more than %lu bytes", (unsigned long)RV_FILE_MAX);
  }
  if (len > 0u && bytes == NULL)
    return rv_fail(err, "RV_ELF", "the file bytes are absent");
  im->file = bytes;
  im->owned_file = bytes;
  im->file_size = len;
  return 1;
}

/* ---- ELF + GRAFT note parser ---- */

static int rv_entry_compare(const void *lhs, const void *rhs) {
  const RvEntry *a = lhs;
  const RvEntry *b = rhs;
  if (a->len < b->len) return -1;
  if (a->len > b->len) return 1;
  return memcmp(a->name, b->name, a->len);
}

/* The GRAFT note: a 20-byte header and the entry table (the descriptor). */
static int rv_parse_note(RvImage *im, RvError *err) {
  static const unsigned char note_name[8] = {'G', 'R', 'A', 'F', 'T', 0u, 0u, 0u};
  const unsigned char *n = im->file + im->off[3];
  uint64_t len = im->filesz[3];
  uint64_t d;
  uint64_t pos = 8;
  uint64_t k;
  uint32_t count;
  uint32_t i;
  if (len < 28u)
    return rv_fail(err, "RV_ELF", "the note segment has less than 28 bytes");
  if (rv_u32(n) != 6u || rv_u32(n + 8) != 1u || memcmp(n + 12, note_name, 8) != 0)
    return rv_fail(err, "RV_ELF", "the note is not a GRAFT note of type 1");
  d = rv_u32(n + 4);
  if ((d & 3u) != 0 || d != len - 20u)
    return rv_fail(err, "RV_ELF", "the note descsz does not agree with the segment size");
  n += 20;
  count = rv_u32(n + 4);
  /* Every entry takes at least 16 bytes, including the padded name. */
  if (rv_u32(n) != 1u || count > (d - pos) / 16u)
    return rv_fail(err, "RV_ELF", "the note version or entry count is invalid");
  im->entries = calloc(count + 1u, sizeof(RvEntry));
  if (im->entries == NULL)
    return rv_fail(err, "RV_MEM", "out of memory");
  im->entry_count = count;
  for (i = 0; i < count; i++) {
    uint64_t nlen;
    uint64_t npad;
    uint64_t params;
    uint64_t ppad;
    if (d - pos < 4u)
      return rv_fail(err, "RV_ELF", "note entry %lu: no name length", (unsigned long)i);
    nlen = rv_u32(n + pos);
    npad = (nlen + 3u) & ~(uint64_t)3u;
    pos += 4u;
    if (nlen == 0 || d - pos < npad + 8u)
      return rv_fail(err, "RV_ELF", "note entry %lu: bad name length or a short entry", (unsigned long)i);
    for (k = 0; k < npad; k++) {
      unsigned char c = n[pos + k];
      int bad = k < nlen ? (c < 0x21 || c > 0x7E) : c != 0;
      if (bad)
        return rv_fail(err, "RV_ELF", "note entry %lu: bad name byte or pad byte", (unsigned long)i);
    }
    im->entries[i].name = n + pos;
    im->entries[i].len = (size_t)nlen;
    im->entries[i].index = i;
    pos += npad;
    params = rv_u32(n + pos);
    ppad = (params + 3u) & ~(uint64_t)3u;
    if (params > RV_PARAMS_MAX || rv_u32(n + pos + 4) > 1u || d - pos - 8u < ppad)
      return rv_fail(err, "RV_ELF", "note entry %lu: bad parameter count or result kind", (unsigned long)i);
    pos += 8u;
    for (k = 0; k < ppad; k++) {
      unsigned char c = n[pos + k];
      int bad = k < params ? c > 1u : c != 0;
      if (bad)
        return rv_fail(err, "RV_ELF", "note entry %lu: bad parameter kind or pad byte", (unsigned long)i);
    }
    pos += ppad;
  }
  if (pos != d)
    return rv_fail(err, "RV_ELF", "the note has %lu bytes after the last entry", (unsigned long)(d - pos));
  if (count > 1u)
    qsort(im->entries, count, sizeof *im->entries, rv_entry_compare);
  for (i = 1u; i < count; i++) {
    if (rv_entry_compare(&im->entries[i - 1u], &im->entries[i]) == 0)
      return rv_fail(err, "RV_ELF", "note entry %lu: the name is not unique",
                     (unsigned long)im->entries[i].index);
  }
  return 1;
}

/* The SP1 rules of one PT_LOAD: page-aligned, at or above the stack top,
 * below the memory limit, and no overlap with a PT_LOAD before it. */
static int rv_parse_load(const RvImage *im, unsigned i, uint64_t align, RvError *err) {
  unsigned j;
  if (align != RV_PAGE || (im->vaddr[i] & (RV_PAGE - 1u)) != 0 ||
      (im->filesz[i] > 0 && (im->off[i] & (RV_PAGE - 1u)) != 0))
    return rv_fail(err, "RV_ELF", "program header %u: not page-aligned", i);
  if (im->vaddr[i] < RV_STACK_TOP)
    return rv_fail(err, "RV_ELF", "program header %u: p_vaddr is below the stack top", i);
  if (im->memsz[i] > RV_MEM_MAX || im->vaddr[i] > RV_MEM_MAX - im->memsz[i])
    return rv_fail(err, "RV_ELF", "program header %u: the segment ends above the memory limit", i);
  for (j = 0; j < i; j++)
    if (im->vaddr[i] < im->vaddr[j] + im->memsz[j] && im->vaddr[j] < im->vaddr[i] + im->memsz[i])
      return rv_fail(err, "RV_ELF", "program header %u: overlap with program header %u", i, j);
  return 1;
}

int rvexec_parse(RvImage *im, RvError *err) {
  const unsigned char *f = im->file;
  unsigned i;
  if (im->file_size < 288u)
    return rv_fail(err, "RV_ELF", "the file is shorter than the ELF64 header and 4 program headers");
  if (memcmp(f, rv_ident, 16) != 0)
    return rv_fail(err, "RV_ELF", "e_ident is not ELF64, little-endian, version 1");
  if (rv_u16(f + 16) != 2u || rv_u16(f + 18) != 243u || rv_u32(f + 20) != 1u)
    return rv_fail(err, "RV_ELF", "want e_type 2, e_machine 243 and e_version 1");
  if (rv_u64(f + 32) != 64u || rv_u64(f + 40) != 0 || rv_u32(f + 48) != 0)
    return rv_fail(err, "RV_ELF", "want e_phoff 64, e_shoff 0 and e_flags 0");
  if (rv_u16(f + 52) != 64u || rv_u16(f + 54) != 56u || rv_u16(f + 56) != 4u)
    return rv_fail(err, "RV_ELF", "want e_ehsize 64, e_phentsize 56 and e_phnum 4");
  if (rv_u16(f + 58) != 0 || rv_u16(f + 60) != 0 || rv_u16(f + 62) != 0)
    return rv_fail(err, "RV_ELF", "want e_shentsize 0, e_shnum 0 and e_shstrndx 0");
  im->entry = rv_u64(f + 24);
  for (i = 0; i < 4u; i++) {
    const unsigned char *p = f + 64u + 56u * i;
    uint32_t type = i < 3u ? 1u : 4u;
    uint64_t align = rv_u64(p + 48);
    im->off[i] = rv_u64(p + 8);
    im->vaddr[i] = rv_u64(p + 16);
    im->filesz[i] = rv_u64(p + 32);
    im->memsz[i] = rv_u64(p + 40);
    if (rv_u32(p) != type || rv_u32(p + 4) != rv_flags[i])
      return rv_fail(err, "RV_ELF", "program header %u: want p_type %lu and p_flags %lu", i, (unsigned long)type,
                     (unsigned long)rv_flags[i]);
    if (im->off[i] > im->file_size || im->filesz[i] > im->file_size - im->off[i])
      return rv_fail(err, "RV_ELF", "program header %u: the file range is outside the file", i);
    if (im->filesz[i] > im->memsz[i])
      return rv_fail(err, "RV_ELF", "program header %u: p_filesz is more than p_memsz", i);
    if (i < 3u && !rv_parse_load(im, i, align, err))
      return 0;
    if (i == 3u && (im->vaddr[i] != 0 || align != 4u || im->filesz[i] != im->memsz[i]))
      return rv_fail(err, "RV_ELF", "program header 3: want p_vaddr 0, p_align 4 and p_filesz = p_memsz");
  }
  if (im->filesz[0] == 0 || im->filesz[0] != im->memsz[0] || (im->filesz[0] & 3u) != 0)
    return rv_fail(err, "RV_ELF", ".text: want p_filesz = p_memsz, a multiple of 4 and not 0");
  if (im->filesz[1] != 288u || im->memsz[1] != 288u)
    return rv_fail(err, "RV_ELF", ".rodata: want p_filesz = p_memsz = 288");
  if (im->filesz[2] != 0 || im->memsz[2] == 0)
    return rv_fail(err, "RV_ELF", ".bss: want p_filesz 0 and p_memsz more than 0");
  if (im->entry < im->vaddr[0] || im->entry - im->vaddr[0] >= im->memsz[0] || (im->entry & 3u) != 0)
    return rv_fail(err, "RV_ELF", "e_entry is not a 4-byte aligned address in .text");
  return rv_parse_note(im, err);
}

/* ---- E-7 allowlist ---- */

static uint64_t rv_sext(uint64_t v, unsigned bits) {
  uint64_t m = 1ULL << (bits - 1u);
  return (v ^ m) - m;
}

static uint64_t rv_imm_i(uint32_t w) {
  return rv_sext(w >> 20, 12);
}

static uint64_t rv_imm_s(uint32_t w) {
  return rv_sext(((w >> 25) << 5) | ((w >> 7) & 31u), 12);
}

static uint64_t rv_imm_b(uint32_t w) {
  return rv_sext(((w >> 31) << 12) | (((w >> 7) & 1u) << 11) | (((w >> 25) & 63u) << 5) | (((w >> 8) & 15u) << 1), 13);
}

static uint64_t rv_imm_j(uint32_t w) {
  return rv_sext(((w >> 31) << 20) | (((w >> 12) & 255u) << 12) | (((w >> 20) & 1u) << 11) | (((w >> 21) & 1023u) << 1),
                 21);
}

/* 1 when the op, funct3, funct7 and shift bits of W are in the allowlist. */
static int rv_legal(uint32_t w) {
  uint32_t f3 = (w >> 12) & 7u;
  uint32_t f7 = w >> 25;
  switch (w & 127u) {
    case 0x37: return 1;
    case 0x6F: return ((w >> 7) & 31u) == 0;
    case 0x63: return f3 == 0 || f3 == 1u || f3 == 6u || f3 == 7u;
    case 0x03: return f3 == 3u || f3 == 4u || f3 == 6u;
    case 0x23: return f3 == 2u || f3 == 3u;
    case 0x13: return f3 == 0 || f3 == 3u || f3 == 4u || f3 == 7u || (f3 == 1u && (w >> 26) == 0);
    case 0x1B: return f3 == 0 || ((f3 == 1u || f3 == 5u) && f7 == 0);
    case 0x33:
      return (f7 == 0 && (f3 == 0 || f3 == 3u || f3 == 4u || f3 == 6u || f3 == 7u)) || (f7 == 0x20u && f3 == 0) ||
             (f7 == 1u && (f3 == 0 || f3 == 5u || f3 == 7u));
    case 0x3B: return f7 == 0 && f3 == 0;
    case 0x73: return w == 0x73u;
    default: return 0;
  }
}

static int rv_ecall_code_ok(uint64_t code) {
  return code == 0x00u || code == 0x02u || code == 0x10u || code == 0x1Au || code == 0xF0u || code == 0xF1u;
}

static int rv_target_ok(const RvImage *im, uint64_t pc, uint64_t imm) {
  uint64_t t = pc + imm;
  return (t & 3u) == 0 && t >= im->vaddr[0] && t - im->vaddr[0] < im->memsz[0];
}

int rvexec_check_text(const RvImage *im, RvError *err) {
  const unsigned char *t = im->file + im->off[0];
  uint64_t n = im->filesz[0] / 4u;
  uint64_t i;
  for (i = 0; i < n; i++) {
    uint32_t w = rv_u32(t + 4u * i);
    uint32_t prev = i > 0 ? rv_u32(t + 4u * (i - 1u)) : 0;
    uint64_t pc = im->vaddr[0] + 4u * i;
    uint32_t op = w & 127u;
    if (!rv_legal(w))
      return rv_fail(err, "RV_OPCODE", "word %lu (0x%08lx) is not in the allowlist", (unsigned long)i, (unsigned long)w);
    if (op == 0x6Fu && !rv_target_ok(im, pc, rv_imm_j(w)))
      return rv_fail(err, "RV_OPCODE", "word %lu: the jal target is not an aligned address in .text", (unsigned long)i);
    if (op == 0x63u && !rv_target_ok(im, pc, rv_imm_b(w)))
      return rv_fail(err, "RV_OPCODE", "word %lu: the branch target is not an aligned address in .text", (unsigned long)i);
    if (op == 0x73u && ((prev & 0xFFFFFu) != 0x00293u || !rv_ecall_code_ok(prev >> 20)))
      return rv_fail(err, "RV_ECALL", "word %lu: no `addi t0, x0, CODE` with an allowed code before the ecall",
                     (unsigned long)i);
  }
  return 1;
}

/* ---- Emulator ---- */

typedef struct {
  uint64_t x[32];
  uint64_t pc;
  const unsigned char *hint;
  uint64_t hint_len;
  int has_hint;
  int hint_read;
  unsigned char pub[RV_PUB_MAX];
  uint64_t pub_len;
  uint32_t commit[8];
  unsigned commit_seen;
  unsigned deferred_seen;
} RvCpu;

int rvexec_load(RvImage *im, RvError *err) {
  uint64_t total = RV_STACK_SIZE + RV_PAGE;
  uint64_t hint_vaddr;
  unsigned i;
  for (i = 0; i < 3u; i++) {
    if (im->memsz[i] > RV_LOAD_MAX - total)
      return rv_fail(err, "RV_MEM", "the segments need more than %lu bytes", (unsigned long)RV_LOAD_MAX);
    total += im->memsz[i];
  }
  hint_vaddr = im->vaddr[2] + ((im->memsz[2] + RV_PAGE - 1u) & ~(RV_PAGE - 1u));
  if (hint_vaddr < im->vaddr[2] || hint_vaddr > RV_MEM_MAX - RV_PAGE)
    return rv_fail(err, "RV_MEM", "the uninitialized hint page exceeds the memory limit");
  for (i = 0; i < 5u; i++) {
    RvRegion *r = &im->region[i];
    if (i < 3u) {
      r->vaddr = im->vaddr[i];
      r->size = im->memsz[i];
      r->perm = rv_flags[i];
    } else if (i == 3u) {
      r->vaddr = RV_STACK_TOP - RV_STACK_SIZE;
      r->size = RV_STACK_SIZE;
      r->perm = RV_R | RV_W;
    } else {
      r->vaddr = hint_vaddr;
      r->size = RV_PAGE;
      r->perm = RV_R | RV_W;
    }
    r->mem = calloc((size_t)r->size, 1);
    if (r->mem == NULL)
      return rv_fail(err, "RV_MEM", "out of memory");
    if (i < 3u && im->filesz[i] > 0)
      memcpy(r->mem, im->file + im->off[i], (size_t)im->filesz[i]);
  }
  return 1;
}

/* The LEN bytes at ADDR when one region with the NEED permission bits holds
 * all of them, else NULL. */
static unsigned char *rv_at(RvImage *im, uint64_t addr, uint64_t len, unsigned need) {
  unsigned i;
  for (i = 0; i < 5u; i++) {
    RvRegion *r = &im->region[i];
    if ((r->perm & need) == need && addr >= r->vaddr && len <= r->size && addr - r->vaddr <= r->size - len)
      return r->mem + (addr - r->vaddr);
  }
  return NULL;
}

/* SP1 HINT_READ writes only to uninitialized memory outside program.memory_image. */
static unsigned char *rv_at_hint(RvImage *im, uint64_t addr, uint64_t len) {
  RvRegion *r = &im->region[4];
  if (addr >= r->vaddr && len <= r->size && addr - r->vaddr <= r->size - len)
    return r->mem + (addr - r->vaddr);
  return NULL;
}

static int rv_taken(uint32_t f3, uint64_t a, uint64_t b) {
  switch (f3) {
    case 0: return a == b;
    case 1: return a != b;
    case 6: return a < b;
    default: return a >= b;
  }
}

static uint64_t rv_op_imm(uint32_t f3, uint64_t a, uint64_t imm, uint32_t sh) {
  switch (f3) {
    case 0: return a + imm;
    case 1: return a << sh;
    case 3: return a < imm;
    case 4: return a ^ imm;
    default: return a & imm;
  }
}

static uint64_t rv_op_imm32(uint32_t f3, uint64_t a, uint64_t imm, uint32_t sh) {
  switch (f3) {
    case 0: return rv_sext((uint32_t)(a + imm), 32);
    case 1: return rv_sext((uint32_t)((uint32_t)a << sh), 32);
    default: return rv_sext((uint32_t)a >> sh, 32);
  }
}

/* The key is funct7 * 8 + funct3. A division by 0 gives the RV64M values. */
static uint64_t rv_op(uint32_t key, uint64_t a, uint64_t b) {
  switch (key) {
    case 0: return a + b;
    case 3: return a < b;
    case 4: return a ^ b;
    case 6: return a | b;
    case 7: return a & b;
    case 0x100: return a - b;
    case 8: return a * b;
    case 13: return b == 0 ? ~(uint64_t)0 : a / b;
    default: return b == 0 ? a : a % b;
  }
}

/* HALT: 2 when the exit code is 0 and the 8 COMMIT words are the SHA-256 of
 * the 16 public bytes. */
static int rv_halt(const RvCpu *c, RvError *err) {
  unsigned char digest[SHA256_DIGEST];
  unsigned i;
  if (c->x[10] != 0)
    return rv_fail(err, "RV_EXIT", "HALT with the exit code %lu", (unsigned long)c->x[10]);
  if (c->pub_len != 16u)
    return rv_fail(err, "RV_COMMIT", "the public values have %lu bytes, want 16", (unsigned long)c->pub_len);
  if (c->commit_seen != 255u || c->deferred_seen != 255u)
    return rv_fail(err, "RV_COMMIT", "HALT before all 8 COMMIT and all 8 COMMIT_DEFERRED_PROOFS words");
  sha256(c->pub, 16u, digest);
  for (i = 0; i < 8u; i++)
    if (c->commit[i] != rv_u32(digest + 4u * i))
      return rv_fail(err, "RV_COMMIT", "COMMIT word %u is not the SHA-256 of the public values", i);
  return 2;
}

/* 1 to continue, 2 after a good HALT, 0 on a failure. */
static int rv_ecall(RvImage *im, RvCpu *c, RvError *err) {
  uint64_t code = c->x[5];
  uint64_t a0 = c->x[10];
  uint64_t a1 = c->x[11];
  uint64_t a2 = c->x[12];
  unsigned char *p;
  switch (code) {
    case 0xF0:
      c->x[5] = c->has_hint ? c->hint_len : ~(uint64_t)0;
      return 1;
    case 0xF1: {
      uint64_t write_len;
      if (c->hint_read || !c->has_hint || a1 != c->hint_len || (a0 & 7u) != 0)
        return rv_fail(err, "RV_ECALL", "HINT_READ: a second read, no hint, a wrong length or an unaligned buffer");
      if (a1 > RV_PAGE - 8u)
        return rv_fail(err, "RV_MEM", "HINT_READ: %lu bytes exceeds the uninitialized hint page", (unsigned long)a1);
      write_len = (a1 & ~(uint64_t)7u) + 8u;
      p = rv_at_hint(im, a0, write_len);
      if (p == NULL)
        return rv_fail(err, "RV_MEM", "HINT_READ: target %lu bytes at 0x%lx is not in the uninitialized hint page",
                       (unsigned long)write_len, (unsigned long)a0);
      memset(p, 0, (size_t)write_len);
      if (a1 > 0)
        memcpy(p, c->hint, (size_t)a1);
      c->hint_read = 1;
      return 1;
    }
    case 0x02:
      if (a0 != 13u || a2 > RV_PUB_MAX - c->pub_len)
        return rv_fail(err, "RV_ECALL", "WRITE: the fd is not 13 or the public values pass %u bytes", RV_PUB_MAX);
      p = rv_at(im, a1, a2, RV_R);
      if (p == NULL)
        return rv_fail(err, "RV_MEM", "WRITE: no read access to %lu bytes at 0x%lx", (unsigned long)a2, (unsigned long)a1);
      if (a2 > 0)
        memcpy(c->pub + c->pub_len, p, (size_t)a2);
      c->pub_len += a2;
      return 1;
    case 0x10:
      if (a0 > 7u || (a1 >> 32) != 0 || ((c->commit_seen >> a0) & 1u) != 0)
        return rv_fail(err, "RV_COMMIT", "COMMIT: a bad or second word index, or a value above 32 bits");
      c->commit[a0] = (uint32_t)a1;
      c->commit_seen |= 1u << a0;
      return 1;
    case 0x1A:
      if (a0 > 7u || a1 != 0 || ((c->deferred_seen >> a0) & 1u) != 0)
        return rv_fail(err, "RV_COMMIT", "COMMIT_DEFERRED_PROOFS: a bad or second word index, or a value that is not 0");
      c->deferred_seen |= 1u << a0;
      return 1;
    case 0x00:
      return rv_halt(c, err);
    default:
      return rv_fail(err, "RV_ECALL", "the syscall code 0x%lx is not in the allowlist", (unsigned long)code);
  }
}

/* 2 after a good HALT, 0 on a failure. x0 stays 0: no arm writes it. */
static int rv_run(RvImage *im, RvCpu *c, RvError *err) {
  uint64_t steps;
  for (steps = 0; steps < RV_FUEL_MAX; steps++) {
    const unsigned char *ip = (c->pc & 3u) == 0 ? rv_at(im, c->pc, 4u, RV_X) : NULL;
    uint32_t w = ip != NULL ? rv_u32(ip) : 0;
    uint32_t f3 = (w >> 12) & 7u;
    uint32_t rd = (w >> 7) & 31u;
    uint64_t a = c->x[(w >> 15) & 31u];
    uint64_t b = c->x[(w >> 20) & 31u];
    uint64_t imm = rv_imm_i(w);
    uint64_t v = 0;
    uint64_t addr;
    uint64_t size;
    unsigned char *p;
    int rc;
    if (ip == NULL)
      return rv_fail(err, "RV_MEM", "no fetch access at 0x%lx", (unsigned long)c->pc);
    if (!rv_legal(w))
      return rv_fail(err, "RV_OPCODE", "the word 0x%08lx at 0x%lx is not in the allowlist", (unsigned long)w,
                     (unsigned long)c->pc);
    switch (w & 127u) {
      case 0x37:
        v = rv_sext(w & 0xFFFFF000u, 32);
        break;
      case 0x6F:
        c->pc += rv_imm_j(w);
        continue;
      case 0x63:
        c->pc += rv_taken(f3, a, b) ? rv_imm_b(w) : 4u;
        continue;
      case 0x03:
        size = f3 == 3u ? 8u : (f3 == 6u ? 4u : 1u);
        addr = a + imm;
        p = (addr & (size - 1u)) == 0 ? rv_at(im, addr, size, RV_R) : NULL;
        if (p == NULL)
          return rv_fail(err, "RV_MEM", "no read access to %lu bytes at 0x%lx", (unsigned long)size, (unsigned long)addr);
        v = size == 8u ? rv_u64(p) : (size == 4u ? rv_u32(p) : p[0]);
        break;
      case 0x23:
        size = f3 == 3u ? 8u : 4u;
        addr = a + rv_imm_s(w);
        p = (addr & (size - 1u)) == 0 ? rv_at(im, addr, size, RV_W) : NULL;
        if (p == NULL)
          return rv_fail(err, "RV_MEM", "no write access to %lu bytes at 0x%lx", (unsigned long)size, (unsigned long)addr);
        rv_put(p, b, (unsigned)size);
        c->pc += 4u;
        continue;
      case 0x13:
        v = rv_op_imm(f3, a, imm, (w >> 20) & 63u);
        break;
      case 0x1B:
        v = rv_op_imm32(f3, a, imm, (w >> 20) & 31u);
        break;
      case 0x33:
        v = rv_op(((w >> 25) << 3) | f3, a, b);
        break;
      case 0x3B:
        v = rv_sext((uint32_t)(a + b), 32);
        break;
      default:
        rc = rv_ecall(im, c, err);
        if (rc != 1)
          return rc;
        c->pc += 4u;
        continue;
    }
    if (rd != 0)
      c->x[rd] = v;
    c->pc += 4u;
  }
  return rv_fail(err, "RV_FUEL", "more than %lu instructions", (unsigned long)RV_FUEL_MAX);
}

int rvexec_call_raw(RvImage *im, const unsigned char *hint, uint64_t hint_len,
                    int has_hint, RvResult *out, RvError *err) {
  RvCpu c;
  uint64_t status;
  uint64_t value;
  memset(&c, 0, sizeof c);
  memset(im->region[2].mem, 0, (size_t)im->region[2].size);
  memset(im->region[3].mem, 0, (size_t)im->region[3].size);
  memset(im->region[4].mem, 0, (size_t)im->region[4].size);
  c.pc = im->entry;
  c.hint = hint;
  c.hint_len = hint_len;
  c.has_hint = has_hint;
  if (rv_run(im, &c, err) != 2)
    return 0;
  status = rv_u64(c.pub);
  value = rv_u64(c.pub + 8);
  if (status > 2u || (status != 0 && value != 0))
    return rv_fail(err, "RV_EXIT", "the status %lu with the value %lu is not a result", (unsigned long)status,
                   (unsigned long)value);
  if (out != NULL) {
    out->status = status;
    out->value = value;
  }
  return 1;
}

int rvexec_parse_u64(const char *s, size_t n, uint64_t *out) {
  uint64_t v = 0;
  size_t i;
  if (s == NULL || n == 0u) return 0;
  for (i = 0; i < n; i++) {
    if (s[i] < '0' || s[i] > '9')
      return 0;
    v = v * 10u + (uint64_t)(s[i] - '0');
  }
  if (out != NULL) *out = v;
  return 1;
}

int rvexec_find_entry(const RvImage *im, const char *name, size_t name_len, uint32_t *index_out) {
  RvEntry key;
  const RvEntry *entry;
  if (im == NULL || im->entries == NULL || im->entry_count == 0u || name == NULL || name_len == 0u)
    return 0;
  key.name = (const unsigned char *)name;
  key.len = name_len;
  key.index = 0u;
  entry = bsearch(&key, im->entries, im->entry_count, sizeof *im->entries, rv_entry_compare);
  if (entry == NULL) return 0;
  if (index_out != NULL) *index_out = entry->index;
  return 1;
}

int rvexec_call_entry(RvImage *im, const char *name, size_t name_len,
                      const uint64_t *args, size_t arg_count, RvResult *out, RvError *err) {
  unsigned char hint[RV_HINT_MAX_BYTES];
  uint32_t entry_idx = 0u;
  size_t i;
  if (!rvexec_find_entry(im, name, name_len, &entry_idx))
    return rv_usage(err, "a line names an entry that the GRAFT note does not have");
  if (arg_count >= RV_HINT_WORDS_MAX)
    return rv_usage(err, "an argument is not a decimal number or the line has too many arguments");
  rv_put(hint, entry_idx, 8);
  for (i = 0; i < arg_count; i++)
    rv_put(hint + 8u * (i + 1u), args[i], 8);
  return rvexec_call_raw(im, hint, 8u * (uint64_t)(arg_count + 1u), 1, out, err);
}

int rvexec_call_line(RvImage *im, const char *line, size_t n, RvResult *out, RvError *err) {
  unsigned char hint[RV_HINT_MAX_BYTES];
  uint32_t entry_idx = 0u;
  size_t name_len = 0u;
  size_t pos;
  size_t words = 1u;
  while (name_len < n && line[name_len] != ' ')
    name_len++;
  if (!rvexec_find_entry(im, line, name_len, &entry_idx))
    return rv_usage(err, "a line names an entry that the GRAFT note does not have");
  rv_put(hint, entry_idx, 8);
  for (pos = name_len; pos < n;) {
    size_t end = pos + 1u;
    uint64_t v = 0;
    while (end < n && line[end] != ' ')
      end++;
    if (words == RV_HINT_WORDS_MAX || !rvexec_parse_u64(line + pos + 1u, end - pos - 1u, &v))
      return rv_usage(err, "an argument is not a decimal number or the line has too many arguments");
    rv_put(hint + 8u * words, v, 8);
    words++;
    pos = end;
  }
  return rvexec_call_raw(im, hint, 8u * (uint64_t)words, 1, out, err);
}

size_t rvexec_format_result(const RvResult *res, char *out, size_t cap) {
  int n;
  if (res == NULL || out == NULL || cap == 0u) return 0u;
  switch (res->status) {
    case 0:
      n = snprintf(out, cap, "%llu", (unsigned long long)res->value);
      break;
    case 1:
      n = snprintf(out, cap, "Refused");
      break;
    default:
      n = snprintf(out, cap, "status 2");
      break;
  }
  if (n < 0 || (size_t)n >= cap) return 0u;
  return (size_t)n;
}
