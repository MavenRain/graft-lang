/* The chain-agnostic EVM anchor back end of slice S9 (Q-S9-1..4 (a)).

   A two-pass assembler: pass 1 appends code and records each PUSH2 label
   site; asm_finish (pass 2) writes the label offsets into those sites. Only
   allowlisted opcodes exist in EvmOp, so the emitter cannot write INVALID
   (0xFE), SELFDESTRUCT, DELEGATECALL, CALL, CREATE, CREATE2 or PUSH0. Every
   jump is a PUSH2 of a JUMPDEST label directly before JUMP or JUMPI.

   State: slot 0 = current root, slot 1 = owner, slot 2 = anchor count, name
   map at keccak256(key . uint256(3)). Every failure is a REVERT with the
   36 bytes GraftError(uint256 code). */
#include "evm.h"

#include <stdint.h>
#include <string.h>

#include "base/keccak.h"
#include "base/sha256.h"

typedef enum {
  OP_STOP = 0x00, OP_ADD = 0x01, OP_MUL = 0x02, OP_SUB = 0x03, OP_LT = 0x10,
  OP_EQ = 0x14, OP_ISZERO = 0x15, OP_SHL = 0x1b, OP_SHR = 0x1c, OP_SHA3 = 0x20,
  OP_CALLER = 0x33, OP_CALLVALUE = 0x34, OP_CALLDATALOAD = 0x35,
  OP_CALLDATASIZE = 0x36, OP_CODESIZE = 0x38, OP_CODECOPY = 0x39, OP_POP = 0x50,
  OP_MLOAD = 0x51, OP_MSTORE = 0x52, OP_SLOAD = 0x54, OP_SSTORE = 0x55,
  OP_JUMP = 0x56, OP_JUMPI = 0x57, OP_JUMPDEST = 0x5b, OP_PUSH1 = 0x60,
  OP_PUSH2 = 0x61, OP_DUP1 = 0x80, OP_DUP2 = 0x81, OP_DUP3 = 0x82,
  OP_LOG2 = 0xa2, OP_RETURN = 0xf3, OP_REVERT = 0xfd
} EvmOp;

typedef enum {
  L_ERR, L_ERR_SELECTOR, L_ERR_CALLDATA, L_ERR_VALUE, L_ERR_OWNER, L_ERR_STALE,
  L_ROOT, L_COUNT, L_OWNER, L_NAME, L_ANCHOR, L_LOOP, L_DONE, L_RETURN, L_LABELS
} Label;

enum { ASM_SITES = 64 };

typedef struct {
  unsigned char code[EVM_PART_CAP];
  size_t size;
  size_t at[L_LABELS];
  int bound[L_LABELS];
  size_t site[ASM_SITES];
  Label label[ASM_SITES];
  size_t sites;
  int full;
} Asm;

static void asm_init(Asm *a) { memset(a, 0, sizeof *a); }

static void asm_byte(Asm *a, unsigned value) {
  if (a->size < EVM_PART_CAP) {
    a->code[a->size] = (unsigned char)(value & 0xffu);
    a->size++;
  } else {
    a->full = 1;
  }
}

static void asm_op(Asm *a, EvmOp op) { asm_byte(a, (unsigned)op); }

/* PUSH1 for 0..255, else PUSH2; never PUSH0 (Q-S9-4 (a)). */
static void asm_push(Asm *a, unsigned value) {
  if (value <= 0xffu) {
    asm_op(a, OP_PUSH1);
    asm_byte(a, value);
  } else {
    asm_op(a, OP_PUSH2);
    asm_byte(a, (value >> 8) & 0xffu);
    asm_byte(a, value & 0xffu);
  }
}

/* A fixed-width PUSH2, so the code size does not depend on VALUE. */
static void asm_push2(Asm *a, size_t value) {
  asm_op(a, OP_PUSH2);
  asm_byte(a, (unsigned)((value >> 8) & 0xffu));
  asm_byte(a, (unsigned)(value & 0xffu));
}

/* PUSHn of N big-endian bytes, 1 <= N <= 32. */
static void asm_push_bytes(Asm *a, const unsigned char *bytes, size_t n) {
  size_t i;
  asm_byte(a, (unsigned)OP_PUSH1 + (unsigned)n - 1u);
  for (i = 0; i < n; i++) asm_byte(a, bytes[i]);
}

static void asm_ref(Asm *a, Label label) {
  if (a->sites < ASM_SITES) {
    a->site[a->sites] = a->size;
    a->label[a->sites] = label;
    a->sites++;
  } else {
    a->full = 1;
  }
  asm_push2(a, 0u);
}

static void asm_bind(Asm *a, Label label) {
  a->at[label] = a->size;
  a->bound[label] = 1;
  asm_op(a, OP_JUMPDEST);
}

static void asm_jump(Asm *a, Label label) {
  asm_ref(a, label);
  asm_op(a, OP_JUMP);
}

static void asm_jump_if(Asm *a, Label label) {
  asm_ref(a, label);
  asm_op(a, OP_JUMPI);
}

/* Jumps to LABEL when the flag on the stack is zero. */
static void asm_jump_unless(Asm *a, Label label) {
  asm_op(a, OP_ISZERO);
  asm_jump_if(a, label);
}

/* Pass 2. Returns 1, or 0 on an overflow or an unbound label. */
static int asm_finish(Asm *a) {
  size_t i;
  if (a->full) return 0;
  for (i = 0; i < a->sites; i++) {
    Label label = a->label[i];
    size_t at = a->at[label];
    size_t site = a->site[i];
    if (!a->bound[label] || at > 0xffffu || site + 2u >= a->size) return 0;
    a->code[site + 1u] = (unsigned char)((at >> 8) & 0xffu);
    a->code[site + 2u] = (unsigned char)(at & 0xffu);
  }
  return 1;
}

void evm_selector(const char *signature, unsigned char selector[4]) {
  unsigned char digest[32];
  lang_keccak256((const unsigned char *)signature, strlen(signature), digest);
  memcpy(selector, digest, 4u);
}

static void put_be64(unsigned char out[8], size_t value) {
  uint64_t v = (uint64_t)value;
  int i;
  for (i = 7; i >= 0; i--) {
    out[i] = (unsigned char)(v & 0xffu);
    v >>= 8;
  }
}

void evm_name_key(const unsigned char *ns, size_t ns_len, const unsigned char *name,
                  size_t name_len, unsigned char key[32]) {
  Sha256Ctx ctx;
  unsigned char len[8];
  sha256_init_tag(&ctx, "graft-lang/name/v1");
  put_be64(len, ns_len);
  sha256_update(&ctx, len, 8u);
  sha256_update(&ctx, ns, ns_len);
  put_be64(len, name_len);
  sha256_update(&ctx, len, 8u);
  sha256_update(&ctx, name, name_len);
  sha256_final(&ctx, key);
}

static void emit_error_entry(Asm *a, Label label, EvmErrorCode code) {
  asm_bind(a, label);
  asm_push(a, (unsigned)code);
  asm_jump(a, L_ERR);
}

/* The error entries and the shared block: with CODE on the stack, REVERT
   with sel(GraftError(uint256)) || uint256 CODE (Q-S9-3 (a)). */
static void emit_errors(Asm *a, int runtime) {
  unsigned char sel[4];
  evm_selector("GraftError(uint256)", sel);
  if (runtime) emit_error_entry(a, L_ERR_SELECTOR, EVM_ERR_SELECTOR);
  emit_error_entry(a, L_ERR_CALLDATA, EVM_ERR_CALLDATA);
  emit_error_entry(a, L_ERR_VALUE, EVM_ERR_VALUE);
  if (runtime) emit_error_entry(a, L_ERR_OWNER, EVM_ERR_OWNER);
  if (runtime) emit_error_entry(a, L_ERR_STALE, EVM_ERR_STALE);
  asm_bind(a, L_ERR);
  asm_push_bytes(a, sel, 4u);
  asm_push(a, 0xe0u);
  asm_op(a, OP_SHL);
  asm_push(a, 0u);
  asm_op(a, OP_MSTORE);
  asm_push(a, 4u);
  asm_op(a, OP_MSTORE);
  asm_push(a, 36u);
  asm_push(a, 0u);
  asm_op(a, OP_REVERT);
}

/* With the selector on the stack: jump to LABEL when it is the selector of
   SIGNATURE. */
static void emit_dispatch(Asm *a, const char *signature, Label label) {
  unsigned char sel[4];
  evm_selector(signature, sel);
  asm_op(a, OP_DUP1);
  asm_push_bytes(a, sel, 4u);
  asm_op(a, OP_EQ);
  asm_jump_if(a, label);
}

/* Refuses with code 2 unless CALLDATASIZE == SIZE. */
static void emit_exact_size(Asm *a, unsigned size) {
  asm_push(a, size);
  asm_op(a, OP_CALLDATASIZE);
  asm_op(a, OP_EQ);
  asm_jump_unless(a, L_ERR_CALLDATA);
}

static void emit_slot_view(Asm *a, Label label, unsigned slot) {
  asm_bind(a, label);
  asm_op(a, OP_POP);
  emit_exact_size(a, 4u);
  asm_push(a, slot);
  asm_op(a, OP_SLOAD);
  asm_jump(a, L_RETURN);
}

/* With KEY on the stack: the name map slot keccak256(key . uint256(3)). */
static void emit_name_slot(Asm *a) {
  asm_push(a, 0u);
  asm_op(a, OP_MSTORE);
  asm_push(a, EVM_SLOT_NAMES);
  asm_push(a, 32u);
  asm_op(a, OP_MSTORE);
  asm_push(a, 64u);
  asm_push(a, 0u);
  asm_op(a, OP_SHA3);
}

static void emit_anchor(Asm *a) {
  static const char event[] = "Anchored(bytes32,bytes32,uint256)";
  unsigned char topic[32];
  lang_keccak256((const unsigned char *)event, sizeof event - 1u, topic);
  asm_bind(a, L_ANCHOR);
  asm_op(a, OP_POP);
  /* calldata: sel || base || post || 0x60 || n || n x (key, old, new) */
  asm_push(a, 132u);
  asm_op(a, OP_CALLDATASIZE);
  asm_op(a, OP_LT);
  asm_jump_if(a, L_ERR_CALLDATA);
  asm_push(a, 0x60u);
  asm_push(a, 68u);
  asm_op(a, OP_CALLDATALOAD);
  asm_op(a, OP_EQ);
  asm_jump_unless(a, L_ERR_CALLDATA);
  asm_push(a, 100u);
  asm_op(a, OP_CALLDATALOAD); /* [n] */
  asm_push(a, EVM_ROWS_MAX);
  asm_push(a, 1u);
  asm_op(a, OP_DUP3);
  asm_op(a, OP_SUB);
  asm_op(a, OP_LT); /* n - 1 < 64, so n = 0 wraps and fails */
  asm_jump_unless(a, L_ERR_CALLDATA);
  asm_op(a, OP_DUP1);
  asm_push(a, 96u);
  asm_op(a, OP_MUL);
  asm_push(a, 132u);
  asm_op(a, OP_ADD);
  asm_op(a, OP_CALLDATASIZE);
  asm_op(a, OP_EQ);
  asm_jump_unless(a, L_ERR_CALLDATA);
  asm_push(a, EVM_SLOT_OWNER);
  asm_op(a, OP_SLOAD);
  asm_op(a, OP_CALLER);
  asm_op(a, OP_EQ);
  asm_jump_unless(a, L_ERR_OWNER);
  asm_push(a, EVM_SLOT_ROOT);
  asm_op(a, OP_SLOAD);
  asm_push(a, 4u);
  asm_op(a, OP_CALLDATALOAD);
  asm_op(a, OP_EQ);
  asm_jump_unless(a, L_ERR_STALE);
  asm_push(a, 96u);
  asm_op(a, OP_MUL);
  asm_push(a, 132u);
  asm_op(a, OP_ADD); /* [end] */
  asm_push(a, 132u); /* [end, off] */
  asm_bind(a, L_LOOP);
  asm_op(a, OP_DUP2);
  asm_op(a, OP_DUP2);
  asm_op(a, OP_LT);
  asm_jump_unless(a, L_DONE);
  asm_op(a, OP_DUP1);
  asm_push(a, 64u);
  asm_op(a, OP_ADD);
  asm_op(a, OP_CALLDATALOAD); /* [end, off, new] */
  asm_op(a, OP_DUP2);
  asm_op(a, OP_CALLDATALOAD);
  emit_name_slot(a); /* [end, off, new, slot] */
  asm_op(a, OP_SSTORE);
  asm_push(a, 96u);
  asm_op(a, OP_ADD);
  asm_jump(a, L_LOOP);
  asm_bind(a, L_DONE);
  asm_op(a, OP_POP);
  asm_op(a, OP_POP);
  asm_push(a, 36u);
  asm_op(a, OP_CALLDATALOAD);
  asm_push(a, EVM_SLOT_ROOT);
  asm_op(a, OP_SSTORE);
  asm_push(a, 1u);
  asm_push(a, EVM_SLOT_COUNT);
  asm_op(a, OP_SLOAD);
  asm_op(a, OP_ADD);
  asm_op(a, OP_DUP1);
  asm_push(a, EVM_SLOT_COUNT);
  asm_op(a, OP_SSTORE);
  asm_push(a, 32u);
  asm_op(a, OP_MSTORE); /* memory: base || count */
  asm_push(a, 4u);
  asm_op(a, OP_CALLDATALOAD);
  asm_push(a, 0u);
  asm_op(a, OP_MSTORE);
  asm_push(a, 36u);
  asm_op(a, OP_CALLDATALOAD);
  asm_push_bytes(a, topic, 32u);
  asm_push(a, 64u);
  asm_push(a, 0u);
  asm_op(a, OP_LOG2);
  asm_op(a, OP_STOP);
}

static void emit_runtime(Asm *a) {
  asm_op(a, OP_CALLVALUE);
  asm_jump_if(a, L_ERR_VALUE);
  asm_push(a, 4u);
  asm_op(a, OP_CALLDATASIZE);
  asm_op(a, OP_LT);
  asm_jump_if(a, L_ERR_SELECTOR);
  asm_push(a, 0u);
  asm_op(a, OP_CALLDATALOAD);
  asm_push(a, 0xe0u);
  asm_op(a, OP_SHR);
  emit_dispatch(a, "anchor(bytes32,bytes32,bytes32[3][])", L_ANCHOR);
  emit_dispatch(a, "root()", L_ROOT);
  emit_dispatch(a, "count()", L_COUNT);
  emit_dispatch(a, "owner()", L_OWNER);
  emit_dispatch(a, "nameHash(bytes32)", L_NAME);
  asm_jump(a, L_ERR_SELECTOR);
  emit_slot_view(a, L_ROOT, EVM_SLOT_ROOT);
  emit_slot_view(a, L_COUNT, EVM_SLOT_COUNT);
  emit_slot_view(a, L_OWNER, EVM_SLOT_OWNER);
  asm_bind(a, L_NAME);
  asm_op(a, OP_POP);
  emit_exact_size(a, 36u);
  asm_push(a, 4u);
  asm_op(a, OP_CALLDATALOAD);
  emit_name_slot(a);
  asm_op(a, OP_SLOAD);
  asm_bind(a, L_RETURN);
  asm_push(a, 0u);
  asm_op(a, OP_MSTORE);
  asm_push(a, 32u);
  asm_push(a, 0u);
  asm_op(a, OP_RETURN);
  emit_anchor(a);
  emit_errors(a, 1);
}

/* The constructor: refuses a call value or a constructor argument that is
   not 32 bytes, stores the genesis root and the owner, then returns the
   runtime code. Sizes are fixed-width PUSH2, so two passes agree. */
static void emit_constructor(Asm *a, size_t ctor_size, size_t runtime_size) {
  asm_op(a, OP_CALLVALUE);
  asm_jump_if(a, L_ERR_VALUE);
  asm_push2(a, ctor_size + runtime_size + 32u);
  asm_op(a, OP_CODESIZE);
  asm_op(a, OP_EQ);
  asm_jump_unless(a, L_ERR_CALLDATA);
  asm_push(a, 32u);
  asm_push2(a, ctor_size + runtime_size);
  asm_push(a, 0u);
  asm_op(a, OP_CODECOPY);
  asm_push(a, 0u);
  asm_op(a, OP_MLOAD);
  asm_push(a, EVM_SLOT_ROOT);
  asm_op(a, OP_SSTORE);
  asm_op(a, OP_CALLER);
  asm_push(a, EVM_SLOT_OWNER);
  asm_op(a, OP_SSTORE);
  asm_push2(a, runtime_size);
  asm_push2(a, ctor_size);
  asm_push(a, 0u);
  asm_op(a, OP_CODECOPY);
  asm_push2(a, runtime_size);
  asm_push(a, 0u);
  asm_op(a, OP_RETURN);
  emit_errors(a, 0);
}

int evm_image(EvmImage *image) {
  Asm runtime;
  Asm ctor;
  size_t first;
  asm_init(&runtime);
  emit_runtime(&runtime);
  if (!asm_finish(&runtime)) return 0;
  asm_init(&ctor);
  emit_constructor(&ctor, 0u, runtime.size);
  first = ctor.size;
  asm_init(&ctor);
  emit_constructor(&ctor, first, runtime.size);
  if (!asm_finish(&ctor) || ctor.size != first) return 0;
  if (runtime.size > EVM_RUNTIME_MAX || first + runtime.size + 32u > EVM_INITCODE_MAX) return 0;
  memcpy(image->code, ctor.code, first);
  memcpy(image->code + first, runtime.code, runtime.size);
  image->size = first + runtime.size;
  image->runtime_offset = first;
  return 1;
}

int evm_write(const IrProgram *prog, FILE *out, FILE *err) {
  static const char hex[] = "0123456789abcdef";
  EvmImage image;
  size_t i;
  (void)prog;
  if (!evm_image(&image)) {
    if (err != NULL) fprintf(err, "langc: EVM: -: the anchor contract does not fit\n");
    return 0;
  }
  for (i = 0; i < image.size; i++) {
    fputc(hex[(image.code[i] >> 4) & 15u], out);
    fputc(hex[image.code[i] & 15u], out);
  }
  fputc('\n', out);
  if (ferror(out)) {
    if (err != NULL) fprintf(err, "langc: IO: -: cannot write the EVM creation code\n");
    return 0;
  }
  return 1;
}
