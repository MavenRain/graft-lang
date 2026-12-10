/* The SP1 v6.3.1 RV64IM ELF64 back end of slice S8: src/riscv.c.
   `langc [--kit] build PROG --riscv -o OUT` (Q-S8-1 (a)). */
#ifndef LANG_RISCV_H
#define LANG_RISCV_H

#include <stdio.h>

#include "ir.h"

/* Writes the RV64IM ELF64 image of PROG on OUT. Returns 1, or 0 after a
   message on ERR. */
int riscv_write(const IrProgram *prog, FILE *out, FILE *err);

#endif
