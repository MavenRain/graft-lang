/* The canonical bytes of a checked core tree (S3, Q-S3-1 (a)). The input is
 * the checked Core of a definition (Machine defs[i].body) or the quote of its
 * type. Bytes: a fixed tag byte for each node, a LEB128 de Bruijn index for a
 * bound variable, the 32-byte hash for a ref to a program definition, the
 * name bytes for a ref to a domain or kit item, Nat as 8 bytes big-endian.
 * Binder names, spans and comments are not in the bytes. */
#ifndef GRAFT_DB_TREE_H
#define GRAFT_DB_TREE_H

#include <stddef.h>

#include "front/core.h"

#define TREE_HASH_BYTES 32u
#define TREE_MAX_DEPTH 4096u

typedef struct {
  unsigned char *bytes;
  size_t len;
  size_t cap;
  int failed;
} TreeBuf;

/* The hashes of the program definitions: HASHES[i * TREE_HASH_BYTES] is the
 * def hash of definition i when KNOWN[i] is 1. Each ref points back, so the
 * hash of a ref is known before its user. */
typedef struct {
  const Machine *m;
  const unsigned char *hashes;
  const unsigned char *known;
  /* When not NULL: USED[i] gets 1 for each program definition i that the
     encoded tree refers to. */
  unsigned char *used;
} TreeRefs;

void tree_buf_init(TreeBuf *buf);
void tree_buf_free(TreeBuf *buf);
/* Appends the canonical bytes of C (NULL root fails buf->failed). Sets
 * buf->failed on NULL root, a depth >= TREE_MAX_DEPTH, a ref with no known
 * hash, an unknown name, an unknown or malformed node or no memory; a failed
 * buffer gets no more bytes. */
void tree_encode(TreeBuf *buf, const TreeRefs *refs, const Core *c);

/* Walks one canonical tree of LEN bytes and rewrites each 32-byte DEF ref
 * that equals OLDS[k * TREE_HASH_BYTES] to NEWS[k * TREE_HASH_BYTES] for
 * 0 <= k < PAIRS. When OUT is NULL, counts matches only. When HITS is not
 * NULL, *HITS gets the count of rewritten refs. Gives 1 on success, or 0 on
 * malformed bytes, bad arguments or no memory. */
int tree_map_refs(TreeBuf *out, const unsigned char *bytes, size_t len,
                  const unsigned char *olds, const unsigned char *news,
                  size_t pairs, size_t *hits);

/* Checks whether canonical type tree BYTES[0..LEN) lies in the closed
 * non-dependent simple-type fragment (non-dependent arrows over Unit, Nat,
 * Sum, Prod, Option, List). Gives 1 (simple), 0 (valid but dependent/other)
 * or -1 (malformed canonical bytes). */
int tree_is_simple_type(const unsigned char *bytes, size_t len);

/* Checks whether canonical type-alias body BYTES[0..LEN) lies in the closed
 * non-dependent simple-type fragment, allowing unmutated DEF references whose
 * alias bodies are verified recursively by ALIAS_OK(CTX, hash). Gives 1, 0,
 * or -1 (malformed bytes, NULL mutated with mutated_count > 0, or error). */
int tree_is_simple_type_alias(const unsigned char *bytes, size_t len,
                              const unsigned char *mutated, size_t mutated_count,
                              int (*alias_ok)(void *ctx, const unsigned char hash[TREE_HASH_BYTES]),
                              void *ctx);

/* Checks whether canonical term tree BYTES[0..LEN) lies in the strictly
 * simply-typed fragment where replacing same-type target bodies cannot alter
 * typing or R1 safety. MUTATED lists MUTATED_COUNT 32-byte hashes whose
 * definitions are changing or rehashing in the current transaction (forbidden
 * inside lambda type annotations). TYPE_OK(CTX, hash) checks each term-level
 * DEF reference and returns 1 (simple type), 0 (non-simple) or -1 (error).
 * ALIAS_OK(CTX, hash) checks each unmutated DEF reference inside a lambda
 * type annotation and returns 1 (expands to a closed simple type), 0 (other)
 * or -1 (error). Gives 1 (safe to rehash without re-check), 0 (requires
 * re-check) or -1 (malformed bytes, bad arguments or callback error). */
int tree_is_simple_term(const unsigned char *bytes, size_t len,
                        const unsigned char *mutated, size_t mutated_count,
                        int (*type_ok)(void *ctx, const unsigned char hash[TREE_HASH_BYTES]),
                        int (*alias_ok)(void *ctx, const unsigned char hash[TREE_HASH_BYTES]),
                        void *ctx);

#endif
