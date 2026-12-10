/* skilltool: proves that each program block of SKILL.md is equal to its
   file in examples/skill/ (S11 U1, Q-S11-1 (a)). It also checks the YAML
   front matter, required sections, balanced code fences, and absence of
   U+2013 / U+2014 dashes in SKILL.md and all five example files. */
#include <stdio.h>
#include <string.h>

#define DOC_CAP (1u << 20)
#define PROG_CAP (1u << 16)
#define NAME_COUNT 5u
#define HEAD_COUNT 4u

static char doc[DOC_CAP];
static char prog[PROG_CAP];
static const char *const names[NAME_COUNT] = {
    "g1.lang", "g2.lang", "g3.lang", "g4.lang", "g5.lang",
};
static const char *const heads[HEAD_COUNT] = {
    "Routing rule", "The loop", "Verbs", "Examples",
};

static int fail(const char *what, const char *name) {
  fprintf(stderr, "FAIL skilltool: %s: %s\n", what, name);
  return 1;
}

/* Reads a text file. Gives 0 when the file is absent, is too large, or
   holds a NUL byte. */
static int slurp(const char *path, char *buf, size_t cap, size_t *len) {
  FILE *f = fopen(path, "rb");
  size_t n;
  int ok;
  if (f == NULL) return 0;
  n = fread(buf, 1u, cap, f);
  ok = !ferror(f) && n < cap && memchr(buf, '\0', n) == NULL;
  if (fclose(f) != 0) ok = 0;
  buf[ok ? n : 0u] = '\0';
  *len = n;
  return ok;
}

/* Gives 1 when text holds UTF-8 U+2013 (E2 80 93) or U+2014 (E2 80 94). */
static int has_dash(const char *buf, size_t len) {
  size_t i;
  for (i = 0u; i + 2u < len; i++) {
    unsigned char a = (unsigned char)buf[i];
    unsigned char b = (unsigned char)buf[i + 1u];
    unsigned char c = (unsigned char)buf[i + 2u];
    if (a == 0xE2u && b == 0x80u && (c == 0x93u || c == 0x94u)) return 1;
  }
  return 0;
}

static size_t count(const char *text, const char *needle) {
  size_t n = 0u;
  size_t step = strlen(needle);
  const char *p = strstr(text, needle);
  while (p != NULL) {
    n++;
    p = strstr(p + step, needle);
  }
  return n;
}

/* Gives 1 when the front matter (text before end) holds key. */
static int front_has(const char *end, const char *key) {
  const char *p = strstr(doc, key);
  return p != NULL && p < end;
}

/* Checks that fenced ``` blocks are balanced and contain at least one
   `$ build/langc ` command line. */
static int check_fences(const char *path) {
  const char *p = doc;
  int in_fence = 0;
  size_t cmd_count = 0u;
  while (*p != '\0') {
    const char *nl = strchr(p, '\n');
    size_t line_len = nl != NULL ? (size_t)(nl - p) : strlen(p);
    if (line_len >= 3u && p[0] == '`' && p[1] == '`' && p[2] == '`') {
      in_fence = !in_fence;
    } else if (in_fence && line_len >= 14u && memcmp(p, "$ build/langc ", 14u) == 0) {
      cmd_count++;
    }
    if (nl == NULL) break;
    p = nl + 1;
  }
  if (in_fence) return fail("unclosed code fence", path);
  if (cmd_count == 0u) return fail("no `$ build/langc ` command block found", path);
  return 0;
}

static int check_block(const char *dir, const char *name) {
  char marker[320];
  char path[320];
  const char *block;
  const char *end;
  size_t prog_len;
  int m = snprintf(marker, sizeof marker, "\nFile: `%s/%s`\n\n```lang\n", dir, name);
  int p = snprintf(path, sizeof path, "%s/%s", dir, name);
  if (m < 0 || (size_t)m >= sizeof marker || p < 0 || (size_t)p >= sizeof path) {
    return fail("the directory name is too long", dir);
  }
  if (count(doc, marker) != 1u) {
    return fail("SKILL.md must hold one program block for", path);
  }
  block = strstr(doc, marker) + m;
  end = strstr(block, "\n```\n");
  if (end == NULL) {
    return fail("the program block has no end for", path);
  }
  if (!slurp(path, prog, sizeof prog, &prog_len)) {
    return fail("cannot read", path);
  }
  if (has_dash(prog, prog_len)) {
    return fail("en-dash or em-dash in", path);
  }
  if ((size_t)(end + 1 - block) != prog_len || memcmp(block, prog, prog_len) != 0) {
    return fail("the program block is not equal to", path);
  }
  return 0;
}

int main(int argc, char **argv) {
  char head[64];
  const char *front_end;
  size_t doc_len;
  size_t i;
  if (argc != 3) {
    fprintf(stderr, "usage: skilltool SKILL.md DIR\n");
    return 2;
  }
  if (!slurp(argv[1], doc, sizeof doc, &doc_len)) {
    return fail("cannot read", argv[1]);
  }
  if (has_dash(doc, doc_len)) {
    return fail("en-dash or em-dash in", argv[1]);
  }
  front_end = strncmp(doc, "---\n", 4u) == 0 ? strstr(doc + 3, "\n---\n") : NULL;
  if (front_end == NULL) {
    return fail("no front matter", argv[1]);
  }
  if (!front_has(front_end, "\nname: graft-lang\n") || !front_has(front_end, "\ndescription: ")) {
    return fail("the front matter needs name: graft-lang and description", argv[1]);
  }
  for (i = 0u; i < HEAD_COUNT; i++) {
    snprintf(head, sizeof head, "\n## %s\n", heads[i]);
    if (count(front_end, head) != 1u) {
      return fail("SKILL.md must hold one section", heads[i]);
    }
  }
  if (check_fences(argv[1]) != 0) {
    return 1;
  }
  if (count(doc, "\nFile: `") != NAME_COUNT) {
    return fail("SKILL.md must hold 5 program blocks", argv[1]);
  }
  for (i = 0u; i < NAME_COUNT; i++) {
    if (check_block(argv[2], names[i]) != 0) return 1;
  }
  printf("skilltool: %u program blocks equal their files\n", (unsigned)NAME_COUNT);
  return 0;
}
