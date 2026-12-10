/* Atomic rewrite transaction orchestrator (S6, M4, M5, Q-S6-4 (a), R1). */
#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include "model/rewrite.h"

#include <stdlib.h>
#include <string.h>

#include "db/export.h"
#include "db/tree.h"
#include "db/txn.h"
#include "front/front.h"
#include "front/lexer.h"
#include "front/parser.h"
#include "model/apply.h"
#include "model/bind.h"
#include "model/embed.h"
#include "model/model.h"

#define REWRITE_TEXT_LIMIT (16u * 1024u * 1024u)

typedef struct {
  const char *name;
  const char *type_ptr;
  size_t type_len;
  const char *body_ptr;
  size_t body_len;
  const char *def_ptr;
  size_t def_len;
} PropDef;

typedef struct {
  Arena *arena;
  const char *path;
  const char *ns;
  const char *text;
  size_t len;
  CheckMode mode;
  Machine m2;
  Diag diag;
} RewriteRecheckCtx;

static int diag_is_law_code(const char *code) {
  if (code == NULL) return 0;
  return strcmp(code, "PATH_END") == 0
      || strcmp(code, "PATH_OVER") == 0
      || strcmp(code, "GLUE_EQUIV") == 0;
}

static const char *diag_name_or_empty(const Diag *diag) {
  if (diag == NULL || strcmp(diag->def, "-") == 0) return "";
  return diag->def;
}

static int hash_in_list(const unsigned char *list, uint32_t count,
                        const unsigned char hash[TREE_HASH_BYTES]) {
  uint32_t i;
  for (i = 0u; i < count; i++) {
    if (memcmp(list + (size_t)i * TREE_HASH_BYTES, hash, TREE_HASH_BYTES) == 0) return 1;
  }
  return 0;
}

static int name_in_targets(const StoreTargetSnap *targets, uint32_t count, const char *name) {
  uint32_t i;
  for (i = 0u; i < count; i++) {
    if (strcmp(targets[i].name, name) == 0) return 1;
  }
  return 0;
}

static const unsigned char *hash_for_target(const StoreTargetSnap *targets, uint32_t count,
                                            const char *name) {
  uint32_t i;
  if (name == NULL || name[0] == '\0') return NULL;
  for (i = 0u; i < count; i++) {
    if (strcmp(targets[i].name, name) == 0) return targets[i].hash;
  }
  return NULL;
}

/* Splits lexed top-level `def NAME : TYPE := BODY` spans out of TEXT. */
static int extract_prop_defs(Arena *arena, const TokenList *toks,
                             PropDef **out, uint32_t *count_out) {
  uint32_t count = 0u;
  uint32_t idx = 0u;
  size_t i;
  PropDef *defs;
  *out = NULL;
  *count_out = 0u;
  for (i = 0u; i < toks->count; i++) {
    if (toks->items[i].kind == TOK_KW_DEF) count++;
  }
  if (count == 0u) return 1;
  defs = arena_alloc(arena, (size_t)count * sizeof *defs);
  if (defs == NULL) return 0;
  for (i = 0u; i < toks->count && idx < count; i++) {
    size_t name_i;
    size_t colon_i;
    size_t eq_i;
    size_t end_i;
    const Token *t_first;
    const Token *t_last;
    const Token *b_first;
    const Token *b_last;
    const Token *d_first;
    if (toks->items[i].kind != TOK_KW_DEF) continue;
    d_first = &toks->items[i];
    name_i = i + 1u;
    if (name_i < toks->count && toks->items[name_i].kind == TOK_KW_REC) name_i++;
    colon_i = name_i + 1u;
    if (colon_i + 1u >= toks->count
        || toks->items[name_i].kind != TOK_IDENT
        || toks->items[colon_i].kind != TOK_COLON)
      return 0;
    eq_i = colon_i + 1u;
    while (eq_i < toks->count
           && toks->items[eq_i].kind != TOK_DEFINE
           && toks->items[eq_i].kind != TOK_KW_DEF
           && toks->items[eq_i].kind != TOK_EOF) {
      eq_i++;
    }
    if (eq_i >= toks->count || toks->items[eq_i].kind != TOK_DEFINE || eq_i <= colon_i + 1u)
      return 0;
    end_i = eq_i + 1u;
    while (end_i < toks->count
           && toks->items[end_i].kind != TOK_KW_DEF
           && toks->items[end_i].kind != TOK_KW_AXIOM
           && toks->items[end_i].kind != TOK_KW_FAMILY
           && toks->items[end_i].kind != TOK_KW_COFAMILY
           && toks->items[end_i].kind != TOK_EOF) {
      end_i++;
    }
    if (end_i <= eq_i + 1u) return 0;
    t_first = &toks->items[colon_i + 1u];
    t_last = &toks->items[eq_i - 1u];
    b_first = &toks->items[eq_i + 1u];
    b_last = &toks->items[end_i - 1u];
    defs[idx].name = arena_strndup(arena, toks->items[name_i].text, toks->items[name_i].len);
    if (defs[idx].name == NULL) return 0;
    defs[idx].type_ptr = t_first->text;
    defs[idx].type_len = (size_t)((t_last->text + t_last->len) - t_first->text);
    defs[idx].body_ptr = b_first->text;
    defs[idx].body_len = (size_t)((b_last->text + b_last->len) - b_first->text);
    defs[idx].def_ptr = d_first->text;
    defs[idx].def_len = (size_t)((b_last->text + b_last->len) - d_first->text);
    idx++;
    i = end_i - 1u;
  }
  *out = defs;
  *count_out = idx;
  return 1;
}

static Machine *rewrite_recheck(void *ctx, sqlite3 *db, const char *ns, const Machine *m,
                                const unsigned char *keep, uint32_t keep_count,
                                FILE *out, int *printed_flag) {
  RewriteRecheckCtx *c = ctx;
  char *printed = NULL;
  size_t printed_len = 0u;
  char *joined;
  size_t joined_len;
  char constraint[128];
  DeclList decls;
  int rc = export_text(db, m, c->mode, c->arena, ns, keep, keep_count, "rewrite",
                       &printed, &printed_len, out);
  if (rc == 1) {
    if (printed_flag != NULL) *printed_flag = 1;
    return NULL;
  }
  joined = rc == 0 ? arena_alloc(c->arena, c->len + printed_len + 2u) : NULL;
  if (joined == NULL) {
    free(printed);
    store_fault_line(out, "rewrite", NULL, "", "Full", STORE_KIND_DB);
    if (printed_flag != NULL) *printed_flag = 1;
    return NULL;
  }
  joined_len = c->len + 1u + printed_len;
  memcpy(joined, c->text, c->len);
  joined[c->len] = '\n';
  if (printed_len != 0u) memcpy(joined + c->len + 1u, printed, printed_len);
  joined[joined_len] = '\0';
  free(printed);
  diag_init(&c->diag);
  if (front_load(c->arena, c->path, joined, joined_len, &decls, &c->diag)
      && check_program(c->arena, &decls, &c->m2, &c->diag, c->mode)) {
    return &c->m2;
  }
  {
    const char *fname = diag_name_or_empty(&c->diag);
    unsigned char fhash[TREE_HASH_BYTES];
    int has_hash = 0;
    StoreFaultKind fkind = diag_is_law_code(c->diag.code)
        ? STORE_KIND_LAW : STORE_KIND_DEFINITION;
    if (fname[0] != '\0') {
      int found = 0;
      if (store_lookup_name(db, ns, fname, fhash, &found) == SQLITE_OK && found)
        has_hash = 1;
    }
    snprintf(constraint, sizeof constraint, "re-check: %s",
             c->diag.code == NULL ? "?" : c->diag.code);
    store_fault_line(out, "rewrite", has_hash ? fhash : NULL, fname, constraint, fkind);
  }
  if (printed_flag != NULL) *printed_flag = 1;
  return NULL;
}

typedef struct {
  char *name;
  unsigned char hash[TREE_HASH_BYTES];
} NsNameRow;

static int load_ns_names(sqlite3 *db, const char *ns, NsNameRow **rows_out, uint32_t *count_out) {
  sqlite3_stmt *stmt = NULL;
  NsNameRow *rows = NULL;
  uint32_t count = 0u;
  uint32_t cap = 0u;
  uint32_t i;
  int rc;
  *rows_out = NULL;
  *count_out = 0u;
  rc = sqlite3_prepare_v2(db, "SELECT name, hash FROM names WHERE namespace = ?1 ORDER BY name",
                          -1, &stmt, NULL);
  if (rc == SQLITE_OK) rc = sqlite3_bind_text(stmt, 1, ns, -1, SQLITE_STATIC);
  while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
    const unsigned char *nm = sqlite3_column_text(stmt, 0);
    const void *hb = sqlite3_column_blob(stmt, 1);
    size_t nlen;
    char *copy;
    if (nm == NULL || hb == NULL || sqlite3_column_bytes(stmt, 1) != (int)TREE_HASH_BYTES) {
      rc = SQLITE_CORRUPT;
      break;
    }
    if (count == cap) {
      uint32_t ncap = cap == 0u ? 16u : cap * 2u;
      NsNameRow *grown = realloc(rows, (size_t)ncap * sizeof *grown);
      if (grown == NULL) {
        rc = SQLITE_NOMEM;
        break;
      }
      rows = grown;
      cap = ncap;
    }
    nlen = (size_t)sqlite3_column_bytes(stmt, 0);
    copy = malloc(nlen + 1u);
    if (copy == NULL) {
      rc = SQLITE_NOMEM;
      break;
    }
    memcpy(copy, nm, nlen);
    copy[nlen] = '\0';
    rows[count].name = copy;
    memcpy(rows[count].hash, hb, TREE_HASH_BYTES);
    count++;
    rc = SQLITE_OK;
  }
  sqlite3_finalize(stmt);
  if (rc != SQLITE_DONE) {
    for (i = 0u; i < count; i++) free(rows[i].name);
    free(rows);
    return rc;
  }
  *rows_out = rows;
  *count_out = count;
  return SQLITE_OK;
}

static void free_ns_names(NsNameRow *rows, uint32_t count) {
  uint32_t i;
  for (i = 0u; i < count; i++) free(rows[i].name);
  free(rows);
}


int model_rewrite_run(const NetOps *ops, const RewriteRequest *req,
                      Arena *arena, FILE *out) {
  ModelTemplate embed_tpl;
  ModelTemplate apply_tpl;
  int have_embed_tpl = 0;
  int have_apply_tpl = 0;
  char embed_host[256];
  uint16_t embed_port = MODEL_DEFAULT_PORT;
  char apply_host[256];
  uint16_t apply_port = MODEL_DEFAULT_PORT;
  const char *embed_model;
  const char *embed_tpl_path;
  const char *apply_model;
  const char *apply_tpl_path;
  unsigned char embed_model_hash[TREE_HASH_BYTES];
  sqlite3 *db = NULL;
  sqlite3 *owned_db = NULL;
  DbFault dbf = DB_FAULT_CORRUPT;
  unsigned char root_hash[TREE_HASH_BYTES];
  unsigned char q_hash[TREE_HASH_BYTES];
  unsigned char q_vec[STORE_VEC_BYTES];
  StoreTopK topk;
  TokenList prop_toks;
  DeclList prop_decls;
  PropDef *props = NULL;
  uint32_t prop_count = 0u;
  StoreTargetSnap *targets = NULL;
  StoreTxnDef *txn_defs = NULL;
  unsigned char *target_hashes = NULL;
  unsigned char *dep_hashes = NULL;
  uint32_t dep_count = 0u;
  NsNameRow *ns_names = NULL;
  uint32_t ns_name_count = 0u;
  ModelBuf cand_buf;
  ModelBuf ctx_buf;
  char *joined = NULL;
  size_t joined_len = 0u;
  StoreVector *vec_items = NULL;
  uint32_t vec_count = 0u;
  StoreVectors vecs;
  const StoreVectors *vecs_ptr = NULL;
  Machine domain_m;
  Machine machine;
  DeclList dom_decls;
  DeclList joined_decls;
  Diag diag;
  uint32_t l2_checks = 0u;
  uint32_t i;
  int found = 0;
  int in_read = 0;
  int sql_rc;
  int rc = 1;

  memset(&embed_tpl, 0, sizeof embed_tpl);
  memset(&apply_tpl, 0, sizeof apply_tpl);
  memset(&topk, 0, sizeof topk);
  model_buf_init(&cand_buf, REWRITE_TEXT_LIMIT);
  model_buf_init(&ctx_buf, REWRITE_TEXT_LIMIT);

  if (req == NULL || arena == NULL || out == NULL) return 1;
  if (req->ns == NULL || req->ns[0] == '\0') {
    store_fault_line(out, "rewrite", NULL, "", "bad namespace", STORE_KIND_DEFINITION);
    goto cleanup;
  }
  if (req->query_name == NULL || req->query_name[0] == '\0') {
    store_fault_line(out, "rewrite", NULL, "", "bad query name", STORE_KIND_DEFINITION);
    goto cleanup;
  }
  if (req->checker_hash == NULL) {
    store_fault_line(out, "rewrite", NULL, "", "no checker hash", STORE_KIND_DEFINITION);
    goto cleanup;
  }

  /* 1. Templates, endpoints and embed model_hash. */
  embed_model = req->embed_model != NULL && req->embed_model[0] != '\0'
      ? req->embed_model : MODEL_DEFAULT_EMBED_ID;
  embed_tpl_path = req->embed_template != NULL && req->embed_template[0] != '\0'
      ? req->embed_template : MODEL_DEFAULT_EMBED_TEMPLATE;
  {
    ModelFault mf = model_template_load(embed_tpl_path, &embed_tpl);
    if (mf != MODEL_OK) {
      store_fault_line(out, "rewrite", NULL, "", model_fault_text(mf), STORE_KIND_MODEL);
      goto cleanup;
    }
    have_embed_tpl = 1;
    model_hash_compute(embed_model_hash, embed_model, embed_tpl.bytes, embed_tpl.len);
  }
  if (req->embed_url != NULL) {
    ModelFault mf = model_parse_endpoint(req->embed_url, embed_host, sizeof embed_host, &embed_port);
    if (mf != MODEL_OK) {
      store_fault_line(out, "rewrite", NULL, "", model_fault_text(mf), STORE_KIND_MODEL);
      goto cleanup;
    }
  }
  apply_model = req->apply_model != NULL && req->apply_model[0] != '\0'
      ? req->apply_model : MODEL_DEFAULT_APPLY_ID;
  apply_tpl_path = req->apply_template != NULL && req->apply_template[0] != '\0'
      ? req->apply_template : MODEL_DEFAULT_APPLY_TEMPLATE;
  if (req->apply_url != NULL) {
    ModelFault mf = model_parse_endpoint(req->apply_url, apply_host, sizeof apply_host, &apply_port);
    if (mf != MODEL_OK) {
      store_fault_line(out, "rewrite", NULL, "", model_fault_text(mf), STORE_KIND_MODEL);
      goto cleanup;
    }
    mf = model_template_load(apply_tpl_path, &apply_tpl);
    if (mf != MODEL_OK) {
      store_fault_line(out, "rewrite", NULL, "", model_fault_text(mf), STORE_KIND_MODEL);
      goto cleanup;
    }
    have_apply_tpl = 1;
  }

  /* 2. Open DB (if caller did not pass an open handle) and read query vector. */
  if (req->db != NULL) {
    db = req->db;
  } else {
    if (db_open_fault(&owned_db, req->db_path, DB_OPEN_WRITE, &dbf) != DB_OK) {
      store_fault_line(out, "rewrite", NULL, "", db_fault_text(dbf), STORE_KIND_DB);
      goto cleanup;
    }
    db = owned_db;
  }

  /* Pin the name map used for retrieval, export and dependent checking.
   * The read transaction ends before the final write transaction. */
  sql_rc = sqlite3_exec(db, "BEGIN", NULL, NULL, NULL);
  if (sql_rc != SQLITE_OK) {
    store_fault_line(out, "rewrite", NULL, "", db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
    goto cleanup;
  }
  in_read = 1;
  sql_rc = store_root_hash(db, root_hash);
  if (sql_rc != SQLITE_OK) {
    store_fault_line(out, "rewrite", NULL, "", db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
    goto cleanup;
  }
  sql_rc = store_lookup_name(db, req->ns, req->query_name, q_hash, &found);
  if (sql_rc != SQLITE_OK) {
    store_fault_line(out, "rewrite", NULL, req->query_name, db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
    goto cleanup;
  }
  if (!found) {
    store_fault_line(out, "rewrite", NULL, req->query_name, "unknown query name", STORE_KIND_DEFINITION);
    goto cleanup;
  }
  sql_rc = store_vector_get(db, q_hash, embed_model_hash, q_vec, &found);
  if (sql_rc != SQLITE_OK) {
    store_fault_line(out, "rewrite", q_hash, req->query_name, db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
    goto cleanup;
  }
  if (!found) {
    store_fault_line(out, "rewrite", q_hash, req->query_name, "no stored vector", STORE_KIND_DEFINITION);
    goto cleanup;
  }

  /* 3. Host top-k retrieval over stored vectors in M3/D2 order. */
  sql_rc = store_topk_vectors(db, req->ns, embed_model_hash, q_vec, req->k, &topk);
  if (sql_rc != SQLITE_OK) {
    store_fault_line(out, "rewrite", q_hash, req->query_name, db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
    goto cleanup;
  }

  /* 4. Parse caller frontier proposal FILE and verify all names are in top-k. */
  diag_init(&diag);
  memset(&prop_toks, 0, sizeof prop_toks);
  memset(&prop_decls, 0, sizeof prop_decls);
  if (!lex_source(arena, req->prog_path != NULL ? req->prog_path : "<proposal>",
                  req->proposal_text != NULL ? req->proposal_text : "",
                  req->proposal_len, &prop_toks, &diag)
      || !parse_source(arena, req->prog_path != NULL ? req->prog_path : "<proposal>",
                       ORIGIN_PROGRAM, &prop_toks, &prop_decls, &diag)) {
    store_fault_line(out, "rewrite", NULL, diag_name_or_empty(&diag),
                     diag.code != NULL ? diag.code : "PARSE", STORE_KIND_DEFINITION);
    goto cleanup;
  }
  if (prop_decls.count == 0u) {
    store_fault_line(out, "rewrite", NULL, "", "empty proposal", STORE_KIND_DEFINITION);
    goto cleanup;
  }
  for (i = 0u; i < prop_decls.count; i++) {
    const Decl *d = &prop_decls.items[i];
    if (d->kind == DECL_AXIOM) {
      store_fault_line(out, "rewrite", NULL, d->name != NULL ? d->name : "", "REFUSE_AXIOM", STORE_KIND_DEFINITION);
      goto cleanup;
    }
    if (d->kind == DECL_FAMILY || d->kind == DECL_COFAMILY) {
      store_fault_line(out, "rewrite", NULL, d->name != NULL ? d->name : "", "REFUSE_DATA", STORE_KIND_DEFINITION);
      goto cleanup;
    }
    if (d->is_rec) {
      store_fault_line(out, "rewrite", NULL, d->name != NULL ? d->name : "", "REFUSE_REC", STORE_KIND_DEFINITION);
      goto cleanup;
    }
  }
  if (!extract_prop_defs(arena, &prop_toks, &props, &prop_count) || prop_count != (uint32_t)prop_decls.count) {
    store_fault_line(out, "rewrite", NULL, "", "bad proposal", STORE_KIND_DEFINITION);
    goto cleanup;
  }
  targets = calloc((size_t)prop_count, sizeof *targets);
  txn_defs = calloc((size_t)prop_count, sizeof *txn_defs);
  target_hashes = calloc((size_t)prop_count, TREE_HASH_BYTES);
  if (targets == NULL || txn_defs == NULL || target_hashes == NULL) {
    store_fault_line(out, "rewrite", NULL, "", "Full", STORE_KIND_DB);
    goto cleanup;
  }
  for (i = 0u; i < prop_count; i++) {
    uint32_t j;
    int hit = 0;
    for (j = 0u; j < i; j++) {
      if (strcmp(props[j].name, props[i].name) == 0) {
        store_fault_line(out, "rewrite", NULL, props[i].name, "REFUSE_NAME", STORE_KIND_DEFINITION);
        goto cleanup;
      }
    }
    for (j = 0u; j < topk.count; j++) {
      if (strcmp(topk.items[j].name, props[i].name) == 0) {
        targets[i].name = props[i].name;
        memcpy(targets[i].hash, topk.items[j].hash, TREE_HASH_BYTES);
        memcpy(target_hashes + (size_t)i * TREE_HASH_BYTES, topk.items[j].hash, TREE_HASH_BYTES);
        hit = 1;
        break;
      }
    }
    if (!hit) {
      store_fault_line(out, "rewrite", NULL, props[i].name, "not retrieved", STORE_KIND_DEFINITION);
      goto cleanup;
    }
  }

  /* 5. Load domain-only Machine for exporting stored definitions. */
  diag_init(&diag);
  if (!front_load(arena, "<domain>", "", 0u, &dom_decls, &diag)
      || !check_program(arena, &dom_decls, &domain_m, &diag, req->mode)) {
    store_fault_line(out, "rewrite", NULL, "", diag.code != NULL ? diag.code : "DOMAIN", STORE_KIND_DEFINITION);
    goto cleanup;
  }

  /* 6. Export namespace once in topological order so all refs resolve cleanly. */
  {
    char *ns_text = NULL;
    size_t ns_len = 0u;
    TokenList ns_toks;
    PropDef *ns_defs = NULL;
    uint32_t ns_def_count = 0u;
    int erc = export_text(db, &domain_m, req->mode, arena, req->ns,
                          NULL, 0u, "rewrite", &ns_text, &ns_len, out);
    if (erc == 1) goto cleanup;
    if (erc != 0 || ns_text == NULL) {
      free(ns_text);
      store_fault_line(out, "rewrite", NULL, req->ns, "Full", STORE_KIND_DB);
      goto cleanup;
    }
    diag_init(&diag);
    memset(&ns_toks, 0, sizeof ns_toks);
    if (!lex_source(arena, "<export>", ns_text, ns_len, &ns_toks, &diag)
        || !extract_prop_defs(arena, &ns_toks, &ns_defs, &ns_def_count)) {
      free(ns_text);
      store_fault_line(out, "rewrite", NULL, req->ns, "Corrupt", STORE_KIND_DB);
      goto cleanup;
    }

    /* Per target: locate exported line, build phi body span, run FastApply / splice, verify L2. */
    for (i = 0u; i < prop_count; i++) {
      const PropDef *orig_def = NULL;
      uint32_t j;
      ModelBuf orig_buf;
      size_t phi_off;
      size_t phi_len;
      const char *use_type;
      size_t use_type_len;
      ApplyInput ain;
      ApplyResult ares;
      ApplyCheck l2;
      for (j = 0u; j < ns_def_count; j++) {
        if (strcmp(ns_defs[j].name, targets[i].name) == 0) {
          orig_def = &ns_defs[j];
          break;
        }
      }
      if (orig_def == NULL) {
        free(ns_text);
        store_fault_line(out, "rewrite", targets[i].hash, targets[i].name, "Corrupt", STORE_KIND_DB);
        goto cleanup;
      }
      if (orig_def->type_len == props[i].type_len
          && memcmp(orig_def->type_ptr, props[i].type_ptr, orig_def->type_len) == 0) {
        use_type = orig_def->type_ptr;
        use_type_len = orig_def->type_len;
      } else {
        use_type = props[i].type_ptr;
        use_type_len = props[i].type_len;
      }
      model_buf_init(&orig_buf, REWRITE_TEXT_LIMIT);
      if (model_buf_append_cstr(&orig_buf, "def ") != MODEL_OK
          || model_buf_append_cstr(&orig_buf, targets[i].name) != MODEL_OK
          || model_buf_append_cstr(&orig_buf, " : ") != MODEL_OK
          || model_buf_append(&orig_buf, use_type, use_type_len) != MODEL_OK
          || model_buf_append_cstr(&orig_buf, " := ") != MODEL_OK) {
        model_buf_free(&orig_buf);
        free(ns_text);
        store_fault_line(out, "rewrite", targets[i].hash, targets[i].name, "Full", STORE_KIND_DB);
        goto cleanup;
      }
      phi_off = orig_buf.len;
      phi_len = orig_def->body_len;
      if (model_buf_append(&orig_buf, orig_def->body_ptr, orig_def->body_len) != MODEL_OK
          || model_buf_append_byte(&orig_buf, '\n') != MODEL_OK) {
        model_buf_free(&orig_buf);
        free(ns_text);
        store_fault_line(out, "rewrite", targets[i].hash, targets[i].name, "Full", STORE_KIND_DB);
        goto cleanup;
      }
      memset(&ain, 0, sizeof ain);
      ain.orig = (const char *)orig_buf.data;
      ain.orig_len = orig_buf.len;
      ain.phi_off = phi_off;
      ain.phi_len = phi_len;
      ain.snippet = props[i].body_ptr;
      ain.snippet_len = props[i].body_len;
      memset(&ares, 0, sizeof ares);
      {
        int ok_apply;
        if (req->apply_url != NULL) {
          ApplyConfig acfg;
          memset(&acfg, 0, sizeof acfg);
          acfg.host = apply_host;
          acfg.port = apply_port;
          acfg.model_id = apply_model;
          acfg.tpl = &apply_tpl;
          ok_apply = model_apply(ops, &acfg, &ain, &ares);
        } else {
          ok_apply = apply_splice(&ain, &ares);
        }
        if (!ok_apply || ares.code == NULL) {
          apply_result_free(&ares);
          model_buf_free(&orig_buf);
          free(ns_text);
          store_fault_line(out, "rewrite", targets[i].hash, targets[i].name, "Full", STORE_KIND_DB);
          goto cleanup;
        }
      }
      l2 = apply_check_l2(&ain, ares.code, ares.code_len);
      model_buf_free(&orig_buf);
      if (l2 != APPLY_CHECK_OK) {
        apply_result_free(&ares);
        free(ns_text);
        store_fault_line(out, "rewrite", targets[i].hash, targets[i].name,
                         apply_check_text(l2), STORE_KIND_LAW);
        goto cleanup;
      }
      l2_checks++;
      {
        size_t need_nl = (ares.code_len > 0u && ares.code[ares.code_len - 1u] != '\n') ? 1u : 0u;
        size_t dlen = ares.code_len + need_nl;
        char *dcopy = arena_alloc(arena, dlen + 1u);
        if (dcopy == NULL
            || model_buf_append(&cand_buf, ares.code, ares.code_len) != MODEL_OK
            || (need_nl && model_buf_append_byte(&cand_buf, '\n') != MODEL_OK)) {
          apply_result_free(&ares);
          free(ns_text);
          store_fault_line(out, "rewrite", targets[i].hash, targets[i].name, "Full", STORE_KIND_DB);
          goto cleanup;
        }
        if (ares.code_len > 0u) memcpy(dcopy, ares.code, ares.code_len);
        if (need_nl) dcopy[ares.code_len] = '\n';
        dcopy[dlen] = '\0';
        txn_defs[i].name = targets[i].name;
        txn_defs[i].text = dcopy;
        txn_defs[i].text_len = dlen;
      }
      apply_result_free(&ares);
    }

    /* 7. Filter context definitions in ns (not targets and not transitive dependents). */
    sql_rc = store_ns_dependents(db, req->ns, target_hashes, prop_count, &dep_hashes, &dep_count);
    if (sql_rc != SQLITE_OK) {
      free(ns_text);
      store_fault_line(out, "rewrite", NULL, req->ns, db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
      goto cleanup;
    }
    sql_rc = load_ns_names(db, req->ns, &ns_names, &ns_name_count);
    if (sql_rc != SQLITE_OK) {
      free(ns_text);
      store_fault_line(out, "rewrite", NULL, req->ns, db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
      goto cleanup;
    }
    for (i = 0u; i < ns_def_count; i++) {
      uint32_t j;
      int skip = name_in_targets(targets, prop_count, ns_defs[i].name);
      for (j = 0u; !skip && j < ns_name_count; j++) {
        if (strcmp(ns_names[j].name, ns_defs[i].name) == 0
            && hash_in_list(dep_hashes, dep_count, ns_names[j].hash))
          skip = 1;
      }
      if (skip) continue;
      if (model_buf_append(&ctx_buf, ns_defs[i].def_ptr, ns_defs[i].def_len) != MODEL_OK
          || model_buf_append_byte(&ctx_buf, '\n') != MODEL_OK) {
        free(ns_text);
        store_fault_line(out, "rewrite", NULL, req->ns, "Full", STORE_KIND_DB);
        goto cleanup;
      }
    }
    free(ns_text);
  }

  /* 8. Join context + applied candidates and type-check before BEGIN IMMEDIATE. */
  joined_len = ctx_buf.len + cand_buf.len;
  joined = arena_alloc(arena, joined_len + 1u);
  if (joined == NULL) {
    store_fault_line(out, "rewrite", NULL, "", "Full", STORE_KIND_DB);
    goto cleanup;
  }
  if (ctx_buf.len > 0u) memcpy(joined, ctx_buf.data, ctx_buf.len);
  if (cand_buf.len > 0u) memcpy(joined + ctx_buf.len, cand_buf.data, cand_buf.len);
  joined[joined_len] = '\0';

  diag_init(&diag);
  if (!front_load(arena, req->prog_path != NULL ? req->prog_path : "<rewrite>",
                  joined, joined_len, &joined_decls, &diag)
      || !check_program(arena, &joined_decls, &machine, &diag, req->mode)) {
    const char *fname = diag_name_or_empty(&diag);
    const unsigned char *fhash = hash_for_target(targets, prop_count, fname);
    StoreFaultKind fkind = diag_is_law_code(diag.code) ? STORE_KIND_LAW : STORE_KIND_DEFINITION;
    store_fault_line(out, "rewrite", fhash, fname,
                     diag.code != NULL ? diag.code : "CHECK", fkind);
    goto cleanup;
  }

  /* 9. Optional embedding of new and rehashed definitions BEFORE BEGIN IMMEDIATE (D6).
   * Skipped during dry-run --txn emission because apply-txn is model-free. */
  if (req->embed_url != NULL && req->txn_out_path == NULL) {
    EmbedConfig ecfg;
    RewriteRecheckCtx ectx;
    Machine *embed_m = &machine;
    unsigned char fhash[TREE_HASH_BYTES];
    const char *fname = "";
    ModelFault mf = MODEL_OK;
    memset(&ecfg, 0, sizeof ecfg);
    ecfg.host = embed_host;
    ecfg.port = embed_port;
    ecfg.model_id = embed_model;
    ecfg.tpl = &embed_tpl;
    /* Derive every final hash from checked definitions, including dependent
     * laws and types, before any model call or write transaction. */
    if (dep_count > 0u) {
      memset(&ectx, 0, sizeof ectx);
      ectx.arena = arena;
      ectx.path = req->prog_path != NULL ? req->prog_path : "<rewrite>";
      ectx.text = joined;
      ectx.len = joined_len;
      ectx.mode = req->mode;
      embed_m = rewrite_recheck(&ectx, db, req->ns, &machine,
                                dep_hashes, dep_count, out, NULL);
      if (embed_m == NULL) goto cleanup;
    }
    if (!model_embed_machine_missing(ops, &ecfg, embed_m, req->mode, arena,
                                     db, embed_model_hash,
                                     &vec_items, &vec_count, fhash, &fname, &mf)) {
      store_fault_line(out, "rewrite", fhash, fname, model_fault_text(mf), STORE_KIND_MODEL);
      goto cleanup;
    }
    memset(&vecs, 0, sizeof vecs);
    memcpy(vecs.model_hash, embed_model_hash, TREE_HASH_BYTES);
    vecs.items = vec_items;
    vecs.count = vec_count;
    vecs_ptr = &vecs;
  }

  sql_rc = sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
  if (sql_rc != SQLITE_OK) {
    store_fault_line(out, "rewrite", NULL, "", db_fault_text(db_fault(sql_rc)), STORE_KIND_DB);
    goto cleanup;
  }
  in_read = 0;

  /* 10. Optional pre-commit hook (TOCTOU testing) and atomic store_rewrite transaction. */
  if (req->before_commit != NULL)
    (void)req->before_commit(req->before_commit_ctx, db);

  {
    StoreRewriteOpts ropts;
    RewriteRecheckCtx rctx;
    TxnEmitTarget emit_target;
    memset(&ropts, 0, sizeof ropts);
    ropts.targets = targets;
    ropts.target_count = prop_count;
    ropts.vecs = vecs_ptr;
    ropts.law_cost = l2_checks > 0u ? l2_checks : 1u;
    ropts.root_hash = root_hash;
    if (req->txn_out_path != NULL) {
      emit_target.out_path = req->txn_out_path;
      ropts.dry_run = 1;
      ropts.txn_defs = txn_defs;
      ropts.txn_def_count = prop_count;
      ropts.txn_hook = txn_emit_file_hook;
      ropts.txn_hook_ctx = &emit_target;
    }
    memset(&rctx, 0, sizeof rctx);
    rctx.arena = arena;
    rctx.path = req->prog_path != NULL ? req->prog_path : "<rewrite>";
    rctx.ns = req->ns;
    rctx.text = joined;
    rctx.len = joined_len;
    rctx.mode = req->mode;
    rc = store_rewrite(db, req->ns, &machine, req->checker_hash, &ropts,
                       rewrite_recheck, &rctx, out);
  }

cleanup:
  if (in_read) sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
  free(vec_items);
  free_ns_names(ns_names, ns_name_count);
  free(dep_hashes);
  free(target_hashes);
  free(txn_defs);
  free(targets);
  model_buf_free(&cand_buf);
  model_buf_free(&ctx_buf);
  store_topk_free(&topk);
  if (owned_db != NULL) db_close(owned_db);
  if (have_embed_tpl) model_template_free(&embed_tpl);
  if (have_apply_tpl) model_template_free(&apply_tpl);
  return rc;
}
