/* Static checker and emulator for the RISC-V zkVM ELF64 files of
 * `langc build PROG --riscv -o OUT` (S8 U2, SP1 v6.3.1 layout). Standalone C99 (libc and
 * src/base/sha256.c), TinyCC clean.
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
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/sha256.h"

#define RV_FILE_MAX ((size_t)64u << 20)
#define RV_LOAD_MAX ((uint64_t)256u << 20)
#define RV_STACK_TOP 0x78000000ULL
#define RV_STACK_SIZE 0x100000ULL
#define RV_MEM_MAX ((1ULL << 48) - 1u)
#define RV_PAGE 0x1000ULL
#define RV_FUEL_MAX 20000000ULL
#define RV_PUB_MAX 1024u
#define RV_PARAMS_MAX 255u
#define RV_HINT_WORDS_MAX 257u
#define RV_R 4u
#define RV_W 2u
#define RV_X 1u

/* ---- Errors ---- */

static int rv_exit_code = 1;

static int rv_fail(const char *code, const char *fmt, ...) {
  va_list ap;
  fprintf(stderr, "rvtool: %s: ", code);
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  return 0;
}

static int rv_usage(const char *msg) {
  fprintf(stderr, "rvtool: USAGE: %s\n", msg);
  rv_exit_code = 2;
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

/* ---- Image ---- */

typedef struct {
  uint64_t vaddr;
  uint64_t size;
  unsigned perm;
  unsigned char *mem;
} RvRegion;

typedef struct {
  const unsigned char *name;
  size_t len;
  uint32_t index;
} RvEntry;

/* Program headers 0..2 are the RX .text, R .rodata and RW .bss PT_LOAD
 * segments; 3 is the GRAFT PT_NOTE. Regions 0..2 hold the segments,
 * region 3 is the stack, and region 4 is the uninitialized hint page above .bss. */
typedef struct {
  unsigned char *file;
  size_t file_size;
  uint64_t entry;
  uint64_t off[4];
  uint64_t vaddr[4];
  uint64_t filesz[4];
  uint64_t memsz[4];
  RvEntry *entries;
  uint32_t entry_count;
  RvRegion region[5];
} RvImage;

static const unsigned char rv_ident[16] = {0x7F, 'E', 'L', 'F', 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0};
static const uint32_t rv_flags[4] = {5u, 4u, 6u, 4u};

static int rv_read(const char *path, RvImage *im) {
  FILE *f = fopen(path, "rb");
  size_t cap = 1u << 16;
  size_t got;
  if (f == NULL)
    return rv_usage("cannot open FILE");
  im->file = malloc(cap);
  im->file_size = 0;
  while (im->file != NULL && (got = fread(im->file + im->file_size, 1, cap - im->file_size, f)) > 0) {
    im->file_size += got;
    if (im->file_size > RV_FILE_MAX) {
      fclose(f);
      return rv_fail("RV_ELF", "the file has more than %lu bytes", (unsigned long)RV_FILE_MAX);
    }
    if (im->file_size == cap) {
      cap *= 2u;
      im->file = realloc(im->file, cap);
    }
  }
  fclose(f);
  if (im->file == NULL)
    return rv_fail("RV_MEM", "out of memory");
  return 1;
}

static int rv_entry_compare(const void *lhs, const void *rhs) {
  const RvEntry *a = lhs;
  const RvEntry *b = rhs;
  if (a->len < b->len) return -1;
  if (a->len > b->len) return 1;
  return memcmp(a->name, b->name, a->len);
}

/* The GRAFT note: a 20-byte header and the entry table (the descriptor). */
static int rv_parse_note(RvImage *im) {
  static const unsigned char note_name[8] = {'G', 'R', 'A', 'F', 'T', 0u, 0u, 0u};
  const unsigned char *n = im->file + im->off[3];
  uint64_t len = im->filesz[3];
  uint64_t d;
  uint64_t pos = 8;
  uint64_t k;
  uint32_t count;
  uint32_t i;
  if (len < 28u)
    return rv_fail("RV_ELF", "the note segment has less than 28 bytes");
  if (rv_u32(n) != 6u || rv_u32(n + 8) != 1u || memcmp(n + 12, note_name, 8) != 0)
    return rv_fail("RV_ELF", "the note is not a GRAFT note of type 1");
  d = rv_u32(n + 4);
  if ((d & 3u) != 0 || d != len - 20u)
    return rv_fail("RV_ELF", "the note descsz does not agree with the segment size");
  n += 20;
  count = rv_u32(n + 4);
  /* Every entry takes at least 16 bytes, including the padded name. */
  if (rv_u32(n) != 1u || count > (d - pos) / 16u)
    return rv_fail("RV_ELF", "the note version or entry count is invalid");
  im->entries = calloc(count + 1u, sizeof(RvEntry));
  if (im->entries == NULL)
    return rv_fail("RV_MEM", "out of memory");
  im->entry_count = count;
  for (i = 0; i < count; i++) {
    uint64_t nlen;
    uint64_t npad;
    uint64_t params;
    uint64_t ppad;
    if (d - pos < 4u)
      return rv_fail("RV_ELF", "note entry %lu: no name length", (unsigned long)i);
    nlen = rv_u32(n + pos);
    npad = (nlen + 3u) & ~(uint64_t)3u;
    pos += 4u;
    if (nlen == 0 || d - pos < npad + 8u)
      return rv_fail("RV_ELF", "note entry %lu: bad name length or a short entry", (unsigned long)i);
    for (k = 0; k < npad; k++) {
      unsigned char c = n[pos + k];
      int bad = k < nlen ? (c < 0x21 || c > 0x7E) : c != 0;
      if (bad)
        return rv_fail("RV_ELF", "note entry %lu: bad name byte or pad byte", (unsigned long)i);
    }
    im->entries[i].name = n + pos;
    im->entries[i].len = (size_t)nlen;
    im->entries[i].index = i;
    pos += npad;
    params = rv_u32(n + pos);
    ppad = (params + 3u) & ~(uint64_t)3u;
    if (params > RV_PARAMS_MAX || rv_u32(n + pos + 4) > 1u || d - pos - 8u < ppad)
      return rv_fail("RV_ELF", "note entry %lu: bad parameter count or result kind", (unsigned long)i);
    pos += 8u;
    for (k = 0; k < ppad; k++) {
      unsigned char c = n[pos + k];
      int bad = k < params ? c > 1u : c != 0;
      if (bad)
        return rv_fail("RV_ELF", "note entry %lu: bad parameter kind or pad byte", (unsigned long)i);
    }
    pos += ppad;
  }
  if (pos != d)
    return rv_fail("RV_ELF", "the note has %lu bytes after the last entry", (unsigned long)(d - pos));
  qsort(im->entries, count, sizeof *im->entries, rv_entry_compare);
  for (i = 1u; i < count; i++) {
    if (rv_entry_compare(&im->entries[i - 1u], &im->entries[i]) == 0)
      return rv_fail("RV_ELF", "note entry %lu: the name is not unique",
                     (unsigned long)im->entries[i].index);
  }
  return 1;
}

/* The SP1 rules of one PT_LOAD: page-aligned, at or above the stack top,
 * below the memory limit, and no overlap with a PT_LOAD before it. */
static int rv_parse_load(const RvImage *im, unsigned i, uint64_t align) {
  unsigned j;
  if (align != RV_PAGE || (im->vaddr[i] & (RV_PAGE - 1u)) != 0 ||
      (im->filesz[i] > 0 && (im->off[i] & (RV_PAGE - 1u)) != 0))
    return rv_fail("RV_ELF", "program header %u: not page-aligned", i);
  if (im->vaddr[i] < RV_STACK_TOP)
    return rv_fail("RV_ELF", "program header %u: p_vaddr is below the stack top", i);
  if (im->memsz[i] > RV_MEM_MAX || im->vaddr[i] > RV_MEM_MAX - im->memsz[i])
    return rv_fail("RV_ELF", "program header %u: the segment ends above the memory limit", i);
  for (j = 0; j < i; j++)
    if (im->vaddr[i] < im->vaddr[j] + im->memsz[j] && im->vaddr[j] < im->vaddr[i] + im->memsz[i])
      return rv_fail("RV_ELF", "program header %u: overlap with program header %u", i, j);
  return 1;
}

static int rv_parse(RvImage *im) {
  const unsigned char *f = im->file;
  unsigned i;
  if (im->file_size < 288u)
    return rv_fail("RV_ELF", "the file is shorter than the ELF64 header and 4 program headers");
  if (memcmp(f, rv_ident, 16) != 0)
    return rv_fail("RV_ELF", "e_ident is not ELF64, little-endian, version 1");
  if (rv_u16(f + 16) != 2u || rv_u16(f + 18) != 243u || rv_u32(f + 20) != 1u)
    return rv_fail("RV_ELF", "want e_type 2, e_machine 243 and e_version 1");
  if (rv_u64(f + 32) != 64u || rv_u64(f + 40) != 0 || rv_u32(f + 48) != 0)
    return rv_fail("RV_ELF", "want e_phoff 64, e_shoff 0 and e_flags 0");
  if (rv_u16(f + 52) != 64u || rv_u16(f + 54) != 56u || rv_u16(f + 56) != 4u)
    return rv_fail("RV_ELF", "want e_ehsize 64, e_phentsize 56 and e_phnum 4");
  if (rv_u16(f + 58) != 0 || rv_u16(f + 60) != 0 || rv_u16(f + 62) != 0)
    return rv_fail("RV_ELF", "want e_shentsize 0, e_shnum 0 and e_shstrndx 0");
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
      return rv_fail("RV_ELF", "program header %u: want p_type %lu and p_flags %lu", i, (unsigned long)type,
                     (unsigned long)rv_flags[i]);
    if (im->off[i] > im->file_size || im->filesz[i] > im->file_size - im->off[i])
      return rv_fail("RV_ELF", "program header %u: the file range is outside the file", i);
    if (im->filesz[i] > im->memsz[i])
      return rv_fail("RV_ELF", "program header %u: p_filesz is more than p_memsz", i);
    if (i < 3u && !rv_parse_load(im, i, align))
      return 0;
    if (i == 3u && (im->vaddr[i] != 0 || align != 4u || im->filesz[i] != im->memsz[i]))
      return rv_fail("RV_ELF", "program header 3: want p_vaddr 0, p_align 4 and p_filesz = p_memsz");
  }
  if (im->filesz[0] == 0 || im->filesz[0] != im->memsz[0] || (im->filesz[0] & 3u) != 0)
    return rv_fail("RV_ELF", ".text: want p_filesz = p_memsz, a multiple of 4 and not 0");
  if (im->filesz[1] != 288u || im->memsz[1] != 288u)
    return rv_fail("RV_ELF", ".rodata: want p_filesz = p_memsz = 288");
  if (im->filesz[2] != 0 || im->memsz[2] == 0)
    return rv_fail("RV_ELF", ".bss: want p_filesz 0 and p_memsz more than 0");
  if (im->entry < im->vaddr[0] || im->entry - im->vaddr[0] >= im->memsz[0] || (im->entry & 3u) != 0)
    return rv_fail("RV_ELF", "e_entry is not a 4-byte aligned address in .text");
  return rv_parse_note(im);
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

static int rv_check_text(const RvImage *im) {
  const unsigned char *t = im->file + im->off[0];
  uint64_t n = im->filesz[0] / 4u;
  uint64_t i;
  for (i = 0; i < n; i++) {
    uint32_t w = rv_u32(t + 4u * i);
    uint32_t prev = i > 0 ? rv_u32(t + 4u * (i - 1u)) : 0;
    uint64_t pc = im->vaddr[0] + 4u * i;
    uint32_t op = w & 127u;
    if (!rv_legal(w))
      return rv_fail("RV_OPCODE", "word %lu (0x%08lx) is not in the allowlist", (unsigned long)i, (unsigned long)w);
    if (op == 0x6Fu && !rv_target_ok(im, pc, rv_imm_j(w)))
      return rv_fail("RV_OPCODE", "word %lu: the jal target is not an aligned address in .text", (unsigned long)i);
    if (op == 0x63u && !rv_target_ok(im, pc, rv_imm_b(w)))
      return rv_fail("RV_OPCODE", "word %lu: the branch target is not an aligned address in .text", (unsigned long)i);
    if (op == 0x73u && ((prev & 0xFFFFFu) != 0x00293u || !rv_ecall_code_ok(prev >> 20)))
      return rv_fail("RV_ECALL", "word %lu: no `addi t0, x0, CODE` with an allowed code before the ecall",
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

static int rv_load(RvImage *im) {
  uint64_t total = RV_STACK_SIZE + RV_PAGE;
  uint64_t hint_vaddr;
  unsigned i;
  for (i = 0; i < 3u; i++) {
    if (im->memsz[i] > RV_LOAD_MAX - total)
      return rv_fail("RV_MEM", "the segments need more than %lu bytes", (unsigned long)RV_LOAD_MAX);
    total += im->memsz[i];
  }
  hint_vaddr = im->vaddr[2] + ((im->memsz[2] + RV_PAGE - 1u) & ~(RV_PAGE - 1u));
  if (hint_vaddr < im->vaddr[2] || hint_vaddr > RV_MEM_MAX - RV_PAGE)
    return rv_fail("RV_MEM", "the uninitialized hint page exceeds the memory limit");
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
      return rv_fail("RV_MEM", "out of memory");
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
static int rv_halt(const RvCpu *c) {
  unsigned char digest[SHA256_DIGEST];
  unsigned i;
  if (c->x[10] != 0)
    return rv_fail("RV_EXIT", "HALT with the exit code %lu", (unsigned long)c->x[10]);
  if (c->pub_len != 16u)
    return rv_fail("RV_COMMIT", "the public values have %lu bytes, want 16", (unsigned long)c->pub_len);
  if (c->commit_seen != 255u || c->deferred_seen != 255u)
    return rv_fail("RV_COMMIT", "HALT before all 8 COMMIT and all 8 COMMIT_DEFERRED_PROOFS words");
  sha256(c->pub, 16u, digest);
  for (i = 0; i < 8u; i++)
    if (c->commit[i] != rv_u32(digest + 4u * i))
      return rv_fail("RV_COMMIT", "COMMIT word %u is not the SHA-256 of the public values", i);
  return 2;
}

/* 1 to continue, 2 after a good HALT, 0 on a failure. */
static int rv_ecall(RvImage *im, RvCpu *c) {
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
        return rv_fail("RV_ECALL", "HINT_READ: a second read, no hint, a wrong length or an unaligned buffer");
      if (a1 > RV_PAGE - 8u)
        return rv_fail("RV_MEM", "HINT_READ: %lu bytes exceeds the uninitialized hint page", (unsigned long)a1);
      write_len = (a1 & ~(uint64_t)7u) + 8u;
      p = rv_at_hint(im, a0, write_len);
      if (p == NULL)
        return rv_fail("RV_MEM", "HINT_READ: target %lu bytes at 0x%lx is not in the uninitialized hint page",
                       (unsigned long)write_len, (unsigned long)a0);
      memset(p, 0, (size_t)write_len);
      if (a1 > 0)
        memcpy(p, c->hint, (size_t)a1);
      c->hint_read = 1;
      return 1;
    }
    case 0x02:
      if (a0 != 13u || a2 > RV_PUB_MAX - c->pub_len)
        return rv_fail("RV_ECALL", "WRITE: the fd is not 13 or the public values pass %u bytes", RV_PUB_MAX);
      p = rv_at(im, a1, a2, RV_R);
      if (p == NULL)
        return rv_fail("RV_MEM", "WRITE: no read access to %lu bytes at 0x%lx", (unsigned long)a2, (unsigned long)a1);
      if (a2 > 0)
        memcpy(c->pub + c->pub_len, p, (size_t)a2);
      c->pub_len += a2;
      return 1;
    case 0x10:
      if (a0 > 7u || (a1 >> 32) != 0 || ((c->commit_seen >> a0) & 1u) != 0)
        return rv_fail("RV_COMMIT", "COMMIT: a bad or second word index, or a value above 32 bits");
      c->commit[a0] = (uint32_t)a1;
      c->commit_seen |= 1u << a0;
      return 1;
    case 0x1A:
      if (a0 > 7u || a1 != 0 || ((c->deferred_seen >> a0) & 1u) != 0)
        return rv_fail("RV_COMMIT", "COMMIT_DEFERRED_PROOFS: a bad or second word index, or a value that is not 0");
      c->deferred_seen |= 1u << a0;
      return 1;
    case 0x00:
      return rv_halt(c);
    default:
      return rv_fail("RV_ECALL", "the syscall code 0x%lx is not in the allowlist", (unsigned long)code);
  }
}

/* 2 after a good HALT, 0 on a failure. x0 stays 0: no arm writes it. */
static int rv_run(RvImage *im, RvCpu *c) {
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
      return rv_fail("RV_MEM", "no fetch access at 0x%lx", (unsigned long)c->pc);
    if (!rv_legal(w))
      return rv_fail("RV_OPCODE", "the word 0x%08lx at 0x%lx is not in the allowlist", (unsigned long)w,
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
          return rv_fail("RV_MEM", "no read access to %lu bytes at 0x%lx", (unsigned long)size, (unsigned long)addr);
        v = size == 8u ? rv_u64(p) : (size == 4u ? rv_u32(p) : p[0]);
        break;
      case 0x23:
        size = f3 == 3u ? 8u : 4u;
        addr = a + rv_imm_s(w);
        p = (addr & (size - 1u)) == 0 ? rv_at(im, addr, size, RV_W) : NULL;
        if (p == NULL)
          return rv_fail("RV_MEM", "no write access to %lu bytes at 0x%lx", (unsigned long)size, (unsigned long)addr);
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
        rc = rv_ecall(im, c);
        if (rc != 1)
          return rc;
        c->pc += 4u;
        continue;
    }
    if (rd != 0)
      c->x[rd] = v;
    c->pc += 4u;
  }
  return rv_fail("RV_FUEL", "more than %lu instructions", (unsigned long)RV_FUEL_MAX);
}

/* One call on fresh .bss, stack, and hint-page bytes. Prints the result line. */
static int rv_call(RvImage *im, const unsigned char *hint, uint64_t hint_len, int has_hint) {
  static RvCpu c;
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
  if (rv_run(im, &c) != 2)
    return 0;
  status = rv_u64(c.pub);
  value = rv_u64(c.pub + 8);
  if (status > 2u || (status != 0 && value != 0))
    return rv_fail("RV_EXIT", "the status %lu with the value %lu is not a result", (unsigned long)status,
                   (unsigned long)value);
  switch (status) {
    case 0: printf("%llu\n", (unsigned long long)value); break;
    case 1: printf("Refused\n"); break;
    default: printf("status 2\n"); break;
  }
  return 1;
}

/* ---- Call modes ---- */

static unsigned char rv_hint[8u * RV_HINT_WORDS_MAX];

/* Decimal digits only. The value wraps modulo 2^64, as on each other target. */
static int rv_dec(const char *s, size_t n, uint64_t *out) {
  uint64_t v = 0;
  size_t i;
  for (i = 0; i < n; i++) {
    if (s[i] < '0' || s[i] > '9')
      return 0;
    v = v * 10u + (uint64_t)(s[i] - '0');
  }
  *out = v;
  return n > 0;
}

/* One `NAME [ARGS...]` line: the hint is the entry index and then the
 * arguments, 8 bytes each. A wrong argument count goes to the guest (H1). */
static int rv_line(RvImage *im, const char *line, size_t n) {
  RvEntry key = {(const unsigned char *)line, 0u, 0u};
  const RvEntry *entry;
  size_t pos;
  size_t words = 1;
  while (key.len < n && line[key.len] != ' ')
    key.len++;
  entry = bsearch(&key, im->entries, im->entry_count, sizeof *im->entries, rv_entry_compare);
  if (entry == NULL)
    return rv_usage("a line names an entry that the GRAFT note does not have");
  rv_put(rv_hint, entry->index, 8);
  for (pos = key.len; pos < n;) {
    size_t end = pos + 1u;
    uint64_t v = 0;
    while (end < n && line[end] != ' ')
      end++;
    if (words == RV_HINT_WORDS_MAX || !rv_dec(line + pos + 1u, end - pos - 1u, &v))
      return rv_usage("an argument is not a decimal number or the line has too many arguments");
    rv_put(rv_hint + 8u * words, v, 8);
    words++;
    pos = end;
  }
  return rv_call(im, rv_hint, 8u * (uint64_t)words, 1);
}

static int rv_batch(RvImage *im) {
  char *line = NULL;
  size_t cap = 0;
  ssize_t len;
  int ok = 1;
  while (ok && (len = getline(&line, &cap, stdin)) > 0) {
    size_t n = (size_t)len - (line[len - 1] == '\n' ? 1u : 0u);
    if (n > 0) ok = rv_line(im, line, n);
  }
  free(line);
  if (ok && !feof(stdin)) return rv_usage("cannot read a call line");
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

static int rv_raw(RvImage *im, const char *hex) {
  size_t n = strlen(hex);
  size_t i;
  if (n == 0 || (n & 1u) != 0 || n > 2u * sizeof rv_hint)
    return rv_usage("HEX must have an even number of digits, 2 or more");
  for (i = 0; i < n; i += 2u) {
    int hi = rv_hex((unsigned char)hex[i]);
    int lo = rv_hex((unsigned char)hex[i + 1u]);
    if (hi < 0 || lo < 0)
      return rv_usage("HEX has a character that is not a hex digit");
    rv_hint[i / 2u] = (unsigned char)(hi * 16 + lo);
  }
  return rv_call(im, rv_hint, n / 2u, 1);
}

int main(int argc, char **argv) {
  static RvImage im;
  const char *mode = argc >= 3 ? argv[2] : "";
  int check = argc == 3 && strcmp(mode, "--check") == 0;
  int run = argc == 3 && strcmp(mode, "--run") == 0;
  int none = argc == 3 && strcmp(mode, "--no-hint") == 0;
  int raw = argc == 4 && strcmp(mode, "--raw-hint") == 0;
  int ok;
  if (!check && !run && !none && !raw) {
    rv_usage("rvtool FILE --check | --run | --no-hint | --raw-hint HEX");
    return 2;
  }
  if (!rv_read(argv[1], &im) || !rv_parse(&im) || !rv_check_text(&im))
    return rv_exit_code;
  if (check) {
    printf("ok: %lu words, %lu entries\n", (unsigned long)(im.filesz[0] / 4u), (unsigned long)im.entry_count);
    return 0;
  }
  if (!rv_load(&im))
    return rv_exit_code;
  ok = run ? rv_batch(&im) : (raw ? rv_raw(&im, argv[3]) : rv_call(&im, rv_hint, 0, 0));
  if (fflush(stdout) != 0)
    return 1;
  return ok ? 0 : rv_exit_code;
}
