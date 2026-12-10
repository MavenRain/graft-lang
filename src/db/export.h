/* The export printer of langc (S3). `export DB DIR` reads the named
 * definitions of each namespace in the codebase database, decodes their
 * canonical tree bytes (the inverse of tree_encode) and writes
 * DIR/<namespace>.lang: one `def NAME : TYPE := BODY` line for each name,
 * in hash-dependency order. Binder names are fresh. */
#ifndef GRAFT_DB_EXPORT_H
#define GRAFT_DB_EXPORT_H

#include <stdint.h>
#include <stdio.h>

#include "db/db.h"
#include "front/check.h"
#include "front/core.h"

/* Exports every namespace of DB to DIR/<namespace>.lang. M is the checked
 * domain with no program: its names are reserved. MODE controls guest vs kit
 * surface syntax. Success: one JSON counts line on OUT, returns 0. Failure:
 * one JSON fault line on OUT, returns 1. */
int export_program(sqlite3 *db, const Machine *m, CheckMode mode, Arena *arena,
                   const char *dir, FILE *out);

/* Exports the defs in namespace NS whose hash is one of the KEEP_COUNT
 * hashes at KEEP (32 bytes each; KEEP NULL means all defs in NS) into a
 * malloc buffer TEXT of LEN bytes (the caller frees it). When KEEP is not
 * NULL, names already present as ORIGIN_PROGRAM defs in M are skipped on
 * emission and preferred when resolving hash refs. VERB is the fault verb
 * ("export" or "add") printed on OUT. Returns 0, 1 (one fault line on OUT,
 * TEXT NULL) or 2 (no memory, TEXT NULL). */
int export_text(sqlite3 *db, const Machine *m, CheckMode mode, Arena *arena,
                const char *ns, const unsigned char *keep, uint32_t keep_count,
                const char *verb, char **text, size_t *len, FILE *out);

/* Decodes the 'type' row of TYPE_HASH in DB and prints its surface text
 * into ARENA under MODE. Returns 0 (*TEXT set; *FAULT_OUT = DB_FAULT_OK),
 * 1 (refused surface shape; *SHAPE names it; *FAULT_OUT = DB_FAULT_OK) or
 * 2 (DB or OOM fault; *FAULT_OUT gets the mapped DbFault). */
int export_type_text(sqlite3 *db, const Machine *m, CheckMode mode, Arena *arena,
                     const unsigned char type_hash[32],
                     const char **text, const char **shape, DbFault *fault_out);

/* Prints one checked definition from M as anonymous canonical surface text
 * ("def _ : TYPE := BODY\n") into ARENA for M1 embedding input. Returns 1 on
 * success (*TEXT and *LEN set), 0 if unprintable or OOM. */
int export_def_canonical(const Machine *m, CheckMode mode, Arena *arena,
                         const unsigned char *hashes, const unsigned char *known,
                         uint32_t def_index,
                         const unsigned char *term_bytes, size_t term_len,
                         const unsigned char *type_bytes, size_t type_len,
                         const char **text, size_t *len);

#endif
