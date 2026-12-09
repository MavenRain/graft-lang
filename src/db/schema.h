/* The SQLite schema of slice S3 (Q-S3-2 (a)). Shared by src/db/db.c and
 * probe/sqlite-probe.c so the runtime database and the S1 probe keep one
 * verbatim schema text. */
#ifndef GRAFT_DB_SCHEMA_H
#define GRAFT_DB_SCHEMA_H

#define DB_SCHEMA_DDL \
  "CREATE TABLE defs (hash BLOB PRIMARY KEY CHECK (typeof(hash) = 'blob' AND length(hash) = 32)," \
  "  kind TEXT NOT NULL CHECK (kind IN ('term','type','test','contract','proof','equiv'))," \
  "  tree BLOB NOT NULL," \
  "  type_hash BLOB CHECK (type_hash IS NULL OR" \
  "    (typeof(type_hash) = 'blob' AND length(type_hash) = 32))) WITHOUT ROWID;" \
  "CREATE TABLE refs (from_hash BLOB NOT NULL REFERENCES defs(hash)," \
  "  to_hash BLOB NOT NULL REFERENCES defs(hash)," \
  "  PRIMARY KEY (from_hash, to_hash)) WITHOUT ROWID;" \
  "CREATE TABLE names (namespace TEXT NOT NULL, name TEXT NOT NULL," \
  "  hash BLOB NOT NULL REFERENCES defs(hash)," \
  "  PRIMARY KEY (namespace, name)) WITHOUT ROWID;" \
  "CREATE TABLE checks (hash BLOB NOT NULL REFERENCES defs(hash)," \
  "  checker_hash BLOB NOT NULL CHECK (typeof(checker_hash) = 'blob' AND length(checker_hash) = 32)," \
  "  kind TEXT NOT NULL CHECK (kind IN ('typed','test','contract','law'))," \
  "  verdict TEXT NOT NULL, cost INTEGER NOT NULL," \
  "  PRIMARY KEY (hash, checker_hash, kind)) WITHOUT ROWID;" \
  "CREATE TABLE vectors (def_hash BLOB NOT NULL REFERENCES defs(hash)," \
  "  model_hash BLOB NOT NULL CHECK (typeof(model_hash) = 'blob' AND length(model_hash) = 32)," \
  "  vec BLOB NOT NULL CHECK (typeof(vec) = 'blob' AND length(vec) = 1536)," \
  "  PRIMARY KEY (def_hash, model_hash)) WITHOUT ROWID;" \
  "CREATE TABLE txlog (id INTEGER PRIMARY KEY, repointed TEXT NOT NULL," \
  "  new_hashes TEXT NOT NULL," \
  "  root_hash BLOB NOT NULL CHECK (typeof(root_hash) = 'blob' AND length(root_hash) = 32)," \
  "  counts TEXT NOT NULL);" \
  "CREATE INDEX defs_type ON defs(type_hash);"

#endif
