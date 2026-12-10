# graft-lang status

This build completes slice S4 of milestone M1 (the model-free base signature
and pontoon check pruning) on top of milestone M0 (seed `4dba639`, S1
`6613505`, S2 `fb52e86`) and slice S3 (`eabca38`). Slice S5 (host models
CodeRankEmbed Q8_0 and FastApply-1.5B Q8_0 via fault-injected Ollama HTTP
shims) is next.

## Implemented

- Model-free `graft-lang` base signature (`R3`, `Q-S4-1 (a)`, `Q-S4-2 (a)`,
  M1 to M5): guest builtins `Real` (exact signed 64-bit integer score, no
  float, `realZero`, `realFromSize`, `realNeg`, `realLe`, `realSquash`, kit
  `realOf`) and `Vec` (768 x `int16` packed as 192 `u64` words, `vecZero`,
  `vecFill`, `vecAxis`, `vecAt`, `vecSquash`) with total set proofs `realIsSet`
  and `vecIsSet`; `Code` extended with `codeAtom (atomId : Size)` and
  `codeNorm : Code -> CodeNorm` (with `codeAssoc` case `refl`); `Meaning`
  (`mu`, `meaningIsSet`, `meaningNorm`); `embed` (deterministic SHA-256 M1
  stub over assoc-normal-form tokens, `codeAssoc` case `refl`); exact integer
  `sim` (bound `768 * 2^30 < 2^40`, no float); `Codebase` and
  `range : Codebase -> FreeMon Code`; statically bounded `TopK : Size -> Type 0`
  and `top_k` / `retrieve` (descending score, ascending SHA-256 hash tie-break);
  `apply` (M2 checked candidate + deterministic splice fallback with L2
  boundary observers `codeOn` and `codeOff`), cubical `hcomp` filler
  `applyFill`, `compPath` / `compPathAssoc`, and pure model-free `rewrite`.
  Unused pontoon checks kept under `Q-S2-6 (a)` (`REFUSE_LAW` + `sealed`/`law`,
  `REFUSE_SIG` tables while keeping the Orbit/DAO splice, `state`/`history`
  `REFUSE_STATE`/`REFUSE_HISTORY_WRITE`, and `Map K V` `OP_KMAP*`/`REFUSE_MAP`)
  are pruned cleanly.
- Codebase database `graft.db` and atomic transactions (`R5`, `Q-S3-1 (a)`,
  `Q-S3-2 (a)`, `R1 / E-3`): vendored SQLite `3.54.1` linked into
  `build/langc` and `build/storetool`; shared 6-table schema in
  `src/db/schema.h` (`defs`, `refs`, `names`, `checks` with `checker_hash`,
  `vectors`, `txlog` with `root_hash`, index `defs_type`); domain-tagged
  FIPS 180-4 SHA-256 (`src/base/sha256.{c,h}`, tags `graft-lang/def/v1`,
  `graft-lang/checker/v1`, `graft-lang/root/v1`); canonical syntax-tree
  encoder and reference mapper (`src/db/tree.{c,h}`); generated
  `build/checker_hash.h` (`src/db/checkerhashtool.c`); typed total database
  faults (`Ok`, `Busy`, `Full`, `Corrupt`) in `src/db/db.{c,h}` with zero
  `abort`/`exit`/`assert` in `src/db/`; positional CLI commands in
  `src/main.c` (`add DB FILE`, `rename DB NS OLD NEW`, `export DB DIR`,
  `query DB KIND [ARG]` with all 8 kinds `name`, `hash`, `refs`, `callers`,
  `dependents`, `type`, `find-by-signature`, `history`); same-type transitive
  dependent rehash, `checker_hash` invalidation and type-change refusal with
  full `ROLLBACK`.
- Cubical TT kernel ported from `notary-lang` commit `1bcab14` (`Q-S2-6 (a)`):
  interval `I` (`i0`, `i1`), face terms (`~`, `/\`, `\/`), systems
  `[k -> t]`, `Path` replacing `Eq` (`Q-S2-3 (a)`), `PathP`, `hcomp`,
  internal `hfill`, `transp`, `Glue`/`glue`/`unglue`, `elim` on HITs and
  QIITs, and kit path defs `symm`, `trans` and `transport` in
  `domain/domain.lang`.
- Cell monad and cocell checker (`R2`, row CM, `Q-S2-4 (a)`): `REFUSE_CELL`
  enforced in `src/front/check.c` and tested by `test/check/guest-list.lang`
  and `build/fronttool`; guarded `cofamily` cocells (`Stream`) active.
- R1 no-trap checker removing kit trap sites T-1 to T-10 (`Q-S2-1 (a)`,
  `Q-S2-2 (a)`, `Q-S2-5 (a)`): `AddFits`/`MulFits`/`fits`/`addFits`/`mulFits`
  and `NonZero`/`nonZero` (`REFUSE_TRAP`), trap flag lane and `IR_STMT_TRAP`
  deleted, static heap bounds (`memory` `min = max`, `REFUSE_LOWER` for
  unbounded heap), total `Flag` ABI decode returning `Refused`, guarded
  `i64.div_u`/`i64.rem_u` behind `divisor()`, `CORE_TRAP`/`VAL_TRAP`/
  `EVAL_OVERFLOW` removed, and Wasm opcode verifier `build/notraptool`
  (`src/wasmop.h`, `test/notraptool.c`).
- Cubical domain baseline in `domain/domain.lang`: `Kind`, `Entry`
  (`entryWeight`, `isTerm`, `codeWeight`, `termWeight` with `Option Nat`
  fits evidence), `Addr` and `AddrRegion` (`Bag Addr`, `phi` carrier under
  `Q-S1-2 (a)`), `Code` cell with registered refactoring equivalence
  `codeAssoc` and set squash `codeSquash` (`Q-S1-4 (a)`), and `Hits (bound)`
  with static bound (`Q-S1-5 (a)`), exercised in `examples/codebase.lang`,
  `examples/laws.lang`, `test/check/codebase-path-end.lang`,
  `test/check/hits-bound.lang` and `test/ir/spine.lang`.
- S1, S2, S3 and S4 rulings `Q-S1-1` to `Q-S1-11`, `Q-S2-1` to `Q-S2-6`,
  `Q-S3-1`, `Q-S3-2`, `Q-S4-1` and `Q-S4-2` recorded in `docs/PLAN.md` and
  `SPEC.md`; Hugging Face model card licenses checked via WebFetch
  (`CodeRankEmbed` `mit`, `FastApply-1.5B-v1.0` `apache-2.0`).
- SQLite amalgamation `3.54.1` vendored in `vendor/sqlite/`, built with
  TinyCC and `-DSQLITE_DISABLE_INTRINSIC`, linked into `build/langc` and
  `build/storetool`, and gated by `probe/sqlite-probe.c` (`make probe-sqlite`
  green, sharing `src/db/schema.h`).
- Host capability probe (`probe/CAPABILITY.md`) run under `probe/guard.py`
  (`4096 MB`, `120 s`).
- Gate (`make check`): TinyCC build, Clang `-Wall -Wextra -Wswitch-enum
  -Werror` check across 7 targets, 32 examples, 16 parse refusals, 145
  check refusals, 8 kit-only refusals, 130 evals, 32 IR lowerings, 6 IR
  refusals, 2 golden IR lowerings, 3 notrap module checks, 10 notrap bad
  rows, 12 spine evals, 35 validated and `notraptool`-clean Wasm modules,
  2332 differential cases with 0 mismatches and 0 traps, SQLite probe, 16
  store checks (15 S3 checks plus S4 guest/kit `export` -> `add` round-trip
  and `checker_hash` match), dash scan, review regressions, `build/fronttool`
  and `build/pathtool`.

S4 review also covers zero-limit rewrites, preservation of unselected
entries and duplicate multiplicity. Exact `realBits` and `vecBits` literal
syntax preserves large scores and nonuniform vectors during export and
re-import, including normalized proof types.

## Remaining work (M1 to M3)

1. S5 and S6: rule `Q-S5-1`; connect CodeRankEmbed Q8_0 and FastApply-1.5B
   Q8_0 via fault-injected Ollama HTTP shims, and verify laws L1 to L5 and
   atomic `rewrite` transactions.
2. M2 (S7 to S9): targets `--wasm` (no-trap), `--esm` (no-`throw`),
   `--txn`, `--riscv` (SP1 v6.3.1 RV64IM ELF64) and `--evm` (anchor
   bytecode).
3. M3 (S10 to S13): agent CLI (`fmt`, `check --json`, `mcp`), docs and
   token comparison, discovery and x402 manifests, and final audit.

## Known limits

- Host limits in `docs/host/CAPABILITY.md`: `REFUSE_RUNTIME_CLOSURE` (F9,
  no closures in the first-order IR), `REFUSE_RUNTIME_TREE` (F6, no
  run-time fold over two-branch trees such as `Tree`), `REFUSE_LOWER` when
  run-time heap use has no static bound (`test/ir/spine.lang`,
  `test/ir/lazy.lang`) or when lowering S4 `Real`/`Vec` base-signature ops
  before S7 (`test/ir/base-sim.lang`), single-file source input with no
  `import` or `check --json` (until S10), 1 MiB source file cap and 1 GiB
  arena cap.
- Model card prompt templates were read through a summary model rather than
  raw bytes (`Q-S5-1`).

## Internal boundaries

The front end (`src/front/`, `src/main.c`, `gen/embed.c`,
`domain/domain.lang`) embeds `domain/domain.lang` into `build/domain.c`,
parses, checks (Cubical TT, cell monads, R1 fits evidence), evaluates and
lowers first-order entries with static heap bounds to IR (`src/ir.h`).
`test/parse/`, `test/check/`, `test/eval/`, `test/ir/`, `test/review.sh`,
`build/fronttool` and `build/pathtool` verify lexer limits, refusal rules,
Cubical TT reductions, IR lowering and domain regressions.

The codebase store (`src/base/sha256.{c,h}`, `src/db/`, `vendor/sqlite/`,
`test/storetool.c`, `test/db/`) provides domain-tagged SHA-256 hashing,
canonical syntax-tree encoding and reference remapping, generated checker
hashes (`src/db/checkerhashtool.c` -> `build/checker_hash.h`), typed total
database faults (`DbFault`), atomic transactions (`store_add`, `store_rename`),
multi-namespace export (`export_program`) and all 8 read queries (`query.c`).
`src/db/schema.h` is shared verbatim with `probe/sqlite-probe.c` so the
runtime database and the S1 SQLite probe stay aligned.

The WebAssembly writer and opcode verifier (`src/wasm.c`, `src/wasmop.h`,
`src/target.h`, `test/notraptool.c`, `test/notrap/bad/`, `test/run-wasm.mjs`,
`test/grid.awk`) lower first-order IR directly to trap-free WebAssembly 1.0
bytes with multi-value results for `Flag` inputs, fixed memory
(`initial = max`) and guarded `div_u`/`rem_u`.
`test/gate.sh` checks every built module with `wasm-validate`,
`build/notraptool` and `wasm-objdump -x`, and runs the 2332-case
differential grid comparing Node execution against `langc eval` with zero
traps.
