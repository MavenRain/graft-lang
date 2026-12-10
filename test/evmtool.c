/* Independent EVM anchor verifier, subset interpreter, suite and txn/v1
   calldata bridge for slice S9 (Q-S9-1..4 (a)).

   Modes:
     evmtool verify FILE             verify hex creation code (allowlist, jumps, sizes)
     evmtool suite [FILE]            run pins, interpreter suite and bad bytecode rows
     evmtool calldata TXN            encode graft-lang/txn/v1 as anchor calldata hex
     evmtool txn-run FILE TXN        deploy FILE at txn base_root and run txn lifecycle
     evmtool dump-txn FILE TXN       print hex fields for optional geth evm differential */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "base/keccak.h"
#include "base/sha256.h"
#include "db/txn.h"
#include "evm.h"

enum {
  EVM_MEM_CAP = 65536u,
  EVM_STACK_CAP = 1024u,
  EVM_STEP_CAP = 100000u,
  EVM_STORE_CAP = 4096u,
  EVM_LOG_CAP = 64u,
  EVM_LOG_DATA_CAP = 256u,
  EVM_HEX_FILE_MAX = 131072u
};

/* ---- Hex and byte helpers ---- */

static int hex_nibble_lower(int c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

static void bytes_to_hex(const unsigned char *src, size_t n, char *dst) {
  static const char hex[] = "0123456789abcdef";
  size_t i;
  for (i = 0u; i < n; i++) {
    dst[2u * i] = hex[(src[i] >> 4) & 15u];
    dst[2u * i + 1u] = hex[src[i] & 15u];
  }
  dst[2u * n] = '\0';
}

static void print_hex(const unsigned char *src, size_t n, FILE *out) {
  static const char hex[] = "0123456789abcdef";
  size_t i;
  for (i = 0u; i < n; i++) {
    fputc(hex[(src[i] >> 4) & 15u], out);
    fputc(hex[src[i] & 15u], out);
  }
}

static int read_file_bytes(const char *path, size_t limit,
                           unsigned char **buf_out, size_t *len_out) {
  FILE *f = fopen(path, "rb");
  unsigned char *buf;
  size_t cap = 4096u;
  size_t len = 0u;
  if (f == NULL) return 0;
  buf = (unsigned char *)malloc(cap);
  if (buf == NULL) {
    fclose(f);
    return 0;
  }
  for (;;) {
    size_t space = cap - len;
    size_t got = fread(buf + len, 1u, space, f);
    len += got;
    if (got < space) {
      if (ferror(f)) {
        free(buf);
        fclose(f);
        return 0;
      }
      break;
    }
    if (len >= limit) {
      int extra = fgetc(f);
      if (extra != EOF) {
        free(buf);
        fclose(f);
        return 0;
      }
      break;
    }
    cap = cap * 2u;
    if (cap > limit) cap = limit;
    {
      unsigned char *grown = (unsigned char *)realloc(buf, cap);
      if (grown == NULL) {
        free(buf);
        fclose(f);
        return 0;
      }
      buf = grown;
    }
  }
  fclose(f);
  *buf_out = buf;
  *len_out = len;
  return 1;
}

/* ---- Independent static verifier (Q-S9-4 (a)) ---- */

typedef enum {
  EV_OK = 0,
  EV_HEX,
  EV_SIZE,
  EV_LAYOUT,
  EV_OPCODE,
  EV_TRUNC_PUSH,
  EV_DYN_JUMP,
  EV_BAD_JUMP
} EvmVerifyCode;

static const char *verify_code_name(EvmVerifyCode c) {
  switch (c) {
    case EV_OK: return "OK";
    case EV_HEX: return "EVM_HEX";
    case EV_SIZE: return "EVM_SIZE";
    case EV_LAYOUT: return "EVM_LAYOUT";
    case EV_OPCODE: return "EVM_OPCODE";
    case EV_TRUNC_PUSH: return "EVM_TRUNC_PUSH";
    case EV_DYN_JUMP: return "EVM_DYN_JUMP";
    case EV_BAD_JUMP: return "EVM_BAD_JUMP";
  }
  return "EVM_UNKNOWN";
}

/* Closed Constantinople allowlist from S9-DESIGN.md (Q-S9-4 (a)). */
static int opcode_allowed(unsigned op) {
  if (op >= 0x60u && op <= 0x7fu) return 1; /* PUSH1..PUSH32 (no PUSH0 0x5f) */
  if (op >= 0x80u && op <= 0x8fu) return 1; /* DUP1..DUP16 */
  if (op >= 0x90u && op <= 0x9fu) return 1; /* SWAP1..SWAP16 */
  switch (op) {
    case 0x00u: /* STOP */
    case 0x01u: /* ADD */
    case 0x02u: /* MUL */
    case 0x03u: /* SUB */
    case 0x10u: /* LT */
    case 0x11u: /* GT */
    case 0x14u: /* EQ */
    case 0x15u: /* ISZERO */
    case 0x1bu: /* SHL */
    case 0x1cu: /* SHR */
    case 0x20u: /* SHA3 */
    case 0x33u: /* CALLER */
    case 0x34u: /* CALLVALUE */
    case 0x35u: /* CALLDATALOAD */
    case 0x36u: /* CALLDATASIZE */
    case 0x38u: /* CODESIZE */
    case 0x39u: /* CODECOPY */
    case 0x50u: /* POP */
    case 0x51u: /* MLOAD */
    case 0x52u: /* MSTORE */
    case 0x54u: /* SLOAD */
    case 0x55u: /* SSTORE */
    case 0x56u: /* JUMP */
    case 0x57u: /* JUMPI */
    case 0x5bu: /* JUMPDEST */
    case 0xa2u: /* LOG2 */
    case 0xf3u: /* RETURN */
    case 0xfdu: /* REVERT */
      return 1;
    default:
      return 0;
  }
}

/* Strict lowercase even-length hex with one trailing newline. */
static EvmVerifyCode decode_strict_hex(const unsigned char *raw, size_t raw_len,
                                       unsigned char **bytes_out, size_t *len_out,
                                       char *msg, size_t msg_cap) {
  size_t hex_len;
  size_t out_len;
  size_t i;
  unsigned char *out;
  if (raw_len < 3u || raw[raw_len - 1u] != '\n') {
    snprintf(msg, msg_cap, "hex file must be non-empty lowercase hex with one trailing newline");
    return EV_HEX;
  }
  hex_len = raw_len - 1u;
  if ((hex_len & 1u) != 0u) {
    snprintf(msg, msg_cap, "odd hex length %lu", (unsigned long)hex_len);
    return EV_HEX;
  }
  out_len = hex_len / 2u;
  out = (unsigned char *)malloc(out_len > 0u ? out_len : 1u);
  if (out == NULL) {
    snprintf(msg, msg_cap, "out of memory");
    return EV_SIZE;
  }
  for (i = 0u; i < out_len; i++) {
    int hi = hex_nibble_lower(raw[2u * i]);
    int lo = hex_nibble_lower(raw[2u * i + 1u]);
    if (hi < 0 || lo < 0) {
      free(out);
      snprintf(msg, msg_cap, "non-lowercase-hex byte at offset %lu", (unsigned long)(2u * i));
      return EV_HEX;
    }
    out[i] = (unsigned char)((hi << 4) | lo);
  }
  *bytes_out = out;
  *len_out = out_len;
  return EV_OK;
}

static EvmVerifyCode verify_region(const unsigned char *code, size_t len, size_t max_len,
                                   const char *region, char *msg, size_t msg_cap) {
  unsigned char *is_instr;
  unsigned char *is_dest;
  size_t pc = 0u;
  if (len == 0u || len > max_len) {
    snprintf(msg, msg_cap, "%s size %lu outside 1..%lu", region,
             (unsigned long)len, (unsigned long)max_len);
    return EV_SIZE;
  }
  is_instr = (unsigned char *)calloc(len, 1u);
  is_dest = (unsigned char *)calloc(len, 1u);
  if (is_instr == NULL || is_dest == NULL) {
    free(is_instr);
    free(is_dest);
    snprintf(msg, msg_cap, "out of memory");
    return EV_SIZE;
  }
  while (pc < len) {
    unsigned op = code[pc];
    if (!opcode_allowed(op)) {
      snprintf(msg, msg_cap, "%s banned opcode 0x%02x at pc %lu", region, op, (unsigned long)pc);
      free(is_instr);
      free(is_dest);
      return EV_OPCODE;
    }
    is_instr[pc] = 1u;
    if (op == 0x5bu) is_dest[pc] = 1u;
    if (op >= 0x60u && op <= 0x7fu) {
      size_t imm = (size_t)(op - 0x5fu);
      if (pc + 1u + imm > len) {
        snprintf(msg, msg_cap, "%s truncated PUSH%lu at pc %lu", region,
                 (unsigned long)imm, (unsigned long)pc);
        free(is_instr);
        free(is_dest);
        return EV_TRUNC_PUSH;
      }
      pc += 1u + imm;
    } else {
      pc++;
    }
  }
  pc = 0u;
  while (pc < len) {
    unsigned op = code[pc];
    if (op == 0x56u || op == 0x57u) {
      if (pc < 3u || !is_instr[pc - 3u] || code[pc - 3u] != 0x61u) {
        snprintf(msg, msg_cap, "%s dynamic jump 0x%02x at pc %lu", region, op, (unsigned long)pc);
        free(is_instr);
        free(is_dest);
        return EV_DYN_JUMP;
      }
      {
        size_t dest = ((size_t)code[pc - 2u] << 8) | (size_t)code[pc - 1u];
        if (dest >= len || !is_dest[dest]) {
          snprintf(msg, msg_cap, "%s jump at pc %lu targets non-JUMPDEST %lu", region,
                   (unsigned long)pc, (unsigned long)dest);
          free(is_instr);
          free(is_dest);
          return EV_BAD_JUMP;
        }
      }
    }
    if (op >= 0x60u && op <= 0x7fu) {
      pc += 1u + (size_t)(op - 0x5fu);
    } else {
      pc++;
    }
  }
  free(is_instr);
  free(is_dest);
  return EV_OK;
}

/* Finds the constructor's CODECOPY + RETURN split independently of evm_image,
   then verifies both constructor and runtime regions. */
static EvmVerifyCode verify_creation(const unsigned char *code, size_t len,
                                     size_t *rt_off_out, size_t *rt_len_out,
                                     char *msg, size_t msg_cap) {
  size_t pc = 0u;
  int found = 0;
  size_t rt_off = 0u;
  size_t rt_len = 0u;
  EvmVerifyCode rc;

  if (len == 0u || len + 32u > EVM_INITCODE_MAX) {
    snprintf(msg, msg_cap, "creation size %lu (+32 arg) outside 1..%u",
             (unsigned long)len, (unsigned)EVM_INITCODE_MAX);
    return EV_SIZE;
  }

  /* Walk instructions to locate:
     PUSH2 rt_len; PUSH2 rt_off; PUSH1 0; CODECOPY; PUSH2 rt_len; PUSH1 0; RETURN */
  while (pc < len) {
    unsigned op = code[pc];
    if (pc + 15u <= len &&
        code[pc] == 0x61u && code[pc + 3u] == 0x61u &&
        code[pc + 6u] == 0x60u && code[pc + 7u] == 0x00u && code[pc + 8u] == 0x39u &&
        code[pc + 9u] == 0x61u && code[pc + 12u] == 0x60u &&
        code[pc + 13u] == 0x00u && code[pc + 14u] == 0xf3u) {
      size_t sz1 = ((size_t)code[pc + 1u] << 8) | (size_t)code[pc + 2u];
      size_t off = ((size_t)code[pc + 4u] << 8) | (size_t)code[pc + 5u];
      size_t sz2 = ((size_t)code[pc + 10u] << 8) | (size_t)code[pc + 11u];
      if (sz1 == sz2 && off >= pc + 15u && off <= len && sz1 <= len - off && off + sz1 == len) {
        rt_off = off;
        rt_len = sz1;
        found = 1;
        break;
      }
    }
    if (op >= 0x60u && op <= 0x7fu) {
      size_t imm = (size_t)(op - 0x5fu);
      if (pc + 1u + imm > len) {
        snprintf(msg, msg_cap, "constructor truncated PUSH%lu at pc %lu",
                 (unsigned long)imm, (unsigned long)pc);
        return EV_TRUNC_PUSH;
      }
      pc += 1u + imm;
    } else {
      pc++;
    }
  }

  if (!found) {
    snprintf(msg, msg_cap, "cannot locate constructor CODECOPY/RETURN split");
    return EV_LAYOUT;
  }
  if (rt_len == 0u || rt_len > EVM_RUNTIME_MAX) {
    snprintf(msg, msg_cap, "runtime size %lu outside 1..%u",
             (unsigned long)rt_len, (unsigned)EVM_RUNTIME_MAX);
    return EV_SIZE;
  }

  rc = verify_region(code, rt_off, EVM_INITCODE_MAX, "constructor", msg, msg_cap);
  if (rc != EV_OK) return rc;
  rc = verify_region(code + rt_off, rt_len, EVM_RUNTIME_MAX, "runtime", msg, msg_cap);
  if (rc != EV_OK) return rc;

  if (rt_off_out != NULL) *rt_off_out = rt_off;
  if (rt_len_out != NULL) *rt_len_out = rt_len;
  return EV_OK;
}

/* ---- 256-bit arithmetic (strict C99, integer-only) ---- */

typedef struct {
  uint64_t w[4]; /* w[0] least significant, w[3] most significant */
} U256;

static U256 u256_zero(void) {
  U256 r;
  r.w[0] = 0u; r.w[1] = 0u; r.w[2] = 0u; r.w[3] = 0u;
  return r;
}

static U256 u256_from_u64(uint64_t x) {
  U256 r = u256_zero();
  r.w[0] = x;
  return r;
}

static U256 u256_from_be(const unsigned char b[32]) {
  U256 r;
  int i, j;
  for (i = 0; i < 4; i++) {
    uint64_t v = 0u;
    int base = (3 - i) * 8;
    for (j = 0; j < 8; j++) {
      v = (v << 8) | (uint64_t)b[base + j];
    }
    r.w[i] = v;
  }
  return r;
}

static void u256_to_be(U256 v, unsigned char out[32]) {
  int i, j;
  for (i = 0; i < 4; i++) {
    uint64_t limb = v.w[i];
    int base = (3 - i) * 8;
    for (j = 7; j >= 0; j--) {
      out[base + j] = (unsigned char)(limb & 0xffu);
      limb >>= 8;
    }
  }
}

static int u256_is_zero(U256 a) {
  return (a.w[0] | a.w[1] | a.w[2] | a.w[3]) == 0u;
}

static int u256_cmp(U256 a, U256 b) {
  int i;
  for (i = 3; i >= 0; i--) {
    if (a.w[i] < b.w[i]) return -1;
    if (a.w[i] > b.w[i]) return 1;
  }
  return 0;
}

static U256 u256_add(U256 a, U256 b) {
  U256 r;
  uint64_t carry = 0u;
  int i;
  for (i = 0; i < 4; i++) {
    uint64_t s1 = a.w[i] + b.w[i];
    uint64_t c1 = s1 < a.w[i] ? 1u : 0u;
    uint64_t s2 = s1 + carry;
    uint64_t c2 = s2 < s1 ? 1u : 0u;
    r.w[i] = s2;
    carry = c1 + c2;
  }
  return r;
}

static U256 u256_sub(U256 a, U256 b) {
  U256 r;
  uint64_t borrow = 0u;
  int i;
  for (i = 0; i < 4; i++) {
    uint64_t d1 = a.w[i] - b.w[i];
    uint64_t b1 = a.w[i] < b.w[i] ? 1u : 0u;
    uint64_t d2 = d1 - borrow;
    uint64_t b2 = d1 < borrow ? 1u : 0u;
    r.w[i] = d2;
    borrow = b1 + b2;
  }
  return r;
}

static U256 u256_mul(U256 a, U256 b) {
  uint32_t x[8], y[8];
  uint64_t acc[8];
  U256 r;
  int i, j;
  for (i = 0; i < 4; i++) {
    x[2 * i] = (uint32_t)(a.w[i] & 0xffffffffu);
    x[2 * i + 1] = (uint32_t)(a.w[i] >> 32);
    y[2 * i] = (uint32_t)(b.w[i] & 0xffffffffu);
    y[2 * i + 1] = (uint32_t)(b.w[i] >> 32);
  }
  memset(acc, 0, sizeof acc);
  for (i = 0; i < 8; i++) {
    uint64_t carry = 0u;
    for (j = 0; i + j < 8; j++) {
      uint64_t sum = acc[i + j] + (uint64_t)x[i] * (uint64_t)y[j] + carry;
      acc[i + j] = sum & 0xffffffffu;
      carry = sum >> 32;
    }
  }
  for (i = 0; i < 4; i++) {
    r.w[i] = acc[2 * i] | (acc[2 * i + 1] << 32);
  }
  return r;
}

static U256 u256_shl(U256 val, U256 shift) {
  U256 r = u256_zero();
  unsigned s, ws, bs;
  int i;
  if (shift.w[3] != 0u || shift.w[2] != 0u || shift.w[1] != 0u || shift.w[0] >= 256u) {
    return r;
  }
  s = (unsigned)shift.w[0];
  ws = s / 64u;
  bs = s % 64u;
  for (i = 3; i >= (int)ws; i--) {
    uint64_t v = val.w[i - (int)ws] << bs;
    if (bs != 0u && i > (int)ws) {
      v |= val.w[i - (int)ws - 1] >> (64u - bs);
    }
    r.w[i] = v;
  }
  return r;
}

static U256 u256_shr(U256 val, U256 shift) {
  U256 r = u256_zero();
  unsigned s, ws, bs;
  unsigned i;
  if (shift.w[3] != 0u || shift.w[2] != 0u || shift.w[1] != 0u || shift.w[0] >= 256u) {
    return r;
  }
  s = (unsigned)shift.w[0];
  ws = s / 64u;
  bs = s % 64u;
  for (i = 0u; i + ws < 4u; i++) {
    uint64_t v = val.w[i + ws] >> bs;
    if (bs != 0u && i + ws + 1u < 4u) {
      v |= val.w[i + ws + 1u] << (64u - bs);
    }
    r.w[i] = v;
  }
  return r;
}

static int u256_to_size_capped(U256 v, size_t max_val, size_t *out) {
  if (v.w[3] != 0u || v.w[2] != 0u || v.w[1] != 0u || v.w[0] > (uint64_t)max_val) {
    return 0;
  }
  *out = (size_t)v.w[0];
  return 1;
}

/* ---- In-process subset EVM interpreter (Q-S9-4 (a)) ---- */

typedef struct {
  unsigned char key[32];
  unsigned char val[32];
} EvmSlot;

typedef struct {
  EvmSlot slots[EVM_STORE_CAP];
  size_t count;
} EvmStore;

typedef struct {
  unsigned char runtime[EVM_RUNTIME_MAX];
  size_t runtime_len;
  int deployed;
  EvmStore store;
} EvmWorld;

typedef struct {
  unsigned topic_count;
  unsigned char topics[4][32];
  unsigned char data[EVM_LOG_DATA_CAP];
  size_t data_len;
} EvmLog;

typedef enum {
  HALT_STOP = 0,
  HALT_RETURN,
  HALT_REVERT,
  HALT_FAULT
} EvmHalt;

typedef struct {
  EvmHalt halt;
  unsigned char ret[EVM_RUNTIME_MAX];
  size_t ret_len;
  EvmLog logs[EVM_LOG_CAP];
  size_t log_count;
  size_t steps;
  char fault[128];
} EvmResult;

static void store_get(const EvmStore *st, const unsigned char key[32], unsigned char val[32]) {
  size_t i;
  for (i = 0u; i < st->count; i++) {
    if (memcmp(st->slots[i].key, key, 32u) == 0) {
      memcpy(val, st->slots[i].val, 32u);
      return;
    }
  }
  memset(val, 0, 32u);
}

static int store_set(EvmStore *st, const unsigned char key[32], const unsigned char val[32]) {
  size_t i;
  for (i = 0u; i < st->count; i++) {
    if (memcmp(st->slots[i].key, key, 32u) == 0) {
      memcpy(st->slots[i].val, val, 32u);
      return 1;
    }
  }
  if (st->count >= EVM_STORE_CAP) return 0;
  memcpy(st->slots[st->count].key, key, 32u);
  memcpy(st->slots[st->count].val, val, 32u);
  st->count++;
  return 1;
}

static void vm_exec(const unsigned char *code, size_t code_len,
                    const unsigned char *calldata, size_t calldata_len,
                    const unsigned char caller[20], U256 callvalue,
                    EvmStore *store, EvmResult *res) {
  static U256 stack[EVM_STACK_CAP];
  static unsigned char mem[EVM_MEM_CAP];
  unsigned char *is_dest;
  size_t sp = 0u;
  size_t pc = 0u;
  size_t steps = 0u;

  memset(res, 0, sizeof *res);
  memset(mem, 0, sizeof mem);
  if (code_len == 0u) {
    res->halt = HALT_STOP;
    return;
  }
  is_dest = (unsigned char *)calloc(code_len, 1u);
  if (is_dest == NULL) {
    res->halt = HALT_FAULT;
    snprintf(res->fault, sizeof res->fault, "out of memory");
    return;
  }
  /* Precompute valid JUMPDEST boundaries, skipping PUSH immediates. */
  {
    size_t p = 0u;
    while (p < code_len) {
      unsigned op = code[p];
      if (op == 0x5bu) is_dest[p] = 1u;
      if (op >= 0x60u && op <= 0x7fu) {
        p += 1u + (size_t)(op - 0x5fu);
      } else {
        p++;
      }
    }
  }

  while (pc < code_len) {
    unsigned op = code[pc];
    if (steps >= EVM_STEP_CAP) {
      res->halt = HALT_FAULT;
      snprintf(res->fault, sizeof res->fault, "step cap %u exceeded", (unsigned)EVM_STEP_CAP);
      break;
    }
    steps++;

    if (!opcode_allowed(op)) {
      res->halt = HALT_FAULT;
      snprintf(res->fault, sizeof res->fault, "disallowed opcode 0x%02x at pc %lu",
               op, (unsigned long)pc);
      break;
    }

    if (op >= 0x60u && op <= 0x7fu) {
      size_t n = (size_t)(op - 0x5fu);
      unsigned char word[32];
      if (sp >= EVM_STACK_CAP) {
        res->halt = HALT_FAULT;
        snprintf(res->fault, sizeof res->fault, "stack overflow");
        break;
      }
      if (pc + 1u + n > code_len) {
        res->halt = HALT_FAULT;
        snprintf(res->fault, sizeof res->fault, "truncated PUSH at pc %lu", (unsigned long)pc);
        break;
      }
      memset(word, 0, sizeof word);
      memcpy(word + (32u - n), code + pc + 1u, n);
      stack[sp++] = u256_from_be(word);
      pc += 1u + n;
      continue;
    }

    if (op >= 0x80u && op <= 0x8fu) {
      size_t k = (size_t)(op - 0x7fu);
      if (sp < k || sp >= EVM_STACK_CAP) {
        res->halt = HALT_FAULT;
        snprintf(res->fault, sizeof res->fault, "DUP%lu stack fault", (unsigned long)k);
        break;
      }
      stack[sp] = stack[sp - k];
      sp++;
      pc++;
      continue;
    }

    if (op >= 0x90u && op <= 0x9fu) {
      size_t k = (size_t)(op - 0x8fu);
      U256 tmp;
      if (sp < k + 1u) {
        res->halt = HALT_FAULT;
        snprintf(res->fault, sizeof res->fault, "SWAP%lu stack underflow", (unsigned long)k);
        break;
      }
      tmp = stack[sp - 1u];
      stack[sp - 1u] = stack[sp - 1u - k];
      stack[sp - 1u - k] = tmp;
      pc++;
      continue;
    }

    switch (op) {
      case 0x00u: /* STOP */
        res->halt = HALT_STOP;
        res->steps = steps;
        free(is_dest);
        return;

      case 0x01u: /* ADD */
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "ADD underflow"); goto done; }
        stack[sp - 2u] = u256_add(stack[sp - 1u], stack[sp - 2u]);
        sp--;
        pc++;
        break;

      case 0x02u: /* MUL */
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "MUL underflow"); goto done; }
        stack[sp - 2u] = u256_mul(stack[sp - 1u], stack[sp - 2u]);
        sp--;
        pc++;
        break;

      case 0x03u: /* SUB */
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "SUB underflow"); goto done; }
        stack[sp - 2u] = u256_sub(stack[sp - 1u], stack[sp - 2u]);
        sp--;
        pc++;
        break;

      case 0x10u: /* LT */
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "LT underflow"); goto done; }
        stack[sp - 2u] = u256_from_u64(u256_cmp(stack[sp - 1u], stack[sp - 2u]) < 0 ? 1u : 0u);
        sp--;
        pc++;
        break;

      case 0x11u: /* GT */
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "GT underflow"); goto done; }
        stack[sp - 2u] = u256_from_u64(u256_cmp(stack[sp - 1u], stack[sp - 2u]) > 0 ? 1u : 0u);
        sp--;
        pc++;
        break;

      case 0x14u: /* EQ */
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "EQ underflow"); goto done; }
        stack[sp - 2u] = u256_from_u64(u256_cmp(stack[sp - 1u], stack[sp - 2u]) == 0 ? 1u : 0u);
        sp--;
        pc++;
        break;

      case 0x15u: /* ISZERO */
        if (sp < 1u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "ISZERO underflow"); goto done; }
        stack[sp - 1u] = u256_from_u64(u256_is_zero(stack[sp - 1u]) ? 1u : 0u);
        pc++;
        break;

      case 0x1bu: /* SHL: s[1] << s[0] */
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "SHL underflow"); goto done; }
        stack[sp - 2u] = u256_shl(stack[sp - 2u], stack[sp - 1u]);
        sp--;
        pc++;
        break;

      case 0x1cu: /* SHR: s[1] >> s[0] */
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "SHR underflow"); goto done; }
        stack[sp - 2u] = u256_shr(stack[sp - 2u], stack[sp - 1u]);
        sp--;
        pc++;
        break;

      case 0x20u: { /* SHA3 */
        size_t off = 0u, sz = 0u;
        unsigned char digest[32];
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "SHA3 underflow"); goto done; }
        if (!u256_to_size_capped(stack[sp - 2u], EVM_MEM_CAP, &sz)) {
          res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "SHA3 size cap"); goto done;
        }
        if (sz > 0u) {
          if (!u256_to_size_capped(stack[sp - 1u], EVM_MEM_CAP, &off) || sz > EVM_MEM_CAP - off) {
            res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "SHA3 mem cap"); goto done;
          }
          lang_keccak256(mem + off, sz, digest);
        } else {
          lang_keccak256(mem, 0u, digest);
        }
        stack[sp - 2u] = u256_from_be(digest);
        sp--;
        pc++;
        break;
      }

      case 0x33u: { /* CALLER */
        unsigned char word[32];
        if (sp >= EVM_STACK_CAP) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "CALLER overflow"); goto done; }
        memset(word, 0, sizeof word);
        memcpy(word + 12u, caller, 20u);
        stack[sp++] = u256_from_be(word);
        pc++;
        break;
      }

      case 0x34u: /* CALLVALUE */
        if (sp >= EVM_STACK_CAP) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "CALLVALUE overflow"); goto done; }
        stack[sp++] = callvalue;
        pc++;
        break;

      case 0x35u: { /* CALLDATALOAD */
        unsigned char word[32];
        size_t off = 0u;
        if (sp < 1u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "CALLDATALOAD underflow"); goto done; }
        memset(word, 0, sizeof word);
        if (u256_to_size_capped(stack[sp - 1u], calldata_len, &off) && off < calldata_len) {
          size_t avail = calldata_len - off;
          if (avail > 32u) avail = 32u;
          memcpy(word, calldata + off, avail);
        }
        stack[sp - 1u] = u256_from_be(word);
        pc++;
        break;
      }

      case 0x36u: /* CALLDATASIZE */
        if (sp >= EVM_STACK_CAP) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "CALLDATASIZE overflow"); goto done; }
        stack[sp++] = u256_from_u64((uint64_t)calldata_len);
        pc++;
        break;

      case 0x38u: /* CODESIZE */
        if (sp >= EVM_STACK_CAP) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "CODESIZE overflow"); goto done; }
        stack[sp++] = u256_from_u64((uint64_t)code_len);
        pc++;
        break;

      case 0x39u: { /* CODECOPY: dest=s[0], off=s[1], sz=s[2] */
        size_t dest = 0u, off = 0u, sz = 0u;
        if (sp < 3u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "CODECOPY underflow"); goto done; }
        if (!u256_to_size_capped(stack[sp - 3u], EVM_MEM_CAP, &sz)) {
          res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "CODECOPY size cap"); goto done;
        }
        if (sz > 0u) {
          if (!u256_to_size_capped(stack[sp - 1u], EVM_MEM_CAP, &dest) || sz > EVM_MEM_CAP - dest) {
            res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "CODECOPY mem cap"); goto done;
          }
          memset(mem + dest, 0, sz);
          if (u256_to_size_capped(stack[sp - 2u], code_len, &off) && off < code_len) {
            size_t avail = code_len - off;
            if (avail > sz) avail = sz;
            memcpy(mem + dest, code + off, avail);
          }
        }
        sp -= 3u;
        pc++;
        break;
      }

      case 0x50u: /* POP */
        if (sp < 1u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "POP underflow"); goto done; }
        sp--;
        pc++;
        break;

      case 0x51u: { /* MLOAD */
        size_t off = 0u;
        if (sp < 1u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "MLOAD underflow"); goto done; }
        if (!u256_to_size_capped(stack[sp - 1u], EVM_MEM_CAP, &off) || 32u > EVM_MEM_CAP - off) {
          res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "MLOAD mem cap"); goto done;
        }
        stack[sp - 1u] = u256_from_be(mem + off);
        pc++;
        break;
      }

      case 0x52u: { /* MSTORE: off=s[0], val=s[1] */
        size_t off = 0u;
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "MSTORE underflow"); goto done; }
        if (!u256_to_size_capped(stack[sp - 1u], EVM_MEM_CAP, &off) || 32u > EVM_MEM_CAP - off) {
          res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "MSTORE mem cap"); goto done;
        }
        u256_to_be(stack[sp - 2u], mem + off);
        sp -= 2u;
        pc++;
        break;
      }

      case 0x54u: { /* SLOAD */
        unsigned char key[32], val[32];
        if (sp < 1u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "SLOAD underflow"); goto done; }
        u256_to_be(stack[sp - 1u], key);
        store_get(store, key, val);
        stack[sp - 1u] = u256_from_be(val);
        pc++;
        break;
      }

      case 0x55u: { /* SSTORE: key=s[0], val=s[1] */
        unsigned char key[32], val[32];
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "SSTORE underflow"); goto done; }
        u256_to_be(stack[sp - 1u], key);
        u256_to_be(stack[sp - 2u], val);
        if (!store_set(store, key, val)) {
          res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "storage cap exceeded"); goto done;
        }
        sp -= 2u;
        pc++;
        break;
      }

      case 0x56u: { /* JUMP */
        size_t dest = 0u;
        if (sp < 1u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "JUMP underflow"); goto done; }
        if (!u256_to_size_capped(stack[sp - 1u], code_len - 1u, &dest) || !is_dest[dest]) {
          res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "JUMP invalid dest"); goto done;
        }
        sp--;
        pc = dest;
        break;
      }

      case 0x57u: { /* JUMPI: dest=s[0], cond=s[1] */
        size_t dest = 0u;
        U256 cond;
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "JUMPI underflow"); goto done; }
        cond = stack[sp - 2u];
        if (!u256_is_zero(cond)) {
          if (!u256_to_size_capped(stack[sp - 1u], code_len - 1u, &dest) || !is_dest[dest]) {
            res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "JUMPI invalid dest"); goto done;
          }
          sp -= 2u;
          pc = dest;
        } else {
          sp -= 2u;
          pc++;
        }
        break;
      }

      case 0x5bu: /* JUMPDEST */
        pc++;
        break;

      case 0xa2u: { /* LOG2: off=s[0], sz=s[1], t0=s[2], t1=s[3] */
        size_t off = 0u, sz = 0u;
        EvmLog *lg;
        if (sp < 4u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "LOG2 underflow"); goto done; }
        if (res->log_count >= EVM_LOG_CAP) {
          res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "log cap exceeded"); goto done;
        }
        if (!u256_to_size_capped(stack[sp - 2u], EVM_LOG_DATA_CAP, &sz)) {
          res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "LOG2 data cap"); goto done;
        }
        lg = &res->logs[res->log_count];
        lg->topic_count = 2u;
        u256_to_be(stack[sp - 3u], lg->topics[0]);
        u256_to_be(stack[sp - 4u], lg->topics[1]);
        lg->data_len = sz;
        if (sz > 0u) {
          if (!u256_to_size_capped(stack[sp - 1u], EVM_MEM_CAP, &off) || sz > EVM_MEM_CAP - off) {
            res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "LOG2 mem cap"); goto done;
          }
          memcpy(lg->data, mem + off, sz);
        }
        res->log_count++;
        sp -= 4u;
        pc++;
        break;
      }

      case 0xf3u: /* RETURN */
      case 0xfdu: { /* REVERT */
        size_t off = 0u, sz = 0u;
        if (sp < 2u) { res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "RET/REV underflow"); goto done; }
        if (!u256_to_size_capped(stack[sp - 2u], EVM_RUNTIME_MAX, &sz)) {
          res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "RET/REV size cap"); goto done;
        }
        if (sz > 0u) {
          if (!u256_to_size_capped(stack[sp - 1u], EVM_MEM_CAP, &off) || sz > EVM_MEM_CAP - off) {
            res->halt = HALT_FAULT; snprintf(res->fault, sizeof res->fault, "RET/REV mem cap"); goto done;
          }
          memcpy(res->ret, mem + off, sz);
        }
        res->ret_len = sz;
        res->halt = (op == 0xf3u) ? HALT_RETURN : HALT_REVERT;
        res->steps = steps;
        free(is_dest);
        return;
      }

      default:
        res->halt = HALT_FAULT;
        snprintf(res->fault, sizeof res->fault, "unhandled opcode 0x%02x", op);
        goto done;
    }
  }

  if (res->halt != HALT_FAULT) res->halt = HALT_STOP;
done:
  res->steps = steps;
  free(is_dest);
}

static void world_init(EvmWorld *w) { memset(w, 0, sizeof *w); }

static void world_deploy(EvmWorld *w, const unsigned char *initcode, size_t init_len,
                         const unsigned char caller[20], U256 value, EvmResult *res) {
  static EvmStore snap;
  snap = w->store;
  vm_exec(initcode, init_len, NULL, 0u, caller, value, &snap, res);
  if (res->halt == HALT_RETURN && res->ret_len <= EVM_RUNTIME_MAX) {
    memcpy(w->runtime, res->ret, res->ret_len);
    w->runtime_len = res->ret_len;
    w->deployed = 1;
    w->store = snap;
  } else {
    res->log_count = 0u;
  }
}

static void world_call(EvmWorld *w, const unsigned char *calldata, size_t calldata_len,
                       const unsigned char caller[20], U256 value, EvmResult *res) {
  static EvmStore snap;
  snap = w->store;
  vm_exec(w->runtime, w->runtime_len, calldata, calldata_len, caller, value, &snap, res);
  if (res->halt == HALT_STOP || res->halt == HALT_RETURN) {
    w->store = snap;
  } else {
    res->log_count = 0u;
  }
}

/* ---- Calldata builders ---- */

static void put_u256_u64(unsigned char out[32], uint64_t v) {
  u256_to_be(u256_from_u64(v), out);
}

static size_t build_view_calldata(const char *sig, const unsigned char *arg32,
                                  unsigned char out[36]) {
  evm_selector(sig, out);
  if (arg32 != NULL) {
    memcpy(out + 4u, arg32, 32u);
    return 36u;
  }
  return 4u;
}

typedef struct {
  unsigned char key[32];
  unsigned char old_hash[32];
  unsigned char new_hash[32];
} AnchorRow;

/* Encodes anchor(bytes32,bytes32,bytes32[3][]) into caller-supplied OUT. */
static size_t build_anchor_calldata(const unsigned char base[32],
                                    const unsigned char post[32],
                                    const AnchorRow *rows, size_t n,
                                    unsigned char *out) {
  size_t i;
  size_t pos = 0u;
  evm_selector("anchor(bytes32,bytes32,bytes32[3][])", out);
  pos += 4u;
  memcpy(out + pos, base, 32u); pos += 32u;
  memcpy(out + pos, post, 32u); pos += 32u;
  put_u256_u64(out + pos, 0x60u); pos += 32u;
  put_u256_u64(out + pos, (uint64_t)n); pos += 32u;
  for (i = 0u; i < n; i++) {
    memcpy(out + pos, rows[i].key, 32u); pos += 32u;
    memcpy(out + pos, rows[i].old_hash, 32u); pos += 32u;
    memcpy(out + pos, rows[i].new_hash, 32u); pos += 32u;
  }
  return pos;
}

static int encode_txn_calldata(const TxnDoc *doc, unsigned char **out_buf, size_t *out_len,
                               char *msg, size_t msg_cap) {
  AnchorRow *rows;
  unsigned char *buf;
  size_t n = doc->repoint_count;
  size_t total;
  size_t i;
  if (n == 0u || n > EVM_ROWS_MAX) {
    snprintf(msg, msg_cap, "txn repoint count %lu outside 1..%u",
             (unsigned long)n, (unsigned)EVM_ROWS_MAX);
    return 0;
  }
  rows = (AnchorRow *)calloc(n, sizeof *rows);
  total = 132u + 96u * n;
  buf = (unsigned char *)malloc(total);
  if (rows == NULL || buf == NULL) {
    free(rows);
    free(buf);
    snprintf(msg, msg_cap, "out of memory");
    return 0;
  }
  for (i = 0u; i < n; i++) {
    evm_name_key((const unsigned char *)doc->ns, strlen(doc->ns),
                 (const unsigned char *)doc->repoints[i].name, strlen(doc->repoints[i].name),
                 rows[i].key);
    memcpy(rows[i].old_hash, doc->repoints[i].old_hash, 32u);
    memcpy(rows[i].new_hash, doc->repoints[i].new_hash, 32u);
  }
  *out_len = build_anchor_calldata(doc->base_root, doc->post_root, rows, n, buf);
  *out_buf = buf;
  free(rows);
  return 1;
}

static int parse_txn_file(const char *path, TxnDoc *doc, char *msg, size_t msg_cap) {
  unsigned char *raw = NULL;
  size_t raw_len = 0u;
  TxnParseStatus st;
  if (!read_file_bytes(path, TXN_MAX_BYTES, &raw, &raw_len)) {
    snprintf(msg, msg_cap, "cannot read '%s'", path);
    return 0;
  }
  st = txn_doc_parse((const char *)raw, raw_len, doc);
  free(raw);
  if (st != TXN_PARSE_OK) {
    snprintf(msg, msg_cap, "txn parse failed (status %d)", (int)st);
    return 0;
  }
  return 1;
}

/* ---- Assertion helpers ---- */

static unsigned g_suite_ok = 0u;
static unsigned g_bad_ok = 0u;
static unsigned g_fail = 0u;

static void check_ok(int cond, const char *label, const char *detail) {
  if (cond) {
    g_suite_ok++;
    printf("ok %s\n", label);
  } else {
    g_fail++;
    printf("FAIL %s: %s\n", label, detail);
  }
}

static int is_graft_error(const EvmResult *res, EvmErrorCode want_code) {
  unsigned char expect[36];
  if (res->halt != HALT_REVERT || res->ret_len != 36u || res->log_count != 0u) return 0;
  evm_selector("GraftError(uint256)", expect);
  put_u256_u64(expect + 4u, (uint64_t)want_code);
  return memcmp(res->ret, expect, 36u) == 0;
}

static void make_word(unsigned char out[32], unsigned tag, unsigned idx) {
  unsigned char seed[8];
  seed[0] = (unsigned char)(tag & 0xffu);
  seed[1] = (unsigned char)((tag >> 8) & 0xffu);
  seed[2] = (unsigned char)(idx & 0xffu);
  seed[3] = (unsigned char)((idx >> 8) & 0xffu);
  seed[4] = 'g'; seed[5] = 'r'; seed[6] = 'f'; seed[7] = '9';
  sha256(seed, sizeof seed, out);
}

static void check_bad_region(const char *label, const unsigned char *code, size_t len,
                             size_t max_len, EvmVerifyCode want) {
  char msg[160];
  EvmVerifyCode got = verify_region(code, len, max_len, "bad", msg, sizeof msg);
  if (got == want) {
    g_bad_ok++;
    printf("ok bad %s: %s\n", label, verify_code_name(got));
  } else {
    g_fail++;
    printf("FAIL bad %s: want %s, got %s (%s)\n",
           label, verify_code_name(want), verify_code_name(got), msg);
  }
}

static void check_bad_hex(const char *label, const char *raw, size_t raw_len, EvmVerifyCode want) {
  unsigned char *buf = NULL;
  size_t len = 0u;
  char msg[160];
  EvmVerifyCode got = decode_strict_hex((const unsigned char *)raw, raw_len, &buf, &len, msg, sizeof msg);
  free(buf);
  if (got == want) {
    g_bad_ok++;
    printf("ok bad %s: %s\n", label, verify_code_name(got));
  } else {
    g_fail++;
    printf("FAIL bad %s: want %s, got %s (%s)\n",
           label, verify_code_name(want), verify_code_name(got), msg);
  }
}

/* ---- Suite implementation (U2) ---- */

static int run_suite(const char *hex_file) {
  static EvmWorld world;
  static EvmResult res;
  static AnchorRow rows64[EVM_ROWS_MAX];
  static unsigned char callbuf[132u + 96u * (EVM_ROWS_MAX + 2u)];
  EvmImage img1, img2;
  unsigned char owner[20];
  unsigned char stranger[20];
  unsigned char owner_word[32];
  unsigned char r0[32], r1[32], r2[32], zero32[32];
  unsigned char topic0[32];
  unsigned char view_cd[36];
  unsigned char initbuf[2 * EVM_PART_CAP + 64u];
  char msg[160];
  size_t rt_off = 0u, rt_len = 0u;
  size_t cd_len;
  size_t i;

  memset(owner, 0, sizeof owner);
  owner[19] = 0xbbu;
  memset(stranger, 0, sizeof stranger);
  stranger[19] = 0xccu;
  memset(owner_word, 0, sizeof owner_word);
  memcpy(owner_word + 12u, owner, 20u);
  memset(zero32, 0, sizeof zero32);
  make_word(r0, 1u, 0u);
  make_word(r1, 1u, 1u);
  make_word(r2, 1u, 2u);
  lang_keccak256((const unsigned char *)"Anchored(bytes32,bytes32,uint256)", 33u, topic0);

  /* 1. Keccak-256 KAT, ABI selector pins (including owner() = 8da5cb5b) and name key framing. */
  {
    unsigned char empty_dig[32];
    char hex[65];
    lang_keccak256((const unsigned char *)"", 0u, empty_dig);
    bytes_to_hex(empty_dig, 32u, hex);
    check_ok(strcmp(hex, "c5d2460186f7233c927e7db2dcc703c0e500b653ca82273b7bfad8045d85a470") == 0,
             "keccak-empty-kat", hex);
  }
  {
    unsigned char k_ab_c[32], k_a_bc[32];
    evm_name_key((const unsigned char *)"ab", 2u, (const unsigned char *)"c", 1u, k_ab_c);
    evm_name_key((const unsigned char *)"a", 1u, (const unsigned char *)"bc", 2u, k_a_bc);
    check_ok(memcmp(k_ab_c, k_a_bc, 32u) != 0, "name-key-length-framed", "ab:c collided with a:bc");
  }
  {
    unsigned char sel[4];
    char hex[9];
    evm_selector("owner()", sel); bytes_to_hex(sel, 4u, hex);
    check_ok(strcmp(hex, "8da5cb5b") == 0, "selector-owner-pin", hex);
    evm_selector("root()", sel); bytes_to_hex(sel, 4u, hex);
    check_ok(strcmp(hex, "ebf0c717") == 0, "selector-root-pin", hex);
    evm_selector("count()", sel); bytes_to_hex(sel, 4u, hex);
    check_ok(strcmp(hex, "06661abd") == 0, "selector-count-pin", hex);
    evm_selector("nameHash(bytes32)", sel); bytes_to_hex(sel, 4u, hex);
    check_ok(strcmp(hex, "2d3e7ae6") == 0, "selector-nameHash-pin", hex);
    evm_selector("anchor(bytes32,bytes32,bytes32[3][])", sel); bytes_to_hex(sel, 4u, hex);
    check_ok(strcmp(hex, "d6cc9a68") == 0, "selector-anchor-pin", hex);
    evm_selector("GraftError(uint256)", sel); bytes_to_hex(sel, 4u, hex);
    check_ok(strcmp(hex, "697b9a96") == 0, "selector-error-pin", hex);
  }

  /* 2. Byte determinism, verification and optional FILE byte-identity. */
  check_ok(evm_image(&img1) && evm_image(&img2) &&
           img1.size == img2.size && img1.runtime_offset == img2.runtime_offset &&
           memcmp(img1.code, img2.code, img1.size) == 0,
           "image-determinism", "two evm_image calls differ");
  {
    EvmVerifyCode vc = verify_creation(img1.code, img1.size, &rt_off, &rt_len, msg, sizeof msg);
    check_ok(vc == EV_OK && rt_off == img1.runtime_offset &&
             rt_len == img1.size - img1.runtime_offset,
             "verify-creation", msg);
  }
  {
    unsigned char sha[32];
    char hex[65];
    char *hex_text = (char *)malloc(2u * img1.size + 2u);
    if (hex_text != NULL) {
      bytes_to_hex(img1.code, img1.size, hex_text);
      hex_text[2u * img1.size] = '\n';
      sha256((const unsigned char *)hex_text, 2u * img1.size + 1u, sha);
      bytes_to_hex(sha, 32u, hex);
      free(hex_text);
      check_ok(strcmp(hex, "66afd26f9d982977fd670dfb5c0f1b0b6f16183179c5fc20bd97808646eee649") == 0,
               "creation-hex-sha256-pin", hex);
    } else {
      check_ok(0, "creation-hex-sha256-pin", "oom");
    }
  }
  if (hex_file != NULL) {
    unsigned char *raw = NULL, *dec = NULL;
    size_t raw_len = 0u, dec_len = 0u;
    int read_ok = read_file_bytes(hex_file, EVM_HEX_FILE_MAX, &raw, &raw_len);
    EvmVerifyCode dc = read_ok ? decode_strict_hex(raw, raw_len, &dec, &dec_len, msg, sizeof msg) : EV_HEX;
    check_ok(read_ok && dc == EV_OK && dec_len == img1.size &&
             memcmp(dec, img1.code, img1.size) == 0,
             "file-matches-image", "emitted hex file differs from evm_image");
    free(raw);
    free(dec);
  }

  /* 3. Constructor refusal and deploy checks. */
  world_init(&world);
  memcpy(initbuf, img1.code, img1.size);
  memcpy(initbuf + img1.size, r0, 32u);

  world_deploy(&world, initbuf, img1.size + 32u, owner, u256_from_u64(1u), &res);
  check_ok(is_graft_error(&res, EVM_ERR_VALUE) && !world.deployed && world.store.count == 0u,
           "ctor-callvalue-3", "expected GraftError(3)");

  world_deploy(&world, initbuf, img1.size, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_CALLDATA) && !world.deployed,
           "ctor-arg-missing-2", "expected GraftError(2)");

  world_deploy(&world, initbuf, img1.size + 31u, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_CALLDATA) && !world.deployed,
           "ctor-arg-31-2", "expected GraftError(2)");

  initbuf[img1.size + 32u] = 0u;
  world_deploy(&world, initbuf, img1.size + 33u, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_CALLDATA) && !world.deployed,
           "ctor-arg-33-2", "expected GraftError(2)");

  world_deploy(&world, initbuf, img1.size + 32u, owner, u256_zero(), &res);
  check_ok(res.halt == HALT_RETURN && world.deployed &&
           world.runtime_len == rt_len &&
           memcmp(world.runtime, img1.code + rt_off, rt_len) == 0,
           "deploy-valid", "deploy did not return exact runtime");

  /* 4. Views (owner, stranger, bad sizes, callvalue). */
  cd_len = build_view_calldata("root()", NULL, view_cd);
  world_call(&world, view_cd, cd_len, stranger, u256_zero(), &res);
  check_ok(res.halt == HALT_RETURN && res.ret_len == 32u && memcmp(res.ret, r0, 32u) == 0,
           "view-root-genesis", "root() mismatch");

  cd_len = build_view_calldata("count()", NULL, view_cd);
  world_call(&world, view_cd, cd_len, stranger, u256_zero(), &res);
  check_ok(res.halt == HALT_RETURN && res.ret_len == 32u && memcmp(res.ret, zero32, 32u) == 0,
           "view-count-zero", "count() mismatch");

  cd_len = build_view_calldata("owner()", NULL, view_cd);
  world_call(&world, view_cd, cd_len, stranger, u256_zero(), &res);
  check_ok(res.halt == HALT_RETURN && res.ret_len == 32u && memcmp(res.ret, owner_word, 32u) == 0,
           "view-owner", "owner() mismatch");

  {
    unsigned char k0[32];
    evm_name_key((const unsigned char *)"ns", 2u, (const unsigned char *)"alpha", 5u, k0);
    cd_len = build_view_calldata("nameHash(bytes32)", k0, view_cd);
    world_call(&world, view_cd, cd_len, stranger, u256_zero(), &res);
    check_ok(res.halt == HALT_RETURN && res.ret_len == 32u && memcmp(res.ret, zero32, 32u) == 0,
             "view-nameHash-unset", "unset nameHash not zero");
  }

  /* View bad calldata sizes and callvalue. */
  build_view_calldata("root()", zero32, view_cd);
  world_call(&world, view_cd, 5u, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "view-root-bad-size-2", "expected 2");

  build_view_calldata("count()", zero32, view_cd);
  world_call(&world, view_cd, 36u, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "view-count-bad-size-2", "expected 2");

  build_view_calldata("owner()", zero32, view_cd);
  world_call(&world, view_cd, 36u, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "view-owner-bad-size-2", "expected 2");

  build_view_calldata("nameHash(bytes32)", zero32, view_cd);
  world_call(&world, view_cd, 4u, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "view-nameHash-short-2", "expected 2");

  world_call(&world, view_cd, 35u, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "view-nameHash-35-2", "expected 2");

  {
    unsigned char cd37[37];
    memcpy(cd37, view_cd, 36u);
    cd37[36] = 0u;
    world_call(&world, cd37, 37u, owner, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "view-nameHash-37-2", "expected 2");
  }

  build_view_calldata("root()", NULL, view_cd);
  world_call(&world, view_cd, 4u, owner, u256_from_u64(1u), &res);
  check_ok(is_graft_error(&res, EVM_ERR_VALUE), "view-callvalue-3", "expected 3");

  /* 5. Selector and check-order refusals (3 before 1 before 2 before 4 before 5). */
  world_call(&world, view_cd, 0u, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_SELECTOR), "empty-calldata-1", "expected 1");

  world_call(&world, view_cd, 3u, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_SELECTOR), "short-3-calldata-1", "expected 1");

  view_cd[0] = 0xdeu; view_cd[1] = 0xadu; view_cd[2] = 0xbeu; view_cd[3] = 0xefu;
  world_call(&world, view_cd, 4u, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_SELECTOR), "unknown-selector-1", "expected 1");

  world_call(&world, view_cd, 4u, owner, u256_from_u64(7u), &res);
  check_ok(is_graft_error(&res, EVM_ERR_VALUE), "order-value-before-selector-3", "expected 3");

  /* 6. Anchor progression (2 rows), replay, owner, callvalue, calldata checks. */
  {
    AnchorRow rows2[2];
    unsigned char log_want[64];
    evm_name_key((const unsigned char *)"mod", 3u, (const unsigned char *)"f", 1u, rows2[0].key);
    make_word(rows2[0].old_hash, 2u, 1u);
    make_word(rows2[0].new_hash, 3u, 1u);
    evm_name_key((const unsigned char *)"mod", 3u, (const unsigned char *)"g", 1u, rows2[1].key);
    make_word(rows2[1].old_hash, 2u, 2u);
    make_word(rows2[1].new_hash, 3u, 2u);

    cd_len = build_anchor_calldata(r0, r1, rows2, 2u, callbuf);

    /* Non-owner on valid calldata -> 4. */
    world_call(&world, callbuf, cd_len, stranger, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_OWNER), "anchor-non-owner-4", "expected 4");

    /* Callvalue on valid calldata -> 3. */
    world_call(&world, callbuf, cd_len, owner, u256_from_u64(1u), &res);
    check_ok(is_graft_error(&res, EVM_ERR_VALUE), "anchor-callvalue-3", "expected 3");

    /* Non-owner with stale root -> 4 (owner checked before stale root). */
    cd_len = build_anchor_calldata(r1, r2, rows2, 2u, callbuf);
    world_call(&world, callbuf, cd_len, stranger, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_OWNER), "order-owner-before-stale-4", "expected 4");

    /* Bad calldata with non-owner -> 2 (calldata checked before owner). */
    world_call(&world, callbuf, cd_len - 1u, stranger, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "order-calldata-before-owner-2", "expected 2");

    /* Execute anchor 1 (r0 -> r1). */
    cd_len = build_anchor_calldata(r0, r1, rows2, 2u, callbuf);
    world_call(&world, callbuf, cd_len, owner, u256_zero(), &res);
    memcpy(log_want, r0, 32u);
    put_u256_u64(log_want + 32u, 1u);
    check_ok(res.halt == HALT_STOP && res.ret_len == 0u &&
             res.log_count == 1u && res.logs[0].topic_count == 2u &&
             memcmp(res.logs[0].topics[0], topic0, 32u) == 0 &&
             memcmp(res.logs[0].topics[1], r1, 32u) == 0 &&
             res.logs[0].data_len == 64u &&
             memcmp(res.logs[0].data, log_want, 64u) == 0,
             "anchor-1-ok-and-log2", "anchor 1 failed or log mismatch");

    /* Check root, count and nameHash after anchor 1. */
    build_view_calldata("root()", NULL, view_cd);
    world_call(&world, view_cd, 4u, owner, u256_zero(), &res);
    check_ok(res.halt == HALT_RETURN && res.ret_len == 32u && memcmp(res.ret, r1, 32u) == 0,
             "anchor-1-root", "root not updated to r1");

    {
      unsigned char one[32];
      put_u256_u64(one, 1u);
      build_view_calldata("count()", NULL, view_cd);
      world_call(&world, view_cd, 4u, owner, u256_zero(), &res);
      check_ok(res.halt == HALT_RETURN && res.ret_len == 32u && memcmp(res.ret, one, 32u) == 0,
               "anchor-1-count", "count not 1");
    }

    build_view_calldata("nameHash(bytes32)", rows2[0].key, view_cd);
    world_call(&world, view_cd, 36u, owner, u256_zero(), &res);
    check_ok(res.halt == HALT_RETURN && res.ret_len == 32u &&
             memcmp(res.ret, rows2[0].new_hash, 32u) == 0,
             "anchor-1-name0", "nameHash 0 mismatch");

    build_view_calldata("nameHash(bytes32)", rows2[1].key, view_cd);
    world_call(&world, view_cd, 36u, owner, u256_zero(), &res);
    check_ok(res.halt == HALT_RETURN && res.ret_len == 32u &&
             memcmp(res.ret, rows2[1].new_hash, 32u) == 0,
             "anchor-1-name1", "nameHash 1 mismatch");

    /* Replay anchor 1 -> error 5 (stale root). */
    world_call(&world, callbuf, cd_len, owner, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_STALE), "anchor-replay-stale-5", "expected 5");

    /* Anchor bad calldata variants (all error 2). */
    world_call(&world, callbuf, 100u, owner, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "anchor-cd-short-2", "expected 2");

    /* Wrong offset word at byte 68 (0x80 instead of 0x60). */
    cd_len = build_anchor_calldata(r1, r2, rows2, 1u, callbuf);
    put_u256_u64(callbuf + 68u, 0x80u);
    world_call(&world, callbuf, cd_len, owner, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "anchor-cd-bad-offset-2", "expected 2");

    /* n = 0 (exact size 132). */
    cd_len = build_anchor_calldata(r1, r2, rows2, 0u, callbuf);
    world_call(&world, callbuf, cd_len, owner, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "anchor-cd-n0-2", "expected 2");

    /* n = 65 (size 132 + 96 * 65). */
    cd_len = build_anchor_calldata(r1, r2, rows64, 64u, callbuf);
    put_u256_u64(callbuf + 100u, 65u);
    memset(callbuf + cd_len, 0, 96u);
    world_call(&world, callbuf, cd_len + 96u, owner, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "anchor-cd-n65-2", "expected 2");

    /* n = 2^256 - 1 (all 0xff) must not wrap past the 1..64 check. */
    cd_len = build_anchor_calldata(r1, r2, rows2, 1u, callbuf);
    memset(callbuf + 100u, 0xff, 32u);
    world_call(&world, callbuf, cd_len, owner, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "anchor-cd-n-maxu256-2", "expected 2");

    /* Size mismatch: n = 1 with -1, +1 and +32 bytes. */
    cd_len = build_anchor_calldata(r1, r2, rows2, 1u, callbuf);
    world_call(&world, callbuf, cd_len - 1u, owner, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "anchor-cd-size-minus1-2", "expected 2");
    callbuf[cd_len] = 0u;
    world_call(&world, callbuf, cd_len + 1u, owner, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "anchor-cd-size-plus1-2", "expected 2");
    memset(callbuf + cd_len, 0, 32u);
    world_call(&world, callbuf, cd_len + 32u, owner, u256_zero(), &res);
    check_ok(is_graft_error(&res, EVM_ERR_CALLDATA), "anchor-cd-size-plus32-2", "expected 2");
  }

  /* 7. Maximum 64-row anchor (r1 -> r2), overwriting mod:f with arbitrary old_hash. */
  {
    unsigned char log_want[64];
    int all_match = 1;
    for (i = 0u; i < EVM_ROWS_MAX; i++) {
      char nbuf[16];
      if (i == 0u) {
        evm_name_key((const unsigned char *)"mod", 3u, (const unsigned char *)"f", 1u, rows64[i].key);
      } else {
        snprintf(nbuf, sizeof nbuf, "k%lu", (unsigned long)i);
        evm_name_key((const unsigned char *)"mod", 3u, (const unsigned char *)nbuf, strlen(nbuf), rows64[i].key);
      }
      make_word(rows64[i].old_hash, 4u, (unsigned)i);
      make_word(rows64[i].new_hash, 5u, (unsigned)i);
    }
    cd_len = build_anchor_calldata(r1, r2, rows64, EVM_ROWS_MAX, callbuf);
    world_call(&world, callbuf, cd_len, owner, u256_zero(), &res);
    memcpy(log_want, r1, 32u);
    put_u256_u64(log_want + 32u, 2u);
    check_ok(res.halt == HALT_STOP && res.ret_len == 0u &&
             res.log_count == 1u && res.logs[0].topic_count == 2u &&
             memcmp(res.logs[0].topics[0], topic0, 32u) == 0 &&
             memcmp(res.logs[0].topics[1], r2, 32u) == 0 &&
             res.logs[0].data_len == 64u &&
             memcmp(res.logs[0].data, log_want, 64u) == 0,
             "anchor-64-rows-ok", "64-row anchor failed");

    for (i = 0u; i < EVM_ROWS_MAX && all_match; i++) {
      build_view_calldata("nameHash(bytes32)", rows64[i].key, view_cd);
      world_call(&world, view_cd, 36u, stranger, u256_zero(), &res);
      if (res.halt != HALT_RETURN || res.ret_len != 32u ||
          memcmp(res.ret, rows64[i].new_hash, 32u) != 0) {
        all_match = 0;
      }
    }
    check_ok(all_match, "anchor-64-rows-all-slots", "one or more 64-row nameHash slots mismatched");

    build_view_calldata("root()", NULL, view_cd);
    world_call(&world, view_cd, 4u, stranger, u256_zero(), &res);
    check_ok(res.halt == HALT_RETURN && res.ret_len == 32u && memcmp(res.ret, r2, 32u) == 0,
             "anchor-64-root-r2", "root not r2");

    {
      unsigned char two[32];
      put_u256_u64(two, 2u);
      build_view_calldata("count()", NULL, view_cd);
      world_call(&world, view_cd, 4u, stranger, u256_zero(), &res);
      check_ok(res.halt == HALT_RETURN && res.ret_len == 32u && memcmp(res.ret, two, 32u) == 0,
               "anchor-64-count-2", "count not 2");
    }
  }

  /* 8. Bad bytecode verifier rows (banned opcodes, truncated PUSH, jumps, sizes, hex). */
  {
    static const struct { const char *name; unsigned char op; } banned[] = {
      {"op-invalid-fe", 0xfeu},
      {"op-selfdestruct-ff", 0xffu},
      {"op-delegatecall-f4", 0xf4u},
      {"op-create-f0", 0xf0u},
      {"op-create2-f5", 0xf5u},
      {"op-call-f1", 0xf1u},
      {"op-callcode-f2", 0xf2u},
      {"op-staticcall-fa", 0xfau},
      {"op-push0-5f", 0x5fu},
      {"op-tload-5c", 0x5cu},
      {"op-tstore-5d", 0x5du},
      {"op-mcopy-5e", 0x5eu},
      {"op-timestamp-42", 0x42u},
      {"op-gas-5a", 0x5au}
    };
    for (i = 0u; i < sizeof banned / sizeof banned[0]; i++) {
      unsigned char c[2];
      c[0] = banned[i].op;
      c[1] = 0x00u;
      check_bad_region(banned[i].name, c, 2u, EVM_RUNTIME_MAX, EV_OPCODE);
    }
  }
  {
    /* Truncated PUSH1 and PUSH32. */
    unsigned char tp1[1] = {0x60u};
    unsigned char tp32[12];
    memset(tp32, 0xaa, sizeof tp32);
    tp32[0] = 0x7fu;
    check_bad_region("trunc-push1", tp1, sizeof tp1, EVM_RUNTIME_MAX, EV_TRUNC_PUSH);
    check_bad_region("trunc-push32", tp32, sizeof tp32, EVM_RUNTIME_MAX, EV_TRUNC_PUSH);
  }
  {
    /* Dynamic jumps: PUSH1+JUMP, CALLDATALOAD+JUMP, DUP1+JUMPI, bare JUMPDEST+JUMP. */
    unsigned char dj1[4] = {0x60u, 0x03u, 0x56u, 0x5bu};
    unsigned char dj2[4] = {0x60u, 0x00u, 0x35u, 0x56u};
    unsigned char dj3[4] = {0x60u, 0x01u, 0x80u, 0x57u};
    unsigned char dj4[2] = {0x5bu, 0x56u};
    check_bad_region("dyn-jump-push1", dj1, sizeof dj1, EVM_RUNTIME_MAX, EV_DYN_JUMP);
    check_bad_region("dyn-jump-calldataload", dj2, sizeof dj2, EVM_RUNTIME_MAX, EV_DYN_JUMP);
    check_bad_region("dyn-jumpi-dup1", dj3, sizeof dj3, EVM_RUNTIME_MAX, EV_DYN_JUMP);
    check_bad_region("dyn-jump-bare", dj4, sizeof dj4, EVM_RUNTIME_MAX, EV_DYN_JUMP);
  }
  {
    /* Invalid static jump targets: non-JUMPDEST, out-of-bounds, 0x5b inside PUSH1 immediate. */
    unsigned char bj1[5] = {0x00u, 0x61u, 0x00u, 0x00u, 0x56u};
    unsigned char bj2[4] = {0x61u, 0x01u, 0x00u, 0x56u};
    unsigned char bj3[6] = {0x60u, 0x5bu, 0x61u, 0x00u, 0x01u, 0x56u};
    check_bad_region("bad-jump-non-dest", bj1, sizeof bj1, EVM_RUNTIME_MAX, EV_BAD_JUMP);
    check_bad_region("bad-jump-oob", bj2, sizeof bj2, EVM_RUNTIME_MAX, EV_BAD_JUMP);
    check_bad_region("bad-jump-push-imm-5b", bj3, sizeof bj3, EVM_RUNTIME_MAX, EV_BAD_JUMP);
  }
  {
    /* Size limits: empty, EIP-170 runtime > 24576, EIP-3860 initcode + 32 > 49152. */
    unsigned char one[1] = {0x00u};
    unsigned char *big_rt = (unsigned char *)calloc(EVM_RUNTIME_MAX + 1u, 1u);
    unsigned char *big_init = (unsigned char *)calloc(EVM_INITCODE_MAX - 31u, 1u);
    EvmVerifyCode vc_init;
    check_bad_region("size-empty", one, 0u, EVM_RUNTIME_MAX, EV_SIZE);
    if (big_rt != NULL) {
      check_bad_region("size-eip170-over", big_rt, EVM_RUNTIME_MAX + 1u, EVM_RUNTIME_MAX, EV_SIZE);
      free(big_rt);
    } else {
      check_ok(0, "bad size-eip170-over", "oom");
    }
    if (big_init != NULL) {
      vc_init = verify_creation(big_init, EVM_INITCODE_MAX - 31u, NULL, NULL, msg, sizeof msg);
      if (vc_init == EV_SIZE) {
        g_bad_ok++;
        printf("ok bad size-eip3860-over: %s\n", verify_code_name(vc_init));
      } else {
        g_fail++;
        printf("FAIL bad size-eip3860-over: got %s\n", verify_code_name(vc_init));
      }
      free(big_init);
    } else {
      check_ok(0, "bad size-eip3860-over", "oom");
    }
  }
  {
    /* Mutated full creation image: banned op in constructor (0x5f) and in runtime (0xfe). */
    EvmImage mut = img1;
    EvmVerifyCode vc;
    mut.code[0] = 0x5fu;
    vc = verify_creation(mut.code, mut.size, NULL, NULL, msg, sizeof msg);
    if (vc == EV_OPCODE) {
      g_bad_ok++;
      printf("ok bad creation-ctor-push0: %s\n", verify_code_name(vc));
    } else {
      g_fail++;
      printf("FAIL bad creation-ctor-push0: got %s\n", verify_code_name(vc));
    }
    mut = img1;
    mut.code[img1.runtime_offset] = 0xfeu;
    vc = verify_creation(mut.code, mut.size, NULL, NULL, msg, sizeof msg);
    if (vc == EV_OPCODE) {
      g_bad_ok++;
      printf("ok bad creation-rt-invalid: %s\n", verify_code_name(vc));
    } else {
      g_fail++;
      printf("FAIL bad creation-rt-invalid: got %s\n", verify_code_name(vc));
    }
    /* Trailing extra byte breaks the constructor CODECOPY/RETURN layout split. */
    memcpy(initbuf, img1.code, img1.size);
    initbuf[img1.size] = 0x00u;
    vc = verify_creation(initbuf, img1.size + 1u, NULL, NULL, msg, sizeof msg);
    if (vc == EV_LAYOUT) {
      g_bad_ok++;
      printf("ok bad creation-trailing-byte: %s\n", verify_code_name(vc));
    } else {
      g_fail++;
      printf("FAIL bad creation-trailing-byte: got %s\n", verify_code_name(vc));
    }
    /* Mutated PUSH2 jump target in constructor (offset 1..3 is PUSH2 L_ERR_VALUE -> target 0x0000). */
    mut = img1;
    mut.code[2] = 0x00u;
    mut.code[3] = 0x00u;
    vc = verify_creation(mut.code, mut.size, NULL, NULL, msg, sizeof msg);
    if (vc == EV_BAD_JUMP) {
      g_bad_ok++;
      printf("ok bad creation-ctor-bad-jump: %s\n", verify_code_name(vc));
    } else {
      g_fail++;
      printf("FAIL bad creation-ctor-bad-jump: got %s\n", verify_code_name(vc));
    }
    /* Mutated PUSH2 jump target in runtime (runtime offset 1..3 is PUSH2 L_ERR_VALUE -> target 0x0000). */
    mut = img1;
    mut.code[img1.runtime_offset + 2u] = 0x00u;
    mut.code[img1.runtime_offset + 3u] = 0x00u;
    vc = verify_creation(mut.code, mut.size, NULL, NULL, msg, sizeof msg);
    if (vc == EV_BAD_JUMP) {
      g_bad_ok++;
      printf("ok bad creation-rt-bad-jump: %s\n", verify_code_name(vc));
    } else {
      g_fail++;
      printf("FAIL bad creation-rt-bad-jump: got %s\n", verify_code_name(vc));
    }
  }
  {
    /* Hex format refusals. */
    check_bad_hex("hex-uppercase", "00AB\n", 5u, EV_HEX);
    check_bad_hex("hex-odd", "00a\n", 4u, EV_HEX);
    check_bad_hex("hex-nonhex", "00zz\n", 5u, EV_HEX);
    check_bad_hex("hex-no-newline", "00", 2u, EV_HEX);
    check_bad_hex("hex-empty", "\n", 1u, EV_HEX);
  }

  printf("evm suite: %u checked\n", g_suite_ok);
  printf("evm bad rows: %u checked\n", g_bad_ok);
  return g_fail == 0u ? 0 : 1;
}

/* ---- CLI subcommands ---- */

static int cmd_verify(const char *path) {
  unsigned char *raw = NULL;
  unsigned char *code = NULL;
  size_t raw_len = 0u, code_len = 0u;
  size_t rt_off = 0u, rt_len = 0u;
  char msg[160];
  EvmVerifyCode rc;

  if (!read_file_bytes(path, EVM_HEX_FILE_MAX, &raw, &raw_len)) {
    fprintf(stderr, "evmtool: IO: %s: cannot read file\n", path);
    return 2;
  }
  rc = decode_strict_hex(raw, raw_len, &code, &code_len, msg, sizeof msg);
  free(raw);
  if (rc != EV_OK) {
    fprintf(stderr, "evmtool: %s: %s: %s\n", verify_code_name(rc), path, msg);
    return 1;
  }
  rc = verify_creation(code, code_len, &rt_off, &rt_len, msg, sizeof msg);
  free(code);
  if (rc != EV_OK) {
    fprintf(stderr, "evmtool: %s: %s: %s\n", verify_code_name(rc), path, msg);
    return 1;
  }
  printf("ok verify: creation %lu runtime %lu offset %lu\n",
         (unsigned long)code_len, (unsigned long)rt_len, (unsigned long)rt_off);
  return 0;
}

static int cmd_calldata(const char *txn_path) {
  TxnDoc doc;
  unsigned char *cd = NULL;
  size_t cd_len = 0u;
  char msg[160];

  memset(&doc, 0, sizeof doc);
  if (!parse_txn_file(txn_path, &doc, msg, sizeof msg)) {
    fprintf(stderr, "evmtool: EVM_TXN: %s: %s\n", txn_path, msg);
    return 1;
  }
  if (!encode_txn_calldata(&doc, &cd, &cd_len, msg, sizeof msg)) {
    txn_doc_free(&doc);
    fprintf(stderr, "evmtool: EVM_TXN: %s: %s\n", txn_path, msg);
    return 1;
  }
  print_hex(cd, cd_len, stdout);
  fputc('\n', stdout);
  free(cd);
  txn_doc_free(&doc);
  return 0;
}

static int cmd_txn_run(const char *hex_path, const char *txn_path) {
  static EvmWorld world;
  static EvmWorld bad_world;
  static EvmResult res;
  unsigned char *raw = NULL, *code = NULL, *cd = NULL, *initbuf = NULL;
  size_t raw_len = 0u, code_len = 0u, cd_len = 0u;
  size_t rt_off = 0u, rt_len = 0u;
  TxnDoc doc;
  unsigned char owner[20], stranger[20], view_cd[36], topic0[32], log_want[64], wrong_root[32];
  char msg[160];
  uint32_t i;
  int all_names = 1;

  memset(&doc, 0, sizeof doc);
  memset(owner, 0, sizeof owner); owner[19] = 0xbbu;
  memset(stranger, 0, sizeof stranger); stranger[19] = 0xccu;
  lang_keccak256((const unsigned char *)"Anchored(bytes32,bytes32,uint256)", 33u, topic0);

  if (!read_file_bytes(hex_path, EVM_HEX_FILE_MAX, &raw, &raw_len)) {
    fprintf(stderr, "evmtool: IO: %s: cannot read file\n", hex_path);
    return 2;
  }
  if (decode_strict_hex(raw, raw_len, &code, &code_len, msg, sizeof msg) != EV_OK) {
    free(raw);
    fprintf(stderr, "evmtool: EVM_HEX: %s: %s\n", hex_path, msg);
    return 1;
  }
  free(raw);
  if (verify_creation(code, code_len, &rt_off, &rt_len, msg, sizeof msg) != EV_OK) {
    free(code);
    fprintf(stderr, "evmtool: EVM_VERIFY: %s: %s\n", hex_path, msg);
    return 1;
  }
  if (!parse_txn_file(txn_path, &doc, msg, sizeof msg) ||
      !encode_txn_calldata(&doc, &cd, &cd_len, msg, sizeof msg)) {
    free(code);
    txn_doc_free(&doc);
    fprintf(stderr, "evmtool: EVM_TXN: %s: %s\n", txn_path, msg);
    return 1;
  }

  initbuf = (unsigned char *)malloc(code_len + 32u);
  if (initbuf == NULL) {
    free(code); free(cd); txn_doc_free(&doc);
    fprintf(stderr, "evmtool: OOM: -: out of memory\n");
    return 1;
  }
  memcpy(initbuf, code, code_len);
  memcpy(initbuf + code_len, doc.base_root, 32u);

  world_init(&world);
  world_deploy(&world, initbuf, code_len + 32u, owner, u256_zero(), &res);
  check_ok(res.halt == HALT_RETURN && world.deployed && world.runtime_len == rt_len,
           "txn-deploy-base-root", "deploy failed");

  build_view_calldata("root()", NULL, view_cd);
  world_call(&world, view_cd, 4u, stranger, u256_zero(), &res);
  check_ok(res.halt == HALT_RETURN && res.ret_len == 32u &&
           memcmp(res.ret, doc.base_root, 32u) == 0,
           "txn-genesis-equals-base-root", "genesis root mismatch");

  /* Non-owner refused before state advances. */
  world_call(&world, cd, cd_len, stranger, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_OWNER), "txn-non-owner-refused-4", "expected 4");

  /* Owner anchors txn -> post_root + name slots + LOG2. */
  world_call(&world, cd, cd_len, owner, u256_zero(), &res);
  memcpy(log_want, doc.base_root, 32u);
  put_u256_u64(log_want + 32u, 1u);
  check_ok(res.halt == HALT_STOP && res.ret_len == 0u &&
           res.log_count == 1u && res.logs[0].topic_count == 2u &&
           memcmp(res.logs[0].topics[0], topic0, 32u) == 0 &&
           memcmp(res.logs[0].topics[1], doc.post_root, 32u) == 0 &&
           res.logs[0].data_len == 64u &&
           memcmp(res.logs[0].data, log_want, 64u) == 0,
           "txn-anchor-apply", "anchor failed or log mismatch");

  build_view_calldata("root()", NULL, view_cd);
  world_call(&world, view_cd, 4u, stranger, u256_zero(), &res);
  check_ok(res.halt == HALT_RETURN && res.ret_len == 32u &&
           memcmp(res.ret, doc.post_root, 32u) == 0,
           "txn-root-equals-post-root", "post_root mismatch");

  for (i = 0u; i < doc.repoint_count; i++) {
    unsigned char key[32];
    evm_name_key((const unsigned char *)doc.ns, strlen(doc.ns),
                 (const unsigned char *)doc.repoints[i].name, strlen(doc.repoints[i].name),
                 key);
    build_view_calldata("nameHash(bytes32)", key, view_cd);
    world_call(&world, view_cd, 36u, stranger, u256_zero(), &res);
    if (res.halt != HALT_RETURN || res.ret_len != 32u ||
        memcmp(res.ret, doc.repoints[i].new_hash, 32u) != 0) {
      all_names = 0;
    }
  }
  check_ok(all_names && doc.repoint_count > 0u, "txn-name-slots-set", "nameHash slot mismatch");

  /* Replay of same txn -> GraftError(5). */
  world_call(&world, cd, cd_len, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_STALE), "txn-replay-refused-5", "expected 5");

  /* Wrong base root at genesis -> GraftError(5). */
  memcpy(wrong_root, doc.base_root, 32u);
  wrong_root[31] ^= 0x01u;
  memcpy(initbuf + code_len, wrong_root, 32u);
  world_init(&bad_world);
  world_deploy(&bad_world, initbuf, code_len + 32u, owner, u256_zero(), &res);
  world_call(&bad_world, cd, cd_len, owner, u256_zero(), &res);
  check_ok(is_graft_error(&res, EVM_ERR_STALE), "txn-wrong-base-refused-5", "expected 5");

  printf("evm txn integration: %u checked\n", g_suite_ok);
  free(initbuf);
  free(code);
  free(cd);
  txn_doc_free(&doc);
  return g_fail == 0u ? 0 : 1;
}

static int cmd_dump_txn(const char *hex_path, const char *txn_path) {
  unsigned char *raw = NULL, *code = NULL, *cd = NULL;
  size_t raw_len = 0u, code_len = 0u, cd_len = 0u;
  size_t rt_off = 0u, rt_len = 0u;
  TxnDoc doc;
  unsigned char key0[32], slot_in[64], slot0[32], topic0[32], err_sel[4];
  char msg[160];

  memset(&doc, 0, sizeof doc);
  if (!read_file_bytes(hex_path, EVM_HEX_FILE_MAX, &raw, &raw_len)) {
    fprintf(stderr, "evmtool: IO: %s: cannot read file\n", hex_path);
    return 2;
  }
  if (decode_strict_hex(raw, raw_len, &code, &code_len, msg, sizeof msg) != EV_OK) {
    free(raw);
    fprintf(stderr, "evmtool: EVM_HEX: %s: %s\n", hex_path, msg);
    return 1;
  }
  free(raw);
  if (verify_creation(code, code_len, &rt_off, &rt_len, msg, sizeof msg) != EV_OK) {
    free(code);
    fprintf(stderr, "evmtool: EVM_VERIFY: %s: %s\n", hex_path, msg);
    return 1;
  }
  if (!parse_txn_file(txn_path, &doc, msg, sizeof msg) ||
      !encode_txn_calldata(&doc, &cd, &cd_len, msg, sizeof msg)) {
    free(code);
    txn_doc_free(&doc);
    fprintf(stderr, "evmtool: EVM_TXN: %s: %s\n", txn_path, msg);
    return 1;
  }
  evm_name_key((const unsigned char *)doc.ns, strlen(doc.ns),
               (const unsigned char *)doc.repoints[0].name, strlen(doc.repoints[0].name),
               key0);
  memcpy(slot_in, key0, 32u);
  put_u256_u64(slot_in + 32u, EVM_SLOT_NAMES);
  lang_keccak256(slot_in, 64u, slot0);
  lang_keccak256((const unsigned char *)"Anchored(bytes32,bytes32,uint256)", 33u, topic0);
  evm_selector("GraftError(uint256)", err_sel);

  fputs("creation ", stdout); print_hex(code, code_len, stdout); fputc('\n', stdout);
  fputs("runtime ", stdout); print_hex(code + rt_off, rt_len, stdout); fputc('\n', stdout);
  fputs("base_root ", stdout); print_hex(doc.base_root, 32u, stdout); fputc('\n', stdout);
  fputs("post_root ", stdout); print_hex(doc.post_root, 32u, stdout); fputc('\n', stdout);
  fputs("calldata ", stdout); print_hex(cd, cd_len, stdout); fputc('\n', stdout);
  fputs("topic0 ", stdout); print_hex(topic0, 32u, stdout); fputc('\n', stdout);
  fputs("key0 ", stdout); print_hex(key0, 32u, stdout); fputc('\n', stdout);
  fputs("new0 ", stdout); print_hex(doc.repoints[0].new_hash, 32u, stdout); fputc('\n', stdout);
  fputs("slot0 ", stdout); print_hex(slot0, 32u, stdout); fputc('\n', stdout);
  fputs("err_sel ", stdout); print_hex(err_sel, 4u, stdout); fputc('\n', stdout);

  free(code);
  free(cd);
  txn_doc_free(&doc);
  return 0;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "evmtool: USAGE: -: expected verify|suite|calldata|txn-run|dump-txn\n");
    return 2;
  }
  if (strcmp(argv[1], "verify") == 0 && argc == 3) {
    return cmd_verify(argv[2]);
  }
  if (strcmp(argv[1], "suite") == 0 && (argc == 2 || argc == 3)) {
    return run_suite(argc == 3 ? argv[2] : NULL);
  }
  if (strcmp(argv[1], "calldata") == 0 && argc == 3) {
    return cmd_calldata(argv[2]);
  }
  if (strcmp(argv[1], "txn-run") == 0 && argc == 4) {
    return cmd_txn_run(argv[2], argv[3]);
  }
  if (strcmp(argv[1], "dump-txn") == 0 && argc == 4) {
    return cmd_dump_txn(argv[2], argv[3]);
  }
  fprintf(stderr, "evmtool: USAGE: -: unknown command or wrong argument count\n");
  return 2;
}
