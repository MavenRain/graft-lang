/* tokcount: counts the 15 task files of docs/TOKENS.md (S11 U3, Q-S11-2 (a)).
   For each file it prints the bytes, the lexical tokens, and the estimate
   ceil(bytes / 4). A lexical token is one maximal run of ASCII letters,
   digits, and `_`, or one other byte that is not white space. Then it prints
   one ratio line for each task plus a total row: graft-lang against Python
   and against Rust, in percent, half up. The numbers are offline estimates.
   They are not the counts of a model tokenizer. */
#include <stdio.h>

#define TASK_COUNT 5u
#define KIND_COUNT 3u

typedef struct {
  unsigned long bytes;
  unsigned long tokens;
} Count;

static const char *const exts[KIND_COUNT] = {"lang", "py", "rs"};

static int is_word(int c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

static int is_space(int c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

/* Counts one file. Gives 0 when the file is absent, has a read error, or
   holds no token. */
static int count_file(const char *path, Count *out) {
  FILE *f = fopen(path, "rb");
  int c;
  int in_word = 0;
  int ok;
  out->bytes = 0ul;
  out->tokens = 0ul;
  if (f == NULL) return 0;
  while ((c = fgetc(f)) != EOF) {
    int word = is_word(c);
    out->bytes++;
    out->tokens += (word ? !in_word : !is_space(c)) ? 1ul : 0ul;
    in_word = word;
  }
  ok = !ferror(f) && out->tokens > 0ul;
  if (fclose(f) != 0) ok = 0;
  return ok;
}

static unsigned long estimate(const Count *c) {
  return (c->bytes + 3ul) / 4ul;
}

/* Gives num against den in percent, half up (0 when den is 0). */
static unsigned long percent(unsigned long num, unsigned long den) {
  if (den == 0ul) return 0ul;
  return (2ul * num * 100ul + den) / (2ul * den);
}

int main(int argc, char **argv) {
  Count counts[TASK_COUNT][KIND_COUNT];
  Count totals[KIND_COUNT];
  unsigned long est_totals[KIND_COUNT];
  char path[320];
  unsigned task;
  unsigned kind;
  if (argc != 3) {
    fprintf(stderr, "usage: tokcount LANG_DIR BASELINE_DIR\n");
    return 2;
  }
  for (kind = 0u; kind < KIND_COUNT; kind++) {
    totals[kind].bytes = 0ul;
    totals[kind].tokens = 0ul;
    est_totals[kind] = 0ul;
  }
  printf("| File | Bytes | Lexical tokens | ceil(bytes / 4) |\n");
  printf("|---|---|---|---|\n");
  for (task = 0u; task < TASK_COUNT; task++) {
    for (kind = 0u; kind < KIND_COUNT; kind++) {
      Count *c = &counts[task][kind];
      unsigned long est;
      int n = snprintf(path, sizeof path, "%s/g%u.%s", argv[kind == 0u ? 1 : 2], task + 1u, exts[kind]);
      if (n < 0 || (size_t)n >= sizeof path || !count_file(path, c)) {
        fprintf(stderr, "FAIL tokcount: cannot count a file of task G%u (.%s)\n", task + 1u, exts[kind]);
        return 1;
      }
      est = estimate(c);
      totals[kind].bytes += c->bytes;
      totals[kind].tokens += c->tokens;
      est_totals[kind] += est;
      printf("| `%s` | %lu | %lu | %lu |\n", path, c->bytes, c->tokens, est);
    }
  }
  printf("\n");
  printf("| Task | Tokens against Python | Tokens against Rust | Estimate against Python | Estimate against Rust |\n");
  printf("|---|---|---|---|---|\n");
  for (task = 0u; task < TASK_COUNT; task++) {
    const Count *lang = &counts[task][0];
    const Count *py = &counts[task][1];
    const Count *rs = &counts[task][2];
    printf("| G%u | %lu%% | %lu%% | %lu%% | %lu%% |\n", task + 1u, percent(lang->tokens, py->tokens),
           percent(lang->tokens, rs->tokens), percent(estimate(lang), estimate(py)),
           percent(estimate(lang), estimate(rs)));
  }
  printf("| Total | %lu%% | %lu%% | %lu%% | %lu%% |\n",
         percent(totals[0].tokens, totals[1].tokens), percent(totals[0].tokens, totals[2].tokens),
         percent(est_totals[0], est_totals[1]), percent(est_totals[0], est_totals[2]));
  return 0;
}
