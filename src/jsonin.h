/* Strict RFC 8259 JSON parser into an Arena (S10 U3, Q-S10-3 (a)).
   Integer-only, bounded depth (32), duplicate-key refusal, UTF-8 validation. */
#ifndef GRAFT_JSONIN_H
#define GRAFT_JSONIN_H

#include <stddef.h>
#include <stdint.h>

#include "front/base.h"

typedef enum {
  JSON_NULL,
  JSON_FALSE,
  JSON_TRUE,
  JSON_NUMBER,
  JSON_STRING,
  JSON_ARRAY,
  JSON_OBJECT
} JsonKind;

typedef struct JsonValue JsonValue;
struct JsonValue {
  JsonKind kind;
  const char *text;
  size_t len;
  const char *key;
  size_t key_len;
  const JsonValue *first;
  const JsonValue *next;
  uint32_t count;
};

typedef enum {
  JSONIN_OK,
  JSONIN_SYNTAX,
  JSONIN_DEPTH,
  JSONIN_UTF8,
  JSONIN_DUP_KEY,
  JSONIN_OOM
} JsonStatus;

#define JSONIN_DEPTH_MAX 32u

JsonStatus jsonin_parse(Arena *arena, const char *bytes, size_t len, const JsonValue **out);
const JsonValue *jsonin_get(const JsonValue *object, const char *key);
int jsonin_has_nul(const JsonValue *string);

#endif
