/* Static checker and emulator for SP1 v6.3.1 RV64IM ELF64 files emitted by
 * `langc build PROG --riscv -o OUT` (S8 U2, moved into src/ in S12 U1b,
 * Q-S12-2 (a)). Pure C99, integer-only, zero R1 hazards, no mutable globals. */
#ifndef GRAFT_RVEXEC_H
#define GRAFT_RVEXEC_H

#include <stddef.h>
#include <stdint.h>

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
#define RV_HINT_MAX_BYTES (8u * RV_HINT_WORDS_MAX)
#define RV_R 4u
#define RV_W 2u
#define RV_X 1u

typedef struct {
  int exit_code;    /* 1 for RV_* fault, 2 for USAGE */
  const char *code; /* RV_ELF, RV_OPCODE, RV_ECALL, RV_MEM, RV_FUEL, RV_COMMIT, RV_EXIT, USAGE */
  char msg[256];
} RvError;

typedef struct {
  uint64_t status;  /* 0 = value, 1 = Refused, 2 = bad host call */
  uint64_t value;
} RvResult;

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
  const unsigned char *file;
  unsigned char *owned_file;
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

void rvexec_err_init(RvError *err);
void rvexec_init(RvImage *im);
void rvexec_free(RvImage *im);

/* Attaches borrowed ELF bytes BYTES[0..LEN) to IM (caller keeps BYTES alive
 * until rvexec_free). Refuses LEN > RV_FILE_MAX with RV_ELF. */
int rvexec_attach(RvImage *im, const unsigned char *bytes, size_t len, RvError *err);

/* Adopts malloc-allocated ELF bytes BYTES[0..LEN) into IM (rvexec_free frees
 * them). On failure, frees BYTES as well. */
int rvexec_adopt(RvImage *im, unsigned char *bytes, size_t len, RvError *err);

/* Checks the ELF64 header, program headers, segments, and GRAFT note. */
int rvexec_parse(RvImage *im, RvError *err);

/* Checks every .text word against the E-7 allowlist and ecall rules. */
int rvexec_check_text(const RvImage *im, RvError *err);

/* Allocates and initializes the 5 execution regions (segments, stack, hint). */
int rvexec_load(RvImage *im, RvError *err);

/* Decimal digits only. Wraps modulo 2^64, as on every other target. */
int rvexec_parse_u64(const char *s, size_t n, uint64_t *out);

/* Looks up NAME[0..NAME_LEN) in the sorted GRAFT note entry table. */
int rvexec_find_entry(const RvImage *im, const char *name, size_t name_len, uint32_t *index_out);

/* Runs one call on fresh .bss, stack and hint-page bytes with raw hint bytes. */
int rvexec_call_raw(RvImage *im, const unsigned char *hint, uint64_t hint_len,
                    int has_hint, RvResult *out, RvError *err);

/* Runs one call by entry name and u64 arguments (at most 256 args). */
int rvexec_call_entry(RvImage *im, const char *name, size_t name_len,
                      const uint64_t *args, size_t arg_count, RvResult *out, RvError *err);

/* Parses one `NAME [ARGS...]` line and runs the call. */
int rvexec_call_line(RvImage *im, const char *line, size_t n, RvResult *out, RvError *err);

/* Formats RES into OUT (`<u64>`, `Refused`, or `status 2`). Returns length or 0. */
size_t rvexec_format_result(const RvResult *res, char *out, size_t cap);

#endif
