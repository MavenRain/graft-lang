/* The read verb of langc (S3): `langc [--kit] query DB KIND [ARG]` on a
 * database opened read-only.
 * Kinds: name NAME, hash HASH, refs HASH, callers HASH, dependents HASH,
 * type HASH, find-by-signature ARG, history [NAME].
 * HASH is 64 hex chars in either case. Output: one JSON object per line,
 * lowercase hex, sorted by namespace, name and hash; an empty list prints
 * no line and exits 0. */
#ifndef GRAFT_DB_QUERY_H
#define GRAFT_DB_QUERY_H

#include <stddef.h>
#include <stdio.h>

#include "db/db.h"
#include "front/check.h"

/* Environment for forms that decode types or check a text signature.
 * When out_limit > 0, row-emitting queries stop before writing any row that
 * would make total emitted bytes exceed out_limit, and still return 0. */
typedef struct {
  Arena *arena;
  const Machine *domain;
  CheckMode mode;
  Diag *diag;
  size_t out_limit;
} QueryEnv;

/* 1 when FORM is one of the 8 known query kinds, else 0. */
int query_form_known(const char *form);

/* 1 when FORM accepts an omitted ARG (history), else 0. */
int query_form_optional_arg(const char *form);

/* Runs FORM with ARG (NULL allowed for history) on DB using ENV and prints
 * lines on OUT. Returns 0 (ok, including empty list), 1 (one JSON fault line
 * on OUT) or 2 (FORM is not known or missing required ARG; no line). */
int query_run_env(sqlite3 *db, const QueryEnv *env, const char *form,
                  const char *arg, FILE *out);

/* Convenience wrapper with ENV NULL. */
int query_run(sqlite3 *db, const char *form, const char *arg, FILE *out);

#endif
