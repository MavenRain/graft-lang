# graft-lang status

This build completes slices S0 and S1 of milestone M0 on the `tcc-wasm`
host kit (seed commit `4dba639`). Milestone M0 is not complete yet: slice
S2 (the Cubical TT kernel port, the R1 no-trap checker removing kit trap
sites T-1 to T-10, and the cubical domain baseline) remains.

## Implemented

- Kit type formers F1 to F14 (DONE, with HOST-LIMIT on F6 run-time trees
  and F9 run-time closures) and F15 (PARTIAL: domain-only indexed families),
  with kit refusal rules R1 to R4 (`REFUSE_DATA`, `REFUSE_AXIOM`,
  `REFUSE_REC`, `REFUSE_NAME`) in `src/front/` and `src/wasm.c`.
- S1 rulings `Q-S1-1` to `Q-S1-11` recorded in `docs/PLAN.md` and
  `SPEC.md`; Hugging Face model card licenses checked via WebFetch
  (`CodeRankEmbed` `mit`, `FastApply-1.5B-v1.0` `apache-2.0`).
- S1 domain baseline in `domain/domain.lang` (ruling `Q-S1-11 (b)`):
  stand-in families `Kind`, `Entry`, `Addr`, `Code`, `Hits (bound)`,
  definitions `entryWeight`, `isTerm`, `codeWeight`, `termWeight`,
  `addrDepth`, and `examples/codebase.lang`.
- SQLite amalgamation `3.54.1` vendored in `vendor/sqlite/`, built with
  TinyCC and `-DSQLITE_DISABLE_INTRINSIC`, and gated by
  `probe/sqlite-probe.c` (`make probe-sqlite`: 6 schema draft tables,
  `PRAGMA user_version = 1`, `PRAGMA foreign_keys = ON`, and negative
  constraint controls).
- Host capability probe (`probe/CAPABILITY.md`) run under `probe/guard.py`
  (`4096 MB`, `120 s`), covering questions 1 to 10, N = 100 and N = 1000
  scaling, and the SQLite probe build and run.
- Gate (`make check`): TinyCC build, Clang `-Wall -Wextra -Wswitch-enum
  -Werror` check, 10 examples, 9 parse refusals, 19 check refusals, 32
  evals, 10 IR checks, 13 validated Wasm modules, 813 differential cases
  with 0 mismatches, SQLite probe, dash scan, review regressions and domain
  regressions.

## Remaining M0 work

1. Rule `Q-S2-1` to `Q-S2-4` and port the Cubical TT kernel (`I`, `F`,
   `Partial`, `Path`, `PathP`, `hcomp`, `hfill`, `transp`, `Glue`) and cell
   monad / cocell check (`REFUSE_CELL`) in S2.
2. Enforce graft-lang R1 (`REFUSE_TRAP`) by removing kit trap sites T-1 to
   T-10 and adding the Wasm no-trap opcode scan in S2 (needs `Q-S2-1` and
   `Q-S2-2`).
3. Give the S1 domain baseline (`domain/domain.lang`) its cubical types in
   S2 (needs items 1 and 2).
4. Complete milestones M1 to M3 after M0: S3 SQLite codebase database
   (`graft.db`), S4 base signature without models, S5 host models and
   Ollama HTTP shims, S6 `rewrite` transactions and laws L1 to L5, S7 to S9
   targets (`--wasm` no-trap, `--esm`, `--txn`, `--riscv`, `--evm`), and
   S10 to S13 agent CLI, docs, discovery and close.

## Known limits

- Kit trap paths T-1 to T-10 remain active until S2: `natAdd` and `natMul`
  trap on u64 overflow (`EVAL_OVERFLOW` and Wasm `trap`), Wasm traps on
  `Flag` arguments above 1, and lazy trap flags remain on values and erased
  proofs (`probe/CAPABILITY.md` sections 1 and 4).
- The kit evaluator has a fuel limit of 20000000 steps (`EVAL_FUEL`, peak
  673.2 MB in the probe) and a depth limit of 2000 (`EVAL_DEPTH` on
  `d1000`, `probe/CAPABILITY.md` sections 3 and 6).
- Host limits in `docs/host/CAPABILITY.md`: `REFUSE_RUNTIME_CLOSURE` (F9,
  no closures in the first-order IR), `REFUSE_RUNTIME_TREE` (F6, no
  run-time fold over two-branch trees such as `Code`), single-file CLI with
  no `import` or `--json`, 1 MiB source file cap and 1 GiB arena cap.
- Cubical `Path` is not yet in the kernel (`NAME_UNKNOWN`); SQLite is not
  yet linked into `build/langc` (S3); model card prompt templates were read
  through a summary model rather than raw bytes (`Q-S5-1`).

## Internal boundaries

The front end (`src/front/`, `src/main.c`, `gen/embed.c`,
`domain/domain.lang`) embeds `domain/domain.lang` into `build/domain.c`,
parses, checks, evaluates and lowers first-order entries to IR (`src/ir.h`).
`test/parse/`, `test/check/`, `test/eval/`, `test/ir/`, `test/review.sh`
and `build/fronttool` verify lexer limits, refusal rules R1 to R4,
evaluator normal forms, IR lowering and domain regressions. Programs cannot
declare families (`REFUSE_DATA`), axioms (`REFUSE_AXIOM`), recursion
(`REFUSE_REC`) or core and domain names (`REFUSE_NAME`).

The WebAssembly writer (`src/wasm.c`, `src/target.h`, `test/run-wasm.mjs`,
`test/grid.awk`) lowers first-order IR directly to WebAssembly MVP bytes
with no external library. `test/gate.sh` checks every built module with
`wasm-validate` and `wasm-objdump -x` and runs the 813-case differential
grid comparing Node execution against `langc eval`.

The SQLite probe (`vendor/sqlite/`, `probe/sqlite-probe.c`,
`probe/guard.py`) isolates the vendored SQLite `3.54.1` amalgamation build
and the 6-table schema draft check (`make probe-sqlite` and `test/gate.sh`).
`build/langc` does not link `sqlite3.o` yet; S3 wires the database store
into the compiler CLI.
