/* The chain-agnostic EVM anchor back end of slice S9: src/evm.c.
   `langc [--kit] build PROG --evm -o OUT` (Q-S9-1 (a)). The contract is
   fixed: it anchors 32-byte codebase root hashes and name repoints
   (Q-S1-8 (a), Q-S9-2 (a), Q-S9-3 (a), Q-S9-4 (a)). */
#ifndef LANG_EVM_H
#define LANG_EVM_H

#include <stddef.h>
#include <stdio.h>

#include "ir.h"

enum {
  EVM_RUNTIME_MAX = 24576,  /* EIP-170 */
  EVM_INITCODE_MAX = 49152, /* EIP-3860: creation code and constructor argument */
  EVM_PART_CAP = 2048,      /* bytes of one assembled part */
  EVM_ROWS_MAX = 64,        /* repoint rows of one anchor call */
  EVM_SLOT_ROOT = 0,
  EVM_SLOT_OWNER = 1,
  EVM_SLOT_COUNT = 2,
  EVM_SLOT_NAMES = 3        /* name map: slot keccak256(key . uint256(3)) */
};

/* The uint256 code of the GraftError(uint256) revert data (Q-S9-3 (a)). */
typedef enum {
  EVM_ERR_SELECTOR = 1, /* unknown selector or calldata shorter than 4 bytes */
  EVM_ERR_CALLDATA = 2, /* bad calldata shape or bad constructor argument size */
  EVM_ERR_VALUE = 3,    /* call value is not zero */
  EVM_ERR_OWNER = 4,    /* the caller is not the owner */
  EVM_ERR_STALE = 5     /* base is not the current root */
} EvmErrorCode;

/* The creation code: the constructor, then the runtime code. The deployer
   appends the 32-byte genesis root after SIZE bytes. */
typedef struct {
  unsigned char code[2 * EVM_PART_CAP];
  size_t size;
  size_t runtime_offset;
} EvmImage;

/* Assembles the fixed anchor contract into IMAGE. Returns 1, or 0 when a
   part overflows or a label is unbound. */
int evm_image(EvmImage *image);

/* The first 4 bytes of keccak256(SIGNATURE). */
void evm_selector(const char *signature, unsigned char selector[4]);

/* key = SHA-256("graft-lang/name/v1\0" || be64(|ns|) || ns || be64(|name|) || name). */
void evm_name_key(const unsigned char *ns, size_t ns_len, const unsigned char *name,
                  size_t name_len, unsigned char key[32]);

/* Writes the creation code of the anchor contract as lowercase hex and one
   newline on OUT. PROG must have checked; the bytes do not depend on it.
   Returns 1, or 0 after a message on ERR. */
int evm_write(const IrProgram *prog, FILE *out, FILE *err);

#endif
