/* The SP1 v6.3.1 RV64IM ELF64 back end of slice S8.
   Emits a deterministic static RV64IM ELF64 image with a GRAFT PT_NOTE
   entry table, SHA-256 public-value commitment epilogue, and total ops. */
#include "riscv.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum {
  RV_REG_ZERO = 0,
  RV_REG_SP = 2,
  RV_REG_GP = 3,
  RV_REG_TP = 4,
  RV_REG_T0 = 5,
  RV_REG_T1 = 6,
  RV_REG_T2 = 7,
  RV_REG_S0 = 8,
  RV_REG_S1 = 9,
  RV_REG_A0 = 10,
  RV_REG_A1 = 11,
  RV_REG_A2 = 12,
  RV_REG_A3 = 13,
  RV_REG_A4 = 14,
  RV_REG_A5 = 15,
  RV_REG_S2 = 18,
  RV_REG_S3 = 19,
  RV_REG_S4 = 20,
  RV_REG_S5 = 21,
  RV_REG_S6 = 22,
  RV_REG_S7 = 23,
  RV_REG_S8 = 24,
  RV_REG_S9 = 25,
  RV_REG_S10 = 26,
  RV_REG_S11 = 27,
  RV_REG_T3 = 28
};

enum {
  RV_DEPTH_MAX = 200,
  RV_LOCALS_MAX = 255,
  RV_INST_MAX = 1 << 22,
  RV_JAL_RANGE = 1 << 18,
  RV_RODATA_BYTES = 288,
  RV_OUT_OFF = 0,
  RV_SHA_OFF = 16,
  RV_HEAP_OFF = 272
};

#define RV_STACK_TOP_HI ((uint32_t)0x78000u)
#define RV_TEXT_VADDR ((uint64_t)0x78001000u)
#define RV_PAGE_SIZE ((uint64_t)0x1000u)

static const uint32_t RV_SHA256_K[64] = {
  0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
  0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
  0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
  0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
  0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
  0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
  0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
  0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
  0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
  0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
  0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
  0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
  0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
  0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
  0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
  0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static const uint32_t RV_SHA256_IV[8] = {
  0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
  0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
};

typedef struct {
  uint32_t *words;
  size_t len;
  size_t cap;
  FILE *err;
  int failed;
  size_t bad_idx;
  size_t refused_idx;
  size_t ret_idx;
} RvBuf;

static void rv_fail(RvBuf *b, const char *code, const char *msg) {
  if (b->failed) return;
  b->failed = 1;
  if (b->err != NULL) {
    fprintf(b->err, "langc: %s: -: %s\n", code, msg);
  }
}

static uint32_t rv_enc_r(unsigned f7, unsigned rs2, unsigned rs1, unsigned f3, unsigned rd, unsigned op) {
  return ((uint32_t)(f7 & 0x7Fu) << 25) |
         ((uint32_t)(rs2 & 0x1Fu) << 20) |
         ((uint32_t)(rs1 & 0x1Fu) << 15) |
         ((uint32_t)(f3 & 0x7u) << 12) |
         ((uint32_t)(rd & 0x1Fu) << 7) |
         (uint32_t)(op & 0x7Fu);
}

static uint32_t rv_enc_i(int32_t imm, unsigned rs1, unsigned f3, unsigned rd, unsigned op) {
  uint32_t u = (uint32_t)imm;
  return ((u & 0xFFFu) << 20) |
         ((uint32_t)(rs1 & 0x1Fu) << 15) |
         ((uint32_t)(f3 & 0x7u) << 12) |
         ((uint32_t)(rd & 0x1Fu) << 7) |
         (uint32_t)(op & 0x7Fu);
}

static uint32_t rv_enc_u(uint32_t imm20, unsigned rd, unsigned op) {
  return ((imm20 & 0xFFFFFu) << 12) |
         ((uint32_t)(rd & 0x1Fu) << 7) |
         (uint32_t)(op & 0x7Fu);
}

static uint32_t rv_enc_s(int32_t imm, unsigned rs2, unsigned rs1, unsigned f3, unsigned op) {
  uint32_t u = (uint32_t)imm;
  return (((u >> 5) & 0x7Fu) << 25) |
         ((uint32_t)(rs2 & 0x1Fu) << 20) |
         ((uint32_t)(rs1 & 0x1Fu) << 15) |
         ((uint32_t)(f3 & 0x7u) << 12) |
         ((u & 0x1Fu) << 7) |
         (uint32_t)(op & 0x7Fu);
}

static uint32_t rv_enc_b(int32_t imm, unsigned rs2, unsigned rs1, unsigned f3) {
  uint32_t u = (uint32_t)imm;
  return (((u >> 12) & 1u) << 31) |
         (((u >> 5) & 0x3Fu) << 25) |
         ((uint32_t)(rs2 & 0x1Fu) << 20) |
         ((uint32_t)(rs1 & 0x1Fu) << 15) |
         ((uint32_t)(f3 & 0x7u) << 12) |
         (((u >> 1) & 0xFu) << 8) |
         (((u >> 11) & 1u) << 7) |
         (uint32_t)0x63u;
}

static uint32_t rv_enc_j(int32_t imm, unsigned rd) {
  uint32_t u = (uint32_t)imm;
  return (((u >> 20) & 1u) << 31) |
         (((u >> 1) & 0x3FFu) << 21) |
         (((u >> 11) & 1u) << 20) |
         (((u >> 12) & 0xFFu) << 12) |
         ((uint32_t)(rd & 0x1Fu) << 7) |
         (uint32_t)0x6Fu;
}

static void rv_emit(RvBuf *b, uint32_t word) {
  if (b->failed) return;
  if (b->len >= (size_t)RV_INST_MAX) {
    rv_fail(b, "RISCV_LIMIT", "the RISC-V text exceeds 4194304 instructions");
    return;
  }
  if (b->len == b->cap) {
    size_t ncap = b->cap == 0 ? 256u : b->cap * 2u;
    uint32_t *nw;
    if (ncap > (size_t)RV_INST_MAX) ncap = (size_t)RV_INST_MAX;
    nw = (uint32_t *)realloc(b->words, ncap * sizeof *nw);
    if (nw == NULL) {
      rv_fail(b, "OOM", "no memory for the RISC-V text");
      return;
    }
    b->words = nw;
    b->cap = ncap;
  }
  b->words[b->len++] = word;
}

/* Instruction emitters matching the E-7 allowlist. */
static void rv_lui(RvBuf *b, unsigned rd, uint32_t imm20) {
  rv_emit(b, rv_enc_u(imm20, rd, 0x37u));
}

static void rv_addi(RvBuf *b, unsigned rd, unsigned rs1, int32_t imm) {
  rv_emit(b, rv_enc_i(imm, rs1, 0u, rd, 0x13u));
}

static void rv_slli(RvBuf *b, unsigned rd, unsigned rs1, unsigned shamt) {
  rv_emit(b, rv_enc_i((int32_t)(shamt & 0x3Fu), rs1, 1u, rd, 0x13u));
}

static void rv_sltiu(RvBuf *b, unsigned rd, unsigned rs1, int32_t imm) {
  rv_emit(b, rv_enc_i(imm, rs1, 3u, rd, 0x13u));
}

static void rv_xori(RvBuf *b, unsigned rd, unsigned rs1, int32_t imm) {
  rv_emit(b, rv_enc_i(imm, rs1, 4u, rd, 0x13u));
}

static void rv_andi(RvBuf *b, unsigned rd, unsigned rs1, int32_t imm) {
  rv_emit(b, rv_enc_i(imm, rs1, 7u, rd, 0x13u));
}

static void rv_addiw(RvBuf *b, unsigned rd, unsigned rs1, int32_t imm) {
  rv_emit(b, rv_enc_i(imm, rs1, 0u, rd, 0x1Bu));
}

static void rv_slliw(RvBuf *b, unsigned rd, unsigned rs1, unsigned shamt) {
  rv_emit(b, rv_enc_i((int32_t)(shamt & 0x1Fu), rs1, 1u, rd, 0x1Bu));
}

static void rv_srliw(RvBuf *b, unsigned rd, unsigned rs1, unsigned shamt) {
  rv_emit(b, rv_enc_i((int32_t)(shamt & 0x1Fu), rs1, 5u, rd, 0x1Bu));
}

static void rv_ld(RvBuf *b, unsigned rd, unsigned rs1, int32_t imm) {
  rv_emit(b, rv_enc_i(imm, rs1, 3u, rd, 0x03u));
}

static void rv_lbu(RvBuf *b, unsigned rd, unsigned rs1, int32_t imm) {
  rv_emit(b, rv_enc_i(imm, rs1, 4u, rd, 0x03u));
}

static void rv_lwu(RvBuf *b, unsigned rd, unsigned rs1, int32_t imm) {
  rv_emit(b, rv_enc_i(imm, rs1, 6u, rd, 0x03u));
}

static void rv_sw(RvBuf *b, unsigned rs2, unsigned rs1, int32_t imm) {
  rv_emit(b, rv_enc_s(imm, rs2, rs1, 2u, 0x23u));
}

static void rv_sd(RvBuf *b, unsigned rs2, unsigned rs1, int32_t imm) {
  rv_emit(b, rv_enc_s(imm, rs2, rs1, 3u, 0x23u));
}

static void rv_add(RvBuf *b, unsigned rd, unsigned rs1, unsigned rs2) {
  rv_emit(b, rv_enc_r(0x00u, rs2, rs1, 0u, rd, 0x33u));
}

static void rv_sub(RvBuf *b, unsigned rd, unsigned rs1, unsigned rs2) {
  rv_emit(b, rv_enc_r(0x20u, rs2, rs1, 0u, rd, 0x33u));
}

static void rv_sltu(RvBuf *b, unsigned rd, unsigned rs1, unsigned rs2) {
  rv_emit(b, rv_enc_r(0x00u, rs2, rs1, 3u, rd, 0x33u));
}

static void rv_xor(RvBuf *b, unsigned rd, unsigned rs1, unsigned rs2) {
  rv_emit(b, rv_enc_r(0x00u, rs2, rs1, 4u, rd, 0x33u));
}

static void rv_or(RvBuf *b, unsigned rd, unsigned rs1, unsigned rs2) {
  rv_emit(b, rv_enc_r(0x00u, rs2, rs1, 6u, rd, 0x33u));
}

static void rv_and(RvBuf *b, unsigned rd, unsigned rs1, unsigned rs2) {
  rv_emit(b, rv_enc_r(0x00u, rs2, rs1, 7u, rd, 0x33u));
}

static void rv_mul(RvBuf *b, unsigned rd, unsigned rs1, unsigned rs2) {
  rv_emit(b, rv_enc_r(0x01u, rs2, rs1, 0u, rd, 0x33u));
}

static void rv_divu(RvBuf *b, unsigned rd, unsigned rs1, unsigned rs2) {
  rv_emit(b, rv_enc_r(0x01u, rs2, rs1, 5u, rd, 0x33u));
}

static void rv_remu(RvBuf *b, unsigned rd, unsigned rs1, unsigned rs2) {
  rv_emit(b, rv_enc_r(0x01u, rs2, rs1, 7u, rd, 0x33u));
}

static void rv_addw(RvBuf *b, unsigned rd, unsigned rs1, unsigned rs2) {
  rv_emit(b, rv_enc_r(0x00u, rs2, rs1, 0u, rd, 0x3Bu));
}

static void rv_beq(RvBuf *b, unsigned rs1, unsigned rs2, int32_t imm) {
  rv_emit(b, rv_enc_b(imm, rs2, rs1, 0u));
}

static void rv_bne(RvBuf *b, unsigned rs1, unsigned rs2, int32_t imm) {
  rv_emit(b, rv_enc_b(imm, rs2, rs1, 1u));
}

static void rv_bgeu(RvBuf *b, unsigned rs1, unsigned rs2, int32_t imm) {
  rv_emit(b, rv_enc_b(imm, rs2, rs1, 7u));
}

static void rv_ecall(RvBuf *b) {
  rv_emit(b, (uint32_t)0x00000073u);
}

static uint32_t rv_make_jal(RvBuf *b, size_t site, size_t target) {
  int64_t delta = (int64_t)target - (int64_t)site;
  if (delta < -(int64_t)RV_JAL_RANGE || delta >= (int64_t)RV_JAL_RANGE) {
    rv_fail(b, "RISCV_LIMIT", "a RISC-V jump exceeds the jal range");
    return 0u;
  }
  return rv_enc_j((int32_t)(delta * 4), RV_REG_ZERO);
}

static void rv_jal_to(RvBuf *b, size_t target) {
  uint32_t w;
  if (b->failed) return;
  w = rv_make_jal(b, b->len, target);
  if (!b->failed) rv_emit(b, w);
}

static size_t rv_fwd_jal(RvBuf *b, size_t prev_chain) {
  size_t site;
  if (b->failed) return 0u;
  site = b->len;
  rv_emit(b, (uint32_t)prev_chain);
  return b->failed ? 0u : site + 1u;
}

static void rv_bind(RvBuf *b, size_t chain) {
  size_t target = b->len;
  while (chain != 0u && !b->failed) {
    size_t site = chain - 1u;
    size_t next = (size_t)b->words[site];
    uint32_t w = rv_make_jal(b, site, target);
    if (b->failed) return;
    b->words[site] = w;
    chain = next;
  }
}

static uint64_t rv_asr64(uint64_t x, unsigned k) {
  uint64_t mask;
  if (k == 0u) return x;
  mask = (x >> 63) ? (~(uint64_t)0u << (64u - k)) : (uint64_t)0u;
  return (x >> k) | mask;
}

static unsigned rv_ctz64(uint64_t x) {
  unsigned n = 0u;
  if (x == 0u) return 64u;
  while ((x & (uint64_t)1u) == 0u) {
    x >>= 1;
    n++;
  }
  return n;
}

static void rv_li(RvBuf *b, unsigned rd, uint64_t v) {
  uint64_t lo, t, h;
  unsigned z;
  if (b->failed) return;
  if (v + (uint64_t)0x800u < (uint64_t)0x1000u) {
    rv_addi(b, rd, RV_REG_ZERO, (int32_t)(v & 0xFFFu));
    return;
  }
  if (v + ((uint64_t)1u << 31) < ((uint64_t)1u << 32)) {
    uint32_t hi20 = (uint32_t)(((v + (uint64_t)0x800u) >> 12) & 0xFFFFFu);
    uint32_t lo12 = (uint32_t)(v & 0xFFFu);
    rv_lui(b, rd, hi20);
    if (lo12 != 0u) {
      rv_addiw(b, rd, rd, (int32_t)lo12);
    }
    return;
  }
  lo = (v & (uint64_t)0xFFFu) - ((v & (uint64_t)0x800u) << 1);
  t = rv_asr64(v - lo, 12u);
  z = rv_ctz64(t);
  h = rv_asr64(t, z);
  rv_li(b, rd, h);
  rv_slli(b, rd, rd, 12u + z);
  if (lo != 0u) {
    rv_addi(b, rd, rd, (int32_t)(lo & 0xFFFu));
  }
}

/* 32-bit rotate right: rd = rotr(src, n), clobbers tmp. rd and tmp must not alias src. */
static void rv_rotr32(RvBuf *b, unsigned rd, unsigned tmp, unsigned src, unsigned n) {
  rv_srliw(b, rd, src, n);
  rv_slliw(b, tmp, src, 32u - n);
  rv_or(b, rd, rd, tmp);
}

/* Epilogue E1..E8: WRITE public values, SHA-256 commit, deferred commit, HALT(0). */
static void rv_emit_epi(RvBuf *b) {
  unsigned w, i;
  size_t loop;
  int32_t back;

  /* E1: WRITE(fd = 13, buf = gp, len = 16). */
  rv_addi(b, RV_REG_A0, RV_REG_ZERO, 13);
  rv_addi(b, RV_REG_A1, RV_REG_GP, 0);
  rv_addi(b, RV_REG_A2, RV_REG_ZERO, 16);
  rv_addi(b, RV_REG_T0, RV_REG_ZERO, 2);
  rv_ecall(b);

  /* E2: load 16 bytes of OUT_BUF as 4 big-endian u32 words + SHA-256 pad. */
  for (w = 0u; w < 4u; w++) {
    int32_t off = (int32_t)(4u * w);
    rv_lbu(b, RV_REG_T1, RV_REG_GP, off);
    rv_slli(b, RV_REG_T1, RV_REG_T1, 24u);
    rv_lbu(b, RV_REG_T2, RV_REG_GP, off + 1);
    rv_slli(b, RV_REG_T2, RV_REG_T2, 16u);
    rv_or(b, RV_REG_T1, RV_REG_T1, RV_REG_T2);
    rv_lbu(b, RV_REG_T2, RV_REG_GP, off + 2);
    rv_slli(b, RV_REG_T2, RV_REG_T2, 8u);
    rv_or(b, RV_REG_T1, RV_REG_T1, RV_REG_T2);
    rv_lbu(b, RV_REG_T2, RV_REG_GP, off + 3);
    rv_or(b, RV_REG_T1, RV_REG_T1, RV_REG_T2);
    rv_sw(b, RV_REG_T1, RV_REG_GP, RV_SHA_OFF + off);
  }
  rv_lui(b, RV_REG_T1, (uint32_t)0x80000u);
  rv_sw(b, RV_REG_T1, RV_REG_GP, RV_SHA_OFF + 16);
  for (w = 5u; w <= 14u; w++) {
    rv_sw(b, RV_REG_ZERO, RV_REG_GP, RV_SHA_OFF + (int32_t)(4u * w));
  }
  rv_addi(b, RV_REG_T1, RV_REG_ZERO, 128);
  rv_sw(b, RV_REG_T1, RV_REG_GP, RV_SHA_OFF + 60);

  /* E3: message schedule W[16..63]. */
  rv_addi(b, RV_REG_A3, RV_REG_GP, RV_SHA_OFF + 64);
  rv_addi(b, RV_REG_A4, RV_REG_GP, RV_SHA_OFF + 256);
  loop = b->len;
  /* s0(W[i-15]) -> t1 */
  rv_lwu(b, RV_REG_A0, RV_REG_A3, -60);
  rv_rotr32(b, RV_REG_T1, RV_REG_T2, RV_REG_A0, 7u);
  rv_rotr32(b, RV_REG_T2, RV_REG_T3, RV_REG_A0, 18u);
  rv_xor(b, RV_REG_T1, RV_REG_T1, RV_REG_T2);
  rv_srliw(b, RV_REG_T2, RV_REG_A0, 3u);
  rv_xor(b, RV_REG_T1, RV_REG_T1, RV_REG_T2);
  /* s1(W[i-2]) -> t2 */
  rv_lwu(b, RV_REG_A0, RV_REG_A3, -8);
  rv_rotr32(b, RV_REG_T2, RV_REG_T3, RV_REG_A0, 17u);
  rv_rotr32(b, RV_REG_A1, RV_REG_T3, RV_REG_A0, 19u);
  rv_xor(b, RV_REG_T2, RV_REG_T2, RV_REG_A1);
  rv_srliw(b, RV_REG_A1, RV_REG_A0, 10u);
  rv_xor(b, RV_REG_T2, RV_REG_T2, RV_REG_A1);
  /* W[i] = W[i-16] + s0 + W[i-7] + s1 */
  rv_lwu(b, RV_REG_A0, RV_REG_A3, -64);
  rv_addw(b, RV_REG_A0, RV_REG_A0, RV_REG_T1);
  rv_lwu(b, RV_REG_A1, RV_REG_A3, -28);
  rv_addw(b, RV_REG_A0, RV_REG_A0, RV_REG_A1);
  rv_addw(b, RV_REG_A0, RV_REG_A0, RV_REG_T2);
  rv_sw(b, RV_REG_A0, RV_REG_A3, 0);
  rv_addi(b, RV_REG_A3, RV_REG_A3, 4);
  back = (int32_t)((int64_t)loop - (int64_t)b->len) * 4;
  rv_bne(b, RV_REG_A3, RV_REG_A4, back);

  /* E4: load IV into a..h (x20..x27), run 64 compression rounds. */
  for (i = 0u; i < 8u; i++) {
    rv_lwu(b, RV_REG_S4 + i, RV_REG_TP, 256 + (int32_t)(4u * i));
  }
  rv_addi(b, RV_REG_A3, RV_REG_GP, RV_SHA_OFF);
  rv_addi(b, RV_REG_A4, RV_REG_TP, 0);
  rv_addi(b, RV_REG_A5, RV_REG_GP, RV_SHA_OFF + 256);
  loop = b->len;
  /* S1(e) -> t1 */
  rv_rotr32(b, RV_REG_T1, RV_REG_T2, RV_REG_S8, 6u);
  rv_rotr32(b, RV_REG_T2, RV_REG_T3, RV_REG_S8, 11u);
  rv_xor(b, RV_REG_T1, RV_REG_T1, RV_REG_T2);
  rv_rotr32(b, RV_REG_T2, RV_REG_T3, RV_REG_S8, 25u);
  rv_xor(b, RV_REG_T1, RV_REG_T1, RV_REG_T2);
  /* ch = g ^ (e & (f ^ g)) -> t2 */
  rv_xor(b, RV_REG_T2, RV_REG_S9, RV_REG_S10);
  rv_and(b, RV_REG_T2, RV_REG_S8, RV_REG_T2);
  rv_xor(b, RV_REG_T2, RV_REG_S10, RV_REG_T2);
  /* T1 = h + S1(e) + ch + K[i] + W[i] -> a0 */
  rv_addw(b, RV_REG_A0, RV_REG_S11, RV_REG_T1);
  rv_addw(b, RV_REG_A0, RV_REG_A0, RV_REG_T2);
  rv_lwu(b, RV_REG_T1, RV_REG_A4, 0);
  rv_addw(b, RV_REG_A0, RV_REG_A0, RV_REG_T1);
  rv_lwu(b, RV_REG_T2, RV_REG_A3, 0);
  rv_addw(b, RV_REG_A0, RV_REG_A0, RV_REG_T2);
  /* S0(a) -> t1 */
  rv_rotr32(b, RV_REG_T1, RV_REG_T2, RV_REG_S4, 2u);
  rv_rotr32(b, RV_REG_T2, RV_REG_T3, RV_REG_S4, 13u);
  rv_xor(b, RV_REG_T1, RV_REG_T1, RV_REG_T2);
  rv_rotr32(b, RV_REG_T2, RV_REG_T3, RV_REG_S4, 22u);
  rv_xor(b, RV_REG_T1, RV_REG_T1, RV_REG_T2);
  /* maj = (a & b) | (c & (a | b)) -> t2 */
  rv_and(b, RV_REG_T2, RV_REG_S4, RV_REG_S5);
  rv_or(b, RV_REG_T3, RV_REG_S4, RV_REG_S5);
  rv_and(b, RV_REG_T3, RV_REG_S6, RV_REG_T3);
  rv_or(b, RV_REG_T2, RV_REG_T2, RV_REG_T3);
  /* T2 = S0(a) + maj -> a1 */
  rv_addw(b, RV_REG_A1, RV_REG_T1, RV_REG_T2);
  /* Rotate state: h=g, g=f, f=e, e=d+T1, d=c, c=b, b=a, a=T1+T2 */
  rv_addi(b, RV_REG_S11, RV_REG_S10, 0);
  rv_addi(b, RV_REG_S10, RV_REG_S9, 0);
  rv_addi(b, RV_REG_S9, RV_REG_S8, 0);
  rv_addw(b, RV_REG_S8, RV_REG_S7, RV_REG_A0);
  rv_addi(b, RV_REG_S7, RV_REG_S6, 0);
  rv_addi(b, RV_REG_S6, RV_REG_S5, 0);
  rv_addi(b, RV_REG_S5, RV_REG_S4, 0);
  rv_addw(b, RV_REG_S4, RV_REG_A0, RV_REG_A1);
  rv_addi(b, RV_REG_A3, RV_REG_A3, 4);
  rv_addi(b, RV_REG_A4, RV_REG_A4, 4);
  back = (int32_t)((int64_t)loop - (int64_t)b->len) * 4;
  rv_bne(b, RV_REG_A3, RV_REG_A5, back);

  /* E5: H[i] = IV[i] + state[i], stored at 16 + 4*i(gp). */
  for (i = 0u; i < 8u; i++) {
    rv_lwu(b, RV_REG_T1, RV_REG_TP, 256 + (int32_t)(4u * i));
    rv_addw(b, RV_REG_T1, RV_REG_T1, RV_REG_S4 + i);
    rv_sw(b, RV_REG_T1, RV_REG_GP, RV_SHA_OFF + (int32_t)(4u * i));
  }

  /* E6: 8 x COMMIT(i, u32 LE of digest[4i..4i+4] zero-extended). */
  rv_addi(b, RV_REG_S4, RV_REG_ZERO, 0);
  rv_addi(b, RV_REG_S5, RV_REG_GP, RV_SHA_OFF);
  rv_addi(b, RV_REG_S6, RV_REG_ZERO, 8);
  loop = b->len;
  rv_lbu(b, RV_REG_A1, RV_REG_S5, 3);
  rv_lbu(b, RV_REG_T1, RV_REG_S5, 2);
  rv_slli(b, RV_REG_T1, RV_REG_T1, 8u);
  rv_or(b, RV_REG_A1, RV_REG_A1, RV_REG_T1);
  rv_lbu(b, RV_REG_T1, RV_REG_S5, 1);
  rv_slli(b, RV_REG_T1, RV_REG_T1, 16u);
  rv_or(b, RV_REG_A1, RV_REG_A1, RV_REG_T1);
  rv_lbu(b, RV_REG_T1, RV_REG_S5, 0);
  rv_slli(b, RV_REG_T1, RV_REG_T1, 24u);
  rv_or(b, RV_REG_A1, RV_REG_A1, RV_REG_T1);
  rv_addi(b, RV_REG_A0, RV_REG_S4, 0);
  rv_addi(b, RV_REG_T0, RV_REG_ZERO, 0x10);
  rv_ecall(b);
  rv_addi(b, RV_REG_S4, RV_REG_S4, 1);
  rv_addi(b, RV_REG_S5, RV_REG_S5, 4);
  back = (int32_t)((int64_t)loop - (int64_t)b->len) * 4;
  rv_bne(b, RV_REG_S4, RV_REG_S6, back);

  /* E7: 8 x COMMIT_DEFERRED_PROOFS(i, 0). */
  rv_addi(b, RV_REG_S4, RV_REG_ZERO, 0);
  rv_addi(b, RV_REG_S5, RV_REG_ZERO, 8);
  loop = b->len;
  rv_addi(b, RV_REG_A0, RV_REG_S4, 0);
  rv_addi(b, RV_REG_A1, RV_REG_ZERO, 0);
  rv_addi(b, RV_REG_T0, RV_REG_ZERO, 0x1A);
  rv_ecall(b);
  rv_addi(b, RV_REG_S4, RV_REG_S4, 1);
  back = (int32_t)((int64_t)loop - (int64_t)b->len) * 4;
  rv_bne(b, RV_REG_S4, RV_REG_S5, back);

  /* E8: HALT(0) + self-loop fallback. */
  rv_addi(b, RV_REG_A0, RV_REG_ZERO, 0);
  rv_addi(b, RV_REG_T0, RV_REG_ZERO, 0);
  rv_ecall(b);
  rv_emit(b, rv_enc_j(0, RV_REG_ZERO));
}

static void rv_emit_expr(RvBuf *b, const IrFunc *fn, const IrExpr *e, unsigned depth) {
  if (b->failed) return;
  if (depth > (unsigned)RV_DEPTH_MAX) {
    rv_fail(b, "RISCV_DEPTH", "the IR nests deeper than 200 levels");
    return;
  }
  switch (e->kind) {
    case IR_EXPR_CONST:
      rv_li(b, RV_REG_A0, e->value);
      return;
    case IR_EXPR_LOCAL:
      if (e->local >= fn->local_count) {
        rv_fail(b, "RISCV_LIMIT", "local index exceeds entry frame");
        return;
      }
      rv_ld(b, RV_REG_A0, RV_REG_S0, (int32_t)(8u * e->local));
      return;
    case IR_EXPR_LOAD: {
      uint64_t off = (uint64_t)e->field * 8u;
      rv_emit_expr(b, fn, e->left, depth + 1u);
      rv_add(b, RV_REG_A0, RV_REG_A0, RV_REG_S1);
      if (off < 2048u) {
        rv_ld(b, RV_REG_A0, RV_REG_A0, (int32_t)off);
      } else {
        rv_li(b, RV_REG_T1, off);
        rv_add(b, RV_REG_A0, RV_REG_A0, RV_REG_T1);
        rv_ld(b, RV_REG_A0, RV_REG_A0, 0);
      }
      return;
    }
    case IR_EXPR_BINARY:
      rv_emit_expr(b, fn, e->left, depth + 1u);
      rv_addi(b, RV_REG_SP, RV_REG_SP, -8);
      rv_sd(b, RV_REG_A0, RV_REG_SP, 0);
      rv_emit_expr(b, fn, e->right, depth + 1u);
      rv_ld(b, RV_REG_A1, RV_REG_SP, 0);
      rv_addi(b, RV_REG_SP, RV_REG_SP, 8);
      switch (e->op) {
        case IR_OP_ADD:
          rv_add(b, RV_REG_A0, RV_REG_A1, RV_REG_A0);
          return;
        case IR_OP_SUB:
          rv_sltu(b, RV_REG_T1, RV_REG_A1, RV_REG_A0);
          rv_sub(b, RV_REG_A0, RV_REG_A1, RV_REG_A0);
          rv_addi(b, RV_REG_T1, RV_REG_T1, -1);
          rv_and(b, RV_REG_A0, RV_REG_A0, RV_REG_T1);
          return;
        case IR_OP_MUL:
          rv_mul(b, RV_REG_A0, RV_REG_A1, RV_REG_A0);
          return;
        case IR_OP_EQ:
          rv_xor(b, RV_REG_A0, RV_REG_A1, RV_REG_A0);
          rv_sltiu(b, RV_REG_A0, RV_REG_A0, 1);
          return;
        case IR_OP_LE:
          rv_sltu(b, RV_REG_A0, RV_REG_A0, RV_REG_A1);
          rv_xori(b, RV_REG_A0, RV_REG_A0, 1);
          return;
        case IR_OP_ADD_CARRY:
          rv_add(b, RV_REG_T1, RV_REG_A1, RV_REG_A0);
          rv_sltu(b, RV_REG_A0, RV_REG_T1, RV_REG_A1);
          return;
        case IR_OP_DIV:
          rv_sltiu(b, RV_REG_T1, RV_REG_A0, 1);
          rv_or(b, RV_REG_T2, RV_REG_A0, RV_REG_T1);
          rv_divu(b, RV_REG_A0, RV_REG_A1, RV_REG_T2);
          return;
        case IR_OP_MOD:
          rv_sltiu(b, RV_REG_T1, RV_REG_A0, 1);
          rv_or(b, RV_REG_T2, RV_REG_A0, RV_REG_T1);
          rv_remu(b, RV_REG_T2, RV_REG_A1, RV_REG_T2);
          rv_addi(b, RV_REG_T1, RV_REG_T1, -1);
          rv_and(b, RV_REG_A0, RV_REG_T2, RV_REG_T1);
          return;
      }
      return;
  }
}

static void rv_emit_block(RvBuf *b, const IrFunc *fn, IrBlock block, unsigned depth);

static void rv_emit_stmt(RvBuf *b, const IrFunc *fn, const IrStmt *s, unsigned depth) {
  if (b->failed) return;
  if (depth > (unsigned)RV_DEPTH_MAX) {
    rv_fail(b, "RISCV_DEPTH", "the IR nests deeper than 200 levels");
    return;
  }
  switch (s->kind) {
    case IR_STMT_SET:
      if (s->local >= fn->local_count) {
        rv_fail(b, "RISCV_LIMIT", "local index exceeds entry frame");
        return;
      }
      rv_emit_expr(b, fn, s->expr, depth + 1u);
      rv_sd(b, RV_REG_A0, RV_REG_S0, (int32_t)(8u * s->local));
      return;
    case IR_STMT_ALLOC: {
      size_t k;
      uint64_t nbytes;
      if (s->local >= fn->local_count || (uint64_t)s->field_count > IR_HEAP_WORDS_MAX) {
        rv_fail(b, "RISCV_LIMIT", "allocation exceeds entry frame or heap bound");
        return;
      }
      nbytes = (uint64_t)s->field_count * 8u;
      rv_addi(b, RV_REG_S3, RV_REG_S2, 0);
      if (nbytes > 0u) {
        if (nbytes < 2048u) {
          rv_addi(b, RV_REG_S2, RV_REG_S2, (int32_t)nbytes);
        } else {
          rv_li(b, RV_REG_T1, nbytes);
          rv_add(b, RV_REG_S2, RV_REG_S2, RV_REG_T1);
        }
      }
      for (k = 0u; k < s->field_count && !b->failed; k++) {
        uint64_t off = (uint64_t)k * 8u;
        rv_emit_expr(b, fn, s->fields[k], depth + 1u);
        rv_add(b, RV_REG_T1, RV_REG_S3, RV_REG_S1);
        if (off < 2048u) {
          rv_sd(b, RV_REG_A0, RV_REG_T1, (int32_t)off);
        } else {
          rv_li(b, RV_REG_T2, off);
          rv_add(b, RV_REG_T1, RV_REG_T1, RV_REG_T2);
          rv_sd(b, RV_REG_A0, RV_REG_T1, 0);
        }
      }
      rv_sd(b, RV_REG_S3, RV_REG_S0, (int32_t)(8u * s->local));
      return;
    }
    case IR_STMT_IF: {
      size_t else_chain, end_chain;
      rv_emit_expr(b, fn, s->expr, depth + 1u);
      rv_bne(b, RV_REG_A0, RV_REG_ZERO, 8);
      else_chain = rv_fwd_jal(b, 0u);
      rv_emit_block(b, fn, s->body, depth + 1u);
      end_chain = rv_fwd_jal(b, 0u);
      rv_bind(b, else_chain);
      rv_emit_block(b, fn, s->otherwise, depth + 1u);
      rv_bind(b, end_chain);
      return;
    }
    case IR_STMT_SWITCH: {
      size_t k, end_chain = 0u;
      if (s->arm_count == 0u) return;
      rv_emit_expr(b, fn, s->expr, depth + 1u);
      for (k = 0u; k + 1u < s->arm_count && !b->failed; k++) {
        size_t next_chain;
        rv_li(b, RV_REG_T1, (uint64_t)k);
        rv_beq(b, RV_REG_A0, RV_REG_T1, 8);
        next_chain = rv_fwd_jal(b, 0u);
        rv_emit_block(b, fn, s->arms[k], depth + 1u);
        end_chain = rv_fwd_jal(b, end_chain);
        rv_bind(b, next_chain);
      }
      rv_emit_block(b, fn, s->arms[s->arm_count - 1u], depth + 1u);
      rv_bind(b, end_chain);
      return;
    }
    case IR_STMT_REPEAT: {
      size_t top, end_chain;
      if (s->counter >= fn->local_count) {
        rv_fail(b, "RISCV_LIMIT", "counter index exceeds entry frame");
        return;
      }
      rv_emit_expr(b, fn, s->expr, depth + 1u);
      rv_sd(b, RV_REG_A0, RV_REG_S0, (int32_t)(8u * s->counter));
      top = b->len;
      rv_ld(b, RV_REG_T1, RV_REG_S0, (int32_t)(8u * s->counter));
      rv_bne(b, RV_REG_T1, RV_REG_ZERO, 8);
      end_chain = rv_fwd_jal(b, 0u);
      rv_emit_block(b, fn, s->body, depth + 1u);
      rv_ld(b, RV_REG_T1, RV_REG_S0, (int32_t)(8u * s->counter));
      rv_addi(b, RV_REG_T1, RV_REG_T1, -1);
      rv_sd(b, RV_REG_T1, RV_REG_S0, (int32_t)(8u * s->counter));
      rv_jal_to(b, top);
      rv_bind(b, end_chain);
      return;
    }
    case IR_STMT_WHILE: {
      size_t top, end_chain;
      if (s->counter >= fn->local_count || s->local >= fn->local_count) {
        rv_fail(b, "RISCV_LIMIT", "loop local index exceeds entry frame");
        return;
      }
      rv_emit_expr(b, fn, s->expr, depth + 1u);
      rv_sd(b, RV_REG_A0, RV_REG_S0, (int32_t)(8u * s->counter));
      top = b->len;
      rv_ld(b, RV_REG_T1, RV_REG_S0, (int32_t)(8u * s->counter));
      rv_bne(b, RV_REG_T1, RV_REG_ZERO, 8);
      end_chain = rv_fwd_jal(b, 0u);
      rv_ld(b, RV_REG_T1, RV_REG_S0, (int32_t)(8u * s->local));
      rv_bne(b, RV_REG_T1, RV_REG_ZERO, 8);
      end_chain = rv_fwd_jal(b, end_chain);
      rv_emit_block(b, fn, s->body, depth + 1u);
      rv_ld(b, RV_REG_T1, RV_REG_S0, (int32_t)(8u * s->counter));
      rv_addi(b, RV_REG_T1, RV_REG_T1, -1);
      rv_sd(b, RV_REG_T1, RV_REG_S0, (int32_t)(8u * s->counter));
      rv_jal_to(b, top);
      rv_bind(b, end_chain);
      return;
    }
    case IR_STMT_RETURN:
      rv_emit_expr(b, fn, s->expr, depth + 1u);
      rv_jal_to(b, b->ret_idx);
      return;
  }
}

static void rv_emit_block(RvBuf *b, const IrFunc *fn, IrBlock block, unsigned depth) {
  size_t i;
  if (b->failed) return;
  if (depth > (unsigned)RV_DEPTH_MAX) {
    rv_fail(b, "RISCV_DEPTH", "the IR nests deeper than 200 levels");
    return;
  }
  for (i = 0u; i < block.count && !b->failed; i++) {
    rv_emit_stmt(b, fn, block.items[i], depth + 1u);
  }
}

static uint32_t rv_scalar_code(IrScalar sc) {
  switch (sc) {
    case IR_SCALAR_NAT: return 0u;
    case IR_SCALAR_FLAG: return 1u;
  }
  return 0u;
}

static void rv_emit_entry(RvBuf *b, const IrFunc *fn) {
  uint32_t frame = 16u * ((fn->local_count + 1u) / 2u);
  size_t p;
  uint32_t k;

  rv_li(b, RV_REG_T1, (uint64_t)8u * ((uint64_t)1u + (uint64_t)fn->param_count));
  rv_beq(b, RV_REG_S4, RV_REG_T1, 8);
  rv_jal_to(b, b->bad_idx);

  if (frame > 0u) {
    rv_addi(b, RV_REG_SP, RV_REG_SP, -(int32_t)frame);
  }
  rv_addi(b, RV_REG_S0, RV_REG_SP, 0);

  for (p = 0u; p < fn->param_count; p++) {
    rv_ld(b, RV_REG_T1, RV_REG_S5, (int32_t)(8u + 8u * p));
    rv_sd(b, RV_REG_T1, RV_REG_S0, (int32_t)(8u * p));
  }
  for (p = 0u; p < fn->param_count; p++) {
    switch (fn->params[p]) {
      case IR_SCALAR_NAT:
        break;
      case IR_SCALAR_FLAG:
        rv_ld(b, RV_REG_T1, RV_REG_S0, (int32_t)(8u * p));
        rv_sltiu(b, RV_REG_T1, RV_REG_T1, 2);
        rv_bne(b, RV_REG_T1, RV_REG_ZERO, 8);
        rv_jal_to(b, b->refused_idx);
        break;
    }
  }
  for (k = (uint32_t)fn->param_count; k < fn->local_count; k++) {
    rv_sd(b, RV_REG_ZERO, RV_REG_S0, (int32_t)(8u * k));
  }
  rv_addi(b, RV_REG_S1, RV_REG_GP, RV_HEAP_OFF);
  rv_addi(b, RV_REG_S2, RV_REG_ZERO, 0);

  rv_emit_block(b, fn, fn->body, 0u);
  rv_addi(b, RV_REG_A0, RV_REG_ZERO, 0);
  rv_jal_to(b, b->ret_idx);
}

static uint64_t rv_up4096(uint64_t x) {
  return (x + (RV_PAGE_SIZE - 1u)) & ~(RV_PAGE_SIZE - 1u);
}

static uint64_t rv_up4(uint64_t x) {
  return (x + 3u) & ~(uint64_t)3u;
}

static int rv_write_bytes(FILE *out, const void *data, size_t n) {
  return n == 0u || fwrite(data, 1u, n, out) == n;
}

static int rv_write_zeros(FILE *out, size_t n) {
  static const unsigned char ZEROS[256] = {0};
  while (n > 0u) {
    size_t chunk = n > sizeof ZEROS ? sizeof ZEROS : n;
    if (!rv_write_bytes(out, ZEROS, chunk)) return 0;
    n -= chunk;
  }
  return 1;
}

static int rv_put_u16(FILE *out, uint16_t v) {
  unsigned char buf[2];
  buf[0] = (unsigned char)(v & 0xFFu);
  buf[1] = (unsigned char)((v >> 8) & 0xFFu);
  return rv_write_bytes(out, buf, 2u);
}

static int rv_put_u32(FILE *out, uint32_t v) {
  unsigned char buf[4];
  buf[0] = (unsigned char)(v & 0xFFu);
  buf[1] = (unsigned char)((v >> 8) & 0xFFu);
  buf[2] = (unsigned char)((v >> 16) & 0xFFu);
  buf[3] = (unsigned char)((v >> 24) & 0xFFu);
  return rv_write_bytes(out, buf, 4u);
}

static int rv_put_u64(FILE *out, uint64_t v) {
  unsigned char buf[8];
  buf[0] = (unsigned char)(v & 0xFFu);
  buf[1] = (unsigned char)((v >> 8) & 0xFFu);
  buf[2] = (unsigned char)((v >> 16) & 0xFFu);
  buf[3] = (unsigned char)((v >> 24) & 0xFFu);
  buf[4] = (unsigned char)((v >> 32) & 0xFFu);
  buf[5] = (unsigned char)((v >> 40) & 0xFFu);
  buf[6] = (unsigned char)((v >> 48) & 0xFFu);
  buf[7] = (unsigned char)((v >> 56) & 0xFFu);
  return rv_write_bytes(out, buf, 8u);
}

static int rv_put_phdr(FILE *out, uint32_t type, uint32_t flags,
                       uint64_t offset, uint64_t vaddr,
                       uint64_t filesz, uint64_t memsz, uint64_t align) {
  return rv_put_u32(out, type) &&
         rv_put_u32(out, flags) &&
         rv_put_u64(out, offset) &&
         rv_put_u64(out, vaddr) &&
         rv_put_u64(out, vaddr) &&
         rv_put_u64(out, filesz) &&
         rv_put_u64(out, memsz) &&
         rv_put_u64(out, align);
}

int riscv_write(const IrProgram *prog, FILE *out, FILE *err) {
  RvBuf b;
  size_t i, p;
  size_t max_params = 0u;
  uint64_t max_heap_words = 0u;
  uint64_t in_bytes, in_off, heap_bytes, bss_bytes;
  uint64_t desc_bytes = 8u;
  size_t *entry_idx = NULL;
  size_t epi_chain, start_idx, gp_patch, tp_patch;
  uint64_t text_bytes, text_padded, ro_off, ro_vaddr, bss_vaddr, note_off, file_size;
  int io_ok = 1;

  memset(&b, 0, sizeof b);
  b.err = err;

  if (prog == NULL || out == NULL) {
    rv_fail(&b, "IO", "cannot write the RISC-V ELF");
    return 0;
  }

  /* Validate per-entry limits and compute BSS and GRAFT note sizes. */
  if (prog->func_count > (size_t)RV_INST_MAX) {
    rv_fail(&b, "RISCV_LIMIT", "entry count exceeds the RISC-V limit");
    return 0;
  }
  for (i = 0u; i < prog->func_count; i++) {
    const IrFunc *fn = &prog->funcs[i];
    size_t nlen;
    if (fn->local_count > (uint32_t)RV_LOCALS_MAX || fn->param_count > (size_t)fn->local_count) {
      rv_fail(&b, "RISCV_LIMIT", "entry frame exceeds 255 locals");
      return 0;
    }
    if (fn->heap_words > IR_HEAP_WORDS_MAX) {
      rv_fail(&b, "RISCV_LIMIT", "entry heap exceeds the static heap limit");
      return 0;
    }
    if (fn->param_count > max_params) max_params = fn->param_count;
    if (fn->heap_words > max_heap_words) max_heap_words = fn->heap_words;
    nlen = fn->name == NULL ? 0u : strlen(fn->name);
    if (nlen > (size_t)0x01000000u || desc_bytes > (uint64_t)0x70000000u) {
      rv_fail(&b, "RISCV_LIMIT", "GRAFT note exceeds size limit");
      return 0;
    }
    desc_bytes += 12u + rv_up4((uint64_t)nlen) + rv_up4((uint64_t)fn->param_count);
  }

  in_bytes = (uint64_t)8u * ((uint64_t)1u + (uint64_t)max_params);
  heap_bytes = (uint64_t)8u * (max_heap_words > 0u ? max_heap_words : (uint64_t)1u);
  bss_bytes = (uint64_t)RV_HEAP_OFF + heap_bytes;
  in_off = rv_up4096(bss_bytes);

  if (prog->func_count > 0u) {
    entry_idx = (size_t *)malloc(prog->func_count * sizeof *entry_idx);
    if (entry_idx == NULL) {
      rv_fail(&b, "OOM", "no memory for the RISC-V text");
      return 0;
    }
  }

  /* Code order: BAD, REFUSED, RET, EPI, entry 0.., _start. */
  b.bad_idx = b.len;
  rv_addi(&b, RV_REG_T1, RV_REG_ZERO, 2);
  rv_sd(&b, RV_REG_T1, RV_REG_GP, RV_OUT_OFF);
  rv_sd(&b, RV_REG_ZERO, RV_REG_GP, RV_OUT_OFF + 8);
  epi_chain = rv_fwd_jal(&b, 0u);

  b.refused_idx = b.len;
  rv_addi(&b, RV_REG_T1, RV_REG_ZERO, 1);
  rv_sd(&b, RV_REG_T1, RV_REG_GP, RV_OUT_OFF);
  rv_sd(&b, RV_REG_ZERO, RV_REG_GP, RV_OUT_OFF + 8);
  epi_chain = rv_fwd_jal(&b, epi_chain);

  b.ret_idx = b.len;
  rv_sd(&b, RV_REG_ZERO, RV_REG_GP, RV_OUT_OFF);
  rv_sd(&b, RV_REG_A0, RV_REG_GP, RV_OUT_OFF + 8);

  rv_bind(&b, epi_chain);
  rv_emit_epi(&b);

  for (i = 0u; i < prog->func_count && !b.failed; i++) {
    entry_idx[i] = b.len;
    rv_emit_entry(&b, &prog->funcs[i]);
  }

  /* _start: stack/gp/tp setup, HINT_LEN, length check, HINT_READ, dispatch. */
  start_idx = b.len;
  rv_lui(&b, RV_REG_SP, RV_STACK_TOP_HI);
  gp_patch = b.len;
  rv_lui(&b, RV_REG_GP, 0u);
  tp_patch = b.len;
  rv_lui(&b, RV_REG_TP, 0u);

  rv_addi(&b, RV_REG_T0, RV_REG_ZERO, 0xF0);
  rv_ecall(&b);
  rv_addi(&b, RV_REG_S4, RV_REG_T0, 0);
  rv_andi(&b, RV_REG_T1, RV_REG_S4, 7);
  rv_beq(&b, RV_REG_T1, RV_REG_ZERO, 8);
  rv_jal_to(&b, b.bad_idx);
  rv_addi(&b, RV_REG_T1, RV_REG_S4, -8);
  rv_li(&b, RV_REG_T2, in_bytes - (uint64_t)8u);
  rv_bgeu(&b, RV_REG_T2, RV_REG_T1, 8);
  rv_jal_to(&b, b.bad_idx);
  rv_li(&b, RV_REG_S5, in_off);
  rv_add(&b, RV_REG_S5, RV_REG_GP, RV_REG_S5);
  rv_addi(&b, RV_REG_A0, RV_REG_S5, 0);
  rv_addi(&b, RV_REG_A1, RV_REG_S4, 0);
  rv_addi(&b, RV_REG_T0, RV_REG_ZERO, 0xF1);
  rv_ecall(&b);
  rv_ld(&b, RV_REG_T3, RV_REG_S5, 0);

  for (i = 0u; i < prog->func_count && !b.failed; i++) {
    rv_li(&b, RV_REG_T1, (uint64_t)i);
    rv_bne(&b, RV_REG_T3, RV_REG_T1, 8);
    rv_jal_to(&b, entry_idx[i]);
  }
  rv_jal_to(&b, b.bad_idx);

  if (b.failed) {
    free(entry_idx);
    free(b.words);
    return 0;
  }

  /* Patch gp and tp now that N = b.len is final. */
  text_bytes = (uint64_t)b.len * 4u;
  text_padded = rv_up4096(text_bytes);
  ro_off = RV_PAGE_SIZE + text_padded;
  ro_vaddr = RV_TEXT_VADDR + text_padded;
  bss_vaddr = ro_vaddr + RV_PAGE_SIZE;
  note_off = ro_off + (uint64_t)RV_RODATA_BYTES;
  file_size = note_off + (uint64_t)20u + desc_bytes;

  b.words[gp_patch] = rv_enc_u((uint32_t)(bss_vaddr >> 12), RV_REG_GP, 0x37u);
  b.words[tp_patch] = rv_enc_u((uint32_t)(ro_vaddr >> 12), RV_REG_TP, 0x37u);

  /* Serialize Elf64_Ehdr (64 B). */
  {
    static const unsigned char E_IDENT[16] = {
      0x7Fu, 0x45u, 0x4Cu, 0x46u, 0x02u, 0x01u, 0x01u, 0x00u,
      0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u
    };
    io_ok = io_ok && rv_write_bytes(out, E_IDENT, 16u);
    io_ok = io_ok && rv_put_u16(out, 2u);
    io_ok = io_ok && rv_put_u16(out, 243u);
    io_ok = io_ok && rv_put_u32(out, 1u);
    io_ok = io_ok && rv_put_u64(out, RV_TEXT_VADDR + (uint64_t)start_idx * 4u);
    io_ok = io_ok && rv_put_u64(out, 64u);
    io_ok = io_ok && rv_put_u64(out, 0u);
    io_ok = io_ok && rv_put_u32(out, 0u);
    io_ok = io_ok && rv_put_u16(out, 64u);
    io_ok = io_ok && rv_put_u16(out, 56u);
    io_ok = io_ok && rv_put_u16(out, 4u);
    io_ok = io_ok && rv_put_u16(out, 0u);
    io_ok = io_ok && rv_put_u16(out, 0u);
    io_ok = io_ok && rv_put_u16(out, 0u);
  }

  /* Serialize 4 Elf64_Phdr entries (224 B). */
  io_ok = io_ok && rv_put_phdr(out, 1u, 5u, RV_PAGE_SIZE, RV_TEXT_VADDR, text_bytes, text_bytes, RV_PAGE_SIZE);
  io_ok = io_ok && rv_put_phdr(out, 1u, 4u, ro_off, ro_vaddr, RV_RODATA_BYTES, RV_RODATA_BYTES, RV_PAGE_SIZE);
  io_ok = io_ok && rv_put_phdr(out, 1u, 6u, file_size, bss_vaddr, 0u, bss_bytes, RV_PAGE_SIZE);
  io_ok = io_ok && rv_put_phdr(out, 4u, 4u, note_off, 0u, (uint64_t)20u + desc_bytes, (uint64_t)20u + desc_bytes, 4u);

  /* Pad 288 .. 0x1000. */
  io_ok = io_ok && rv_write_zeros(out, (size_t)RV_PAGE_SIZE - 288u);

  /* Emit .text and pad to RO_OFF. */
  for (i = 0u; i < b.len && io_ok; i++) {
    io_ok = rv_put_u32(out, b.words[i]);
  }
  io_ok = io_ok && rv_write_zeros(out, (size_t)(text_padded - text_bytes));

  /* Emit .rodata (K[64], IV[8]). */
  for (i = 0u; i < 64u && io_ok; i++) {
    io_ok = rv_put_u32(out, RV_SHA256_K[i]);
  }
  for (i = 0u; i < 8u && io_ok; i++) {
    io_ok = rv_put_u32(out, RV_SHA256_IV[i]);
  }

  /* Emit GRAFT PT_NOTE (20 + D bytes). */
  {
    static const unsigned char NOTE_NAME[8] = {'G', 'R', 'A', 'F', 'T', 0u, 0u, 0u};
    io_ok = io_ok && rv_put_u32(out, 6u);
    io_ok = io_ok && rv_put_u32(out, (uint32_t)desc_bytes);
    io_ok = io_ok && rv_put_u32(out, 1u);
    io_ok = io_ok && rv_write_bytes(out, NOTE_NAME, 8u);
    io_ok = io_ok && rv_put_u32(out, 1u);
    io_ok = io_ok && rv_put_u32(out, (uint32_t)prog->func_count);
    for (i = 0u; i < prog->func_count && io_ok; i++) {
      const IrFunc *fn = &prog->funcs[i];
      size_t nlen = fn->name == NULL ? 0u : strlen(fn->name);
      size_t npad = (4u - (nlen & 3u)) & 3u;
      size_t ppad = (4u - (fn->param_count & 3u)) & 3u;
      io_ok = io_ok && rv_put_u32(out, (uint32_t)nlen);
      io_ok = io_ok && rv_write_bytes(out, fn->name, nlen);
      io_ok = io_ok && rv_write_zeros(out, npad);
      io_ok = io_ok && rv_put_u32(out, (uint32_t)fn->param_count);
      io_ok = io_ok && rv_put_u32(out, rv_scalar_code(fn->result));
      for (p = 0u; p < fn->param_count && io_ok; p++) {
        unsigned char kind = (unsigned char)rv_scalar_code(fn->params[p]);
        io_ok = rv_write_bytes(out, &kind, 1u);
      }
      io_ok = io_ok && rv_write_zeros(out, ppad);
    }
  }

  if (io_ok) {
    io_ok = fflush(out) == 0 && !ferror(out);
  }
  free(entry_idx);
  free(b.words);
  if (!io_ok) {
    rv_fail(&b, "IO", "cannot write the RISC-V ELF");
    return 0;
  }
  return 1;
}
