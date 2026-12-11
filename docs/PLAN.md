# graft-lang plan

This file holds the rulings, the reading of the no-runtime-error rule on the
tcc-wasm kit, the codebase database, the type formers, the models, readings
M1 to M7, the base signature, the targets, the agent surface, the slices and
the questions. `design/DESIGN.md` is the source of the first rulings of
section 1. The S1 rulings come from the USER dialog on 2026-12-08. Every
section is ruled: S13 closed the plan, and section 11 has no open question.

## 1. Rulings

- R1 (no runtime error or trap). "First, nothing that can cause a runtime
  error (or trap) is allowed to typecheck." (`design/DESIGN.md`, section 1.)
- H1 (host). TinyCC. PIN: `tcc 0.9.28rc 2026-09-04 mob@0fb54300`. Kit:
  `lang-template` `hosts/tcc-wasm` at `5265a2a` (precedent: `notary-lang`,
  `errand-lang`). (`design/DESIGN.md`, section 1.)
- T1 (run targets). Wasm module, JS ES module and JSON transaction. Not
  selected: Native C99 unit. (`design/DESIGN.md`, section 5.)
- T2 (proof forms). RISC-V zkVM ELF and EVM bytecode. Not selected: Lean 4
  export. (`design/DESIGN.md`, section 5.)
- R2 (type formers). Only cell monads and their duals, as cubical type
  theory represents them computationally. (`design/DESIGN.md`, section 1.)
- R3 (base types and operations). Only the minimum needed to implement the
  denotational design of a codebase rewriting system (`embed`, `sim`,
  `retrieve`, `apply` as `hcomp`, `rewrite`, `mu`). (`design/DESIGN.md`,
  sections 1 and 2.)
- R4 (models). One embedding model and one fast apply model, each at most
  3 GB on disk. (`design/DESIGN.md`, section 1.)
- R5 (codebase database). A codebase is a single-file database of typed,
  resolved, checked definitions keyed by syntax tree hash. Each reference
  is replaced by its target hash, and each inferred type is stored. Names
  are metadata: a namespace maps names to hashes. Text files are an input
  format and an export view. A change is an atomic transaction: same type
  rehashes dependents and runs affected tests, contracts and proofs before
  commit; new type waits until each affected dependent updates and checks;
  a failed transaction names the definition, contract or type constraint at
  fault. Agents query callers, types, dependents and signature matches.
  (`design/DESIGN.md`, section 3.)
- A1 (agent surface). The agent criteria of `design/DESIGN.md` section 4
  are deliverables. Section 9 places each one.
- Name. `graft-lang`. Repository `MavenRain/graft-lang`, private at first.
  (`design/DESIGN.md`, section 5.)

### The S1 rulings

The USER ruled these questions on 2026-12-08. Section 11 has the text of
each question.

- Q-S1-1 (a). `Code` is `graft-lang` definitions only in v1. `Meaning` is
  the typed core denotation. `mu` is the core evaluator.
- Q-S1-2 (a). `phi` is a finite set of syntax tree addresses into the
  canonical AST.
- Q-S1-3 (a). Readings M1 to M7 of section 6 are confirmed.
- Q-S1-4 (a). Built-in verified equivalences, and user equivalences that a
  cubical `Path` or `Glue` proof term proves.
- Q-S1-5 (a). `k` of `top_k` is a static bound in the type.
- Q-S1-6 (a). The SQLite amalgamation `3.54.1`, built by TinyCC with
  `-DSQLITE_DISABLE_INTRINSIC`.
- Q-S1-7 (a). A static RV64IM ELF64 for SP1 v6.3.1 with its six pinned
  syscalls.
- Q-S1-8 (a). A root-hash and name-repoint anchor contract, as
  chain-agnostic EVM bytecode.
- Q-S1-9 (a). Placeholder prices ($0.01 to $0.20 for each call), a native
  `langc serve` built by TinyCC, and the account-wide `FUNDING.yml`, until
  the USER gives the values.
- Q-S1-10 (a). The USER permits the fetch of the Hugging Face model cards.
  Section 5 has the result.
- Q-S1-11 (b). S1 replaces the kit sample domain with a baseline of the
  same shapes. Not selected: (a) keep the sample in S1 and replace it in S2.

### The S2 rulings

The USER ruled these on 2026-12-09 (S2 STEP 1, two dialogs).

- Q-S2-1 (a). `Nat` has a bound in its type. The checker proves that each
  sum and each product stays in the 64-bit word, or it refuses. No
  operation traps on overflow (T-1).
- Q-S2-2 (a). Recursion is structural only. Each checked term has a static
  step bound. A step or depth limit is a compiler diagnostic and never a
  program result (T-10).
- Q-S2-3 (a). `Path` replaces `Eq`. The kit names `refl`, `symm`, `trans`,
  `transport` and `cong` stay as definitions over `Path`.
- Q-S2-4 (a). The cell monad reading (row CM, `REFUSE_CELL`) and the cocell
  reading of `notary-lang` and `trustee-lang` carry over without change.
- Q-S2-5 (a). Keep the `notary-lang` T-8 form: guarded `i64.div_u` and
  `i64.rem_u` behind `divisor()` (a zero divisor maps to 1 so the opcode
  cannot trap), checked by `build/notraptool`.
- Q-S2-6 (a). Port the `notary-lang` S2 source as is so its checks and tests
  stay as regressions; S4 prunes what the `graft-lang` base signature
  replaces.

### The S3 rulings

The USER ruled these on 2026-12-09 (S3 STEP 1, one dialog).

- Q-S3-1 (a). The definition hash is SHA-256 over the canonical syntax tree
  bytes, with a domain tag in front of the bytes. A key has 32 bytes, as in
  `probe/sqlite-probe.c`.
- Q-S3-2 (a). The schema is the schema of `probe/sqlite-probe.c` as S1
  leaves it: 6 tables, `WITHOUT ROWID` keys, 32-byte blob `CHECK`s, a
  1536-byte `vec` keyed by `(def_hash, model_hash)`, and the `txlog` columns
  `id`, `repointed`, `new_hashes`, `root_hash` and `counts`. Each open sets
  `PRAGMA foreign_keys = ON` and a `1000 ms` busy timeout, and checks
  `PRAGMA user_version = 1`.
### The S4 rulings

The USER ruled these on 2026-12-09.

- Q-S4-1 (a). `Real` is the exact signed 64-bit integer score type (M3).
  `sim` is the exact `i64` dot product of two `Vec` values, with the bound
  `768 * 2^30` and no float. `Vec` is 768 signed 16-bit fixed-point
  components. `Name` stays only if an operation of section 7 uses it.
  `top_k` has the static `k` bound of Q-S1-5 (a) in its type. `range` has
  the type `Codebase -> FreeMon Code`, because guest mode refuses the kit
  `List` with `REFUSE_CELL`. `Code`, `Codebase`, `Meaning` and `mu` follow
  Q-S1-1 (a) and M1 to M4. S4 also prunes the unused pontoon checks that
  Q-S2-6 (a) kept (`REFUSE_SIG`, `REFUSE_STATE`, `REFUSE_HISTORY_WRITE`,
  `REFUSE_LAW`, `REFUSE_MAP`) and their pontoon-only domain and test files.
- Q-S4-2 (a). `Vec` and `Real` get total builtin set proofs (`vecIsSet`,
  `realIsSet`: finite data with decidable equality). `embed`, `mu` and
  `top_k` are folds over `Code` into those sets. The M1 stored-vector key
  is an assoc-normal-form hash, so the `codeAssoc` case is `refl`.
### The S5 rulings

The USER ruled this on 2026-12-09.

- Q-S5-1 (a). Each prompt template is a pinned file in the repository
  (`models/coderankembed.prompt` and `models/fastapply.prompt`).
  `model_hash` is a domain-tagged SHA-256 over the model id and the
  template bytes. Embed input has a cap of the local 2048-token window.
  `make check` runs only deterministic fault-injected HTTP shims. A live
  Ollama smoke test is optional and manual.

### The S6 rulings

The USER accepted S5 commit `9b76190` (tree `2c413e29`, S5 plus a review delta
of 11 files, 81 `modeltool` checks) as the S6 baseline, and ruled Q-S6-1 to
Q-S6-4 on 2026-12-10 (S6 STEP 1, one dialog).

- Q-S6-1 (a). Law form. S6 discharges L1 to L5 with a closed suite and law
  rows. `examples/laws-s6.lang` holds checked `refl` and `Path` terms on
  concrete codebases, and keeps the for-all terms that already hold (for
  example `embedAssocRefl`). Each `rewrite` transaction also writes
  `checks.kind = 'law'` rows (L1 shared vector key, L2 `apply_check_l2`, L3
  closed recheck). S6 adds no new kernel proof rule, because `apply`,
  `codeOn`, `codeOff`, `rewriteEntries` and `top_k` are C builtins that stay
  stuck on open arguments.
- Q-S6-2 (a). L5 user equivalences. Classify by type shape. A definition whose
  checked type is `Path Code a b`, `Equiv A B`, or a `ua` / `Glue` path
  between types is stored with `kind = 'equiv'` and survives `export` then
  `add`. An unproved equivalence is a checker refusal (no axioms,
  `REFUSE_AXIOM`). The only built-in `Code` refactoring stays `codeAssoc`, so
  the L1 vector key stays shared.
- Q-S6-3 (a). L4 scope. L4 terms compose refactoring steps (`Path Code` from
  `codeAssoc` or L5 equivalences) by `compPath`, with `compPathAssoc` rows. A
  store row checks that two sequential `rewrite` transactions give the same
  final hashes as the composed rewrite, through the `txlog` chain.
- Q-S6-4 (a). `rewrite` CLI. `langc [--kit] rewrite DB FILE --query NAME --k N`
  plus the apply flags (`--apply-url`, `--apply-model`, `--apply-template`)
  and the embed flags (`--embed-url`, `--embed-model`, `--embed-template`).
  `FILE` is the caller frontier proposal (M5): one `def` for each retrieved
  name, and `phi` is the body span of that definition. The namespace comes
  from the `FILE` name, as with `add`. The query vector is the stored vector
  of `NAME`, so retrieval uses no network. The transaction reads each target
  again inside `BEGIN IMMEDIATE` and faults if the target changed. New and
  rehashed definitions get vectors only with `--embed-url`, as with `add`. A
  name in `FILE` that is not in the top-`k` set is a fault
  (`"kind":"definition"`, constraint `not retrieved`).
- S6 defaults (D1 to D3). D1: `checks.kind = 'law'` rows use the existing
  `CHECKER_HASH`. D2: host top-`k` order is the M3 order (score descending,
  then definition hash ascending, then truncate to `k`). D3: `rewriteMeaning`
  and `meaningCode` go into `domain/domain.lang`; the checker hash moves and
  gate row 12 re-checks stored definitions.

### The S7 rulings

The USER accepted S6 commit `012fd9c` (tree `9822ae4a`, S6 plus a review delta
of 8 files, 109 `modeltool` checks) as the S7 baseline, and ruled Q-S7-1 to
Q-S7-4 on 2026-12-10 (S7 STEP 1, one dialog).

- Q-S7-1 (a). `--wasm` and `--esm` CLI and Flag ABI. `langc build PROG [--wasm
  | --esm] -o OUT [--runtime]`; `--wasm` is the explicit default preserving
  `build PROG -o OUT`; `--wasm` with `--esm` and `--runtime` with `--esm` are
  refused with a typed `USAGE` fault. In `--esm`, entries with a `Flag`
  parameter return `[status, value]` BigInt arrays (a `Flag` argument >= 2
  returns `[1n, 0n]` without running the body), matching `wasm.c` `entry_pair`;
  other entries return one BigInt; non-identifier names keep string export
  names `export { nl_eK as "NAME" }`.
- Q-S7-2 (a). ESM total arithmetic and heap bounds. `nl_div` returns `x` on
  `d === 0n` (`d === 0n ? x : x / d`) and `nl_mod` returns `0n` on `d === 0n`
  (`d === 0n ? 0n : x % d`), mirroring `wasm.c` `b | (b == 0)`. `nl_load`
  uses `?? 0n`, and `nl_store` bound-checks against `nl_cap`. `build/esmtool`
  enforces these exact guard forms and refuses all 13 bad rows in
  `test/esm/bad/`.
- Q-S7-3 (a). `--txn` CLI and schema. `langc [--kit] rewrite DB FILE --query
  NAME --k N ... --txn OUT` performs a dry run in `store_rewrite` (`ROLLBACK`
  instead of `COMMIT`), emits one deterministic JSON transaction document of
  schema `graft-lang/txn/v1`, and leaves `DB` unchanged. A new verb `langc
  [--kit] apply-txn DB TXN` applies a transaction document. `build --txn` is
  refused with a typed `USAGE` fault. Fixed top-level key order: `schema`,
  `checker_hash`, `namespace`, `base_root`, `targets` (`name`, `hash`), `defs`
  (`name`, canonical `text`), `new_hashes`, `repoints` (`name`, `old`, `new`),
  `post_root`, `counts`, `laws`.
- Q-S7-4 (a). `apply-txn` full re-derive and faults. `apply-txn` parses the
  document with a total integer-only JSON reader in `src/db/txn.c`, checks
  `schema` and `checker_hash == CHECKER_HASH`, refuses 0-repoint documents,
  model-free re-checks `defs` against the `export_text` context, runs atomic
  `store_rewrite` with document `targets`, `base_root` and `law_cost`, and
  verifies that derived `new_hashes`, `repoints`, `post_root` and `counts`
  equal the document claims before `COMMIT`. L2 is recorded as a claim in
  `laws`. New fault kind `"txn"` carries constraints `malformed`, `truncated`,
  `schema`, `checker hash`, `claim mismatch` and `empty transaction`; stale
  codebase root reuses `"db"` / `"stale codebase"` (so a second apply of the
  same document faults stale); law failure uses `"law"`.

### The S8 rulings

The USER accepted S7 commit `479819a` (tree `5b6d046a`) as the S8 baseline, and
ruled Q-S8-1 to Q-S8-4 on 2026-12-10 (S8 STEP 1, one dialog).

- Q-S8-1 (a). `--riscv` CLI, atomic output and `PT_NOTE` name. `langc [--kit]
  build PROG --riscv -o OUT`; refuse `--riscv` with `--wasm`, `--esm` or
  `--runtime` with typed `USAGE` faults (exit 2; `build --txn` is already
  refused). Write the ELF64 image to a sibling temporary file
  (`.graft-riscv.XXXXXX`) and rename on success so a refused build keeps any
  existing file at `OUT`. The ELF `PT_NOTE` segment uses name `GRAFT` (`namesz`
  6, padded to 8 bytes, type 1) with the `notary-lang` entry-table descriptor
  layout.
- Q-S8-2 (a). RISC-V total division/remainder and heap bounds. `IR_OP_DIV` by 0
  returns the dividend (`sltiu t1,a0,1; or t2,a0,t1; divu a0,a1,t2`, matching
  Wasm and ESM under `Q-S7-2 (a)`), and `IR_OP_MOD` by 0 returns 0. Heap loads
  and allocations keep the Wasm policy (static per-entry `heap_words` bound
  verified at emit time, no run-time bounds check; any out-of-range access in a
  mutated image faults `RV_MEM` in `build/rvtool`).
- Q-S8-3 (a). SP1 v6.3.1 public-value record and epilogue. Every entry commits
  one fixed 16-byte `[status u64, value u64]` little-endian record (status 0 =
  ok, 1 = `Refused` for a `Flag` argument >= 2, 2 = bad host hint or arity) via
  `WRITE` (fd 13), in-guest SHA-256 over the 16 bytes, 8 `COMMIT` syscalls
  (`0x10`), 8 `COMMIT_DEFERRED_PROOFS` syscalls (`0x1A`) and `HALT 0` (`0x00`).
- Q-S8-4 (a). Rewrite-core zkVM guest coverage. Add `examples/zkcore.lang`
  (listed in `examples/kit.txt`) implementing the Nat-word rewrite core
  (`hash2`, `hash4`, `topAt`, `splice`, `checkSplice`, `checkMid`, `checkOff`;
  1510 grid cases) and the refusal fixture `test/ir/zkloop.lang` (run-time
  count fold allocating checked `mulFits` evidence -> `REFUSE_LOWER`). A full
  SHA-256 / 768-vector zkVM guest is deferred until IR bitwise operations and
  indexed arrays exist.

### The S9 rulings

The USER accepted S8 commit `cba72f3` (tree `63901bec`) as the S9 baseline,
and ruled Q-S9-1 to Q-S9-4 on 2026-12-10 (S9 STEP 1, one dialog).

- Q-S9-1 (a). `--evm` CLI and output. `langc [--kit] build PROG --evm -o OUT`.
  `PROG` checks and lowers as for the other targets. `OUT` holds the fixed
  anchor creation code as lowercase hex plus one trailing newline, written via
  a sibling temporary file (`.graft-evm.XXXXXX`) and rename so a refused build
  keeps any existing file at `OUT`. Combining `--evm` with `--wasm`, `--esm`,
  `--riscv`, `--runtime` or `--txn` fails with a typed `USAGE` fault (exit 2).
  The deployer appends the 32-byte genesis root after the creation code as the
  constructor argument.
- Q-S9-2 (a). Anchor state, writer and storage slots. Slot 0 holds the current
  codebase root hash, slot 1 holds the owner address (deployer `CALLER`), slot
  2 holds the anchor count, and the name map stores the latest new hash at
  slot `keccak256(key . uint256(3))`, where `key =
  SHA-256("graft-lang/name/v1\0" || be64(|ns|) || ns || be64(|name|) || name)`
  computed off-chain. Writes are owner-only with compare-and-swap on slot 0
  (`base == slot 0`) and no per-name `old` check. Each anchor emits
  `LOG2(topic0 = keccak256("Anchored(bytes32,bytes32,uint256)"), topic1 =
  post)` with 64 bytes of data (`base || new count`).
- Q-S9-3 (a). Strict ABI and total error encoding. `anchor(bytes32,bytes32,
  bytes32[3][])` requires calldata `sel || base || post || 0x60 || n || n x
  (key, old, new)` with `1 <= n <= 64`, word at byte 68 equal to `0x60`, and
  `CALLDATASIZE == 132 + 96 * n`, returning empty (`STOP`). Views `root()`,
  `count()` and `owner()` require `CALLDATASIZE == 4`; `nameHash(bytes32)`
  requires `CALLDATASIZE == 36`. Every refusal in constructor or runtime
  reverts with 36 bytes `sel(GraftError(uint256)) || uint256(code)`: 1 unknown
  selector (or `CALLDATASIZE < 4`), 2 bad calldata (or bad constructor
  argument size), 3 non-zero callvalue, 4 caller is not owner, 5 stale root.
  Check order in `anchor`: callvalue (3), selector (1), calldata (2), owner
  (4), stale root (5).
- Q-S9-4 (a). Opcode allowlist, static jumps and execution suite. Closed
  Constantinople-level opcode allowlist (no `PUSH0`, `INVALID`, `SELFDESTRUCT`,
  `DELEGATECALL`, `CALL`, `CALLCODE`, `STATICCALL`, `CREATE`, `CREATE2`,
  `TLOAD`, `TSTORE` or `MCOPY`). Every `JUMP` and `JUMPI` directly follows a
  `PUSH2` targeting a `JUMPDEST` at an instruction boundary in the same region
  (constructor or runtime), with EIP-170 (24576 runtime) and EIP-3860 (49152
  initcode) size bounds. `build/evmtool` implements the independent verifier,
  an in-process subset interpreter (step cap, memory cap, no gas model) that
  always runs in `make check`, `calldata TXN` encoding `graft-lang/txn/v1` to
  `anchor` calldata, suite rows, bad bytecode rows and byte pins. Optional
  geth `evm` differential testing skips cleanly when `evm` is absent.

### The S10 rulings

The USER accepted S9 commit `617497b` (tree `0a48c7f9`) as the S10 baseline,
and ruled Q-S10-1 to Q-S10-4 on 2026-12-10 (S10 STEP 1, one dialog).

- Q-S10-1 (a). `langc fmt` basis, CLI form and comment policy. `langc [--kit]
  fmt [--check] PROG` implements an AST canonical printer (`src/fmt.{h,c}`,
  `notary-lang` precedent): iterative left-spine printing with minimal
  parentheses (precedence levels L0 to L5), merged binder and field runs,
  stripping `--` comments, working on unchecked source, and verifying the AST
  round-trip (`FMT_INTERNAL` on mismatch). Default writes canonical text to
  stdout; `--check` exits 0 when byte-equal or 1 with `FMT_DIFF` without
  modifying disk; no `-i` flag. M1 embedding keeps `export_def_canonical` and
  `code_value_norm_hash`; the gate checks `add` database hash invariance.
- Q-S10-2 (a). `langc check --json` schema, counts, locations and
  `CHECKER_FILES` stability. `langc [--kit] check --json PROG`
  (`src/check_json.{h,c}`, `docs/CHECK-JSON.md`) emits one `graft-check-v1`
  JSON line (`schema`, `ok`, `counts:{parsed,typed,laws}`,
  `diagnostics:[{code,def,line,col,message,hint}]`) to stdout and keeps standard
  stderr diagnostics (exit 0 ok, 1 refusal, 2 IO with JSON or `USAGE` without
  JSON). Law counts (`Path`/`PathP`/`Trunc1` codomain after Pi binders) and
  `line`/`col` recovery (lex/parse `source:line:col:` prefix, or `Decl`
  lookup via `diag.def` in `DeclList`, else 0) stay in `src/check_json.c` so
  `src/front/*` and `CHECKER_HASH` remain untouched. A strictly sorted 56-row
  static hint table plus fallback covers every emitted diagnostic code.
- Q-S10-3 (a). `langc mcp` CLI, framing, DB access and tool roster. `langc
  [--kit] [--db DB] mcp` (`src/jsonin.{h,c}`, `src/mcp.{h,c}`) runs a
  read-only stdio newline-delimited JSON-RPC 2.0 server (`SIGPIPE` ignored;
  default DB `graft.db`, opened `DB_OPEN_READ` per call, zero disk writes,
  zero network or model calls). Strict integer-only RFC 8259 parser with caps
  (1 MiB line/source, depth 32, 64 MiB per-request arena, 16 MiB query output
  cap), MCP protocol versions `2025-11-25`, `2025-06-18`, `2025-03-26` and
  `2024-11-05`, methods `initialize`, `notifications/initialized`, `ping`,
  `tools/list` and `tools/call`, exposing 7 read-only tools (`check`, `fmt`,
  `query` with optional `arg` for `history`, `callers`, `dependents`, `type`,
  `find_by_signature`).
- Q-S10-4 (a). S10 test harnesses and R1 static scan scope. Add separate
  `build/fmttool` (`test/fmttool.c`) and `build/mcptool` (`test/mcptool.c`)
  binaries alongside `test/gate.sh` rows for `fmt`, `check --json`, hint-table
  completeness and `mcp` (including DB SHA-256 read-only invariance), and
  extend R1 static scans to `src/fmt.c`, `src/check_json.c`, `src/jsonin.c`
  and `src/mcp.c`.

### The S11 rulings

The USER accepted S10 commit `8345e39` (tree `6e4d5b08`) as the S11 baseline,
and ruled Q-S11-1 to Q-S11-4 on 2026-12-10 (S11 STEP 1, one dialog).

- Q-S11-1 (a). `SKILL.md` graded examples and verification harness. Write 5
  graded guest-mode examples `examples/skill/g1.lang` to `g5.lang`
  (progressing from basic guest definitions through cubical `Path` laws,
  `apply`/`hcomp` boundary checks, `rewrite` plus SQLite `query` workflow, to
  multi-target verification), included verbatim in `SKILL.md`. Add C99
  `test/skilltool.c` (`build/skilltool`) verifying YAML front matter (`name`
  and `description`), required sections, absence of U+2013/U+2014 dashes, and
  byte-for-byte equality of every program block with its file. Gate each
  `examples/skill/gN.lang` through `langc check` and `langc fmt --check`,
  replay every `$ build/langc ...` command block in `SKILL.md`, and verify the
  four G5 build targets (`--wasm`, `--esm`, `--riscv`, `--evm`).
- Q-S11-2 (a). Token counter tool and `docs/TOKENS.md` reproduction. Add C99
  `test/tokcount.c` (`build/tokcount`) counting exact bytes, lexical tokens
  (maximal runs of `[A-Za-z0-9_]` or single non-whitespace bytes),
  `ceil(bytes / 4)`, and half-up percent ratios against Python and Rust,
  explicitly labeled as offline estimates and not counts from a model
  tokenizer. `test/gate.sh` recomputes `build/tokcount examples/skill
  test/baseline` and compares byte for byte against the `<!-- tokcount:begin
  -->` to `<!-- tokcount:end -->` block in `docs/TOKENS.md`.
- Q-S11-3 (a). Static Python and Rust baselines. Commit `test/baseline/g1.py`
  to `g5.py` and `test/baseline/g1.rs` to `g5.rs` as static comparison
  baselines checked offline without calling `python3` or `rustc` in
  `test/gate.sh`.
- Q-S11-4 (a). Token comparison task set. Use the five `SKILL.md` guest
  programs (`examples/skill/g1.lang` to `g5.lang`) verbatim as the comparison
  tasks for `docs/TOKENS.md`.

### The S12 rulings

The USER accepted S11 commit `4e0fb59` (tree `8b242cb2`) as the S12 baseline,
and ruled Q-S12-1 to Q-S12-4 on 2026-12-10 (S12 STEP 1, one dialog).

- Q-S12-1 (a). `langc serve` CLI, transport and x402 v2 wire format. `langc
  [--kit] [--db PATH] serve (--stdio | --port N) --config FILE [--log FILE]`.
  Flags appear in any order with no repeats and no extra arguments; `N` is `1`
  to `65535` with no leading zero; usage errors exit `2` with empty stdout.
  `--stdio` reads one HTTP/1.1 or HTTP/1.0 request on stdin, writes one
  response, exits `0`, opens no socket, and never calls a facilitator (paid
  routes never pay and always fail closed with `402`). `--port` binds
  `127.0.0.1` only, one connection at a time, `Connection: close`, `SIGPIPE`
  ignored. `--log` appends one JSONL line per request
  `{"route":..,"status":..,"settled":..}`. Unpaid or invalid payments return
  `HTTP/1.1 402 Payment Required` with `PAYMENT-REQUIRED` = strict RFC 4648
  base64 of the identical JSON body (`x402Version` 2, `error`, `resource`,
  `accepts` scheme `"exact"`, `maxTimeoutSeconds` 60, integer atomic USDC
  prices). Client `PAYMENT-SIGNATURE` passes local base64, JSON, version,
  `accepted` equality and `payload` checks; loopback plain-HTTP
  `facilitatorUrl` runs `/verify` -> backend -> `/settle` through the `NetOps`
  seam of `src/model/http.c`, returning `PAYMENT-RESPONSE` = base64 of the
  `/settle` body. x402 v1 `X-PAYMENT` is refused with `402`.
- Q-S12-2 (a). Route roster and backends. Three paid `POST` routes:
  `/v1/verify-txn` (20000 = $0.02 USDC; raw `graft-lang/txn/v1` up to 4 MiB,
  optional `?kit`, dry-run via `TxnApplyRequest.dry_run` ->
  `StoreRewriteOpts.dry_run` rolling back without mutating `--db`; default:
  without `--db`, answers `503` before any `402` or payment),
  `/v1/check-laws` (10000 = $0.01 USDC; `check_json_run` returning
  `graft-check-v1` for ok and refused), and `/v1/replay-apply` (50000 = $0.05
  USDC; builds SP1 RV64IM ELF64 via `riscv_write` into a C99 `tmpfile()`,
  re-executes up to 256 calls in `src/rvexec.{c,h}` moved from `test/rvtool.c`,
  returns `elfSha256`, `words`, `entries` and `results`; documented as a
  deterministic re-execution check, not a cryptographic proof; note: the
  Q-S12-2 question text said RV32IM in error, while the SP1 target is RV64IM
  ELF64). Four free `GET` routes serving build-time-embedded repository bytes:
  `/llms.txt`, `/openapi.yaml`, `/.well-known/ai-donate.json`, `/server.json`.
- Q-S12-3 (a). Discovery and funding file set, placeholders and version. Ship
  `server.json` (MCP `2025-12-11` schema, `io.github.MavenRain/graft-lang`),
  `docs/openapi.yaml` (OpenAPI `3.1.0` JSON form), `docs/SERVE.md`,
  `docs/serve.example.json`, `llms.txt`, `.well-known/ai-donate.json`, and
  `funding.json` (v1.1.1; real GitHub Sponsors link plus inactive x402
  placeholder channel). Keep `.github/FUNDING.yml` absent (account-wide
  `MavenRain/.github` covers it). Use Base Sepolia test placeholders
  (`eip155:84532`, `0x036CbD53842c5426634e7929541eC2318f3dCF7e`,
  `0x000000000000000000000000000000000000dEaD`, `"Example Entity (placeholder,
  not a real recipient)"`, `https://example.invalid/contact`). Version
  `"0.12.0"` everywhere; bump MCP `serverInfo.version` from `"s10"` to
  `"0.12.0"`.
- Q-S12-4 (a). S12 harnesses and gate rows. Add independent C99
  `build/servetool` (`test/servetool.c`: AF_UNIX `socketpair` transport, 402
  offers, paid flow with a fake facilitator injected via `NetOps`, malformed
  request/config refusals, limits, `--log`) and `build/disctool`
  (`test/disctool.c`: version/route/price agreement across manifests and
  `docs/serve.example.json`, `llms.txt` link resolution, `.github/FUNDING.yml`
  absence, served-byte equality via `serve_stdio`). Add `--stdio` fixture rows
  under `test/serve/` and an S12 R1 static scan block in `test/gate.sh`; keep
  `CHECKER_FILES` and `CHECKER_HASH` untouched.

### The S13 rulings

The USER accepted S12 commit `1f6ac98` (tree `68e0e4c9`) as the S13 baseline
and ruled Q-S13-1 to Q-S13-3 on 2026-12-10 (S13 STEP 1, one dialog).

- Q-S13-1 (a). Domain cell reading in section 4. Restate the section 4 domain
  cell reading as built (ruled by `Q-S4-2 (a)`, `Q-S6-2 (a)`, `Q-S6-3 (a)`)
  and record higher cubes for multi-site coherent rewrites as a deferred
  post-v1 item in section 4 and `docs/STATUS.md` Known limits. The plan
  closes in S13.
- Q-S13-2 (a). R1 static scan completeness and fail-open fix. Add an S13 R1
  static scan block in `test/gate.sh` over all 35 previously unscanned
  shipped `src/` files (`src/main.c`, `src/base/sha256.c`,
  `src/front/lower.{c,h}`, the front end, and all remaining `src/` headers)
  using explicit paths (no glob) with a gate-side exact-text allowance for
  the pinned comment at `src/front/eval.c:1614`, so all 75 shipped `src/`
  files are scanned. Change the S10, S11 and S12 `if rg` scan blocks to
  require exit status 1. No `CHECKER_FILES` member is edited;
  `CHECKER_HASH` stays unchanged.
- Q-S13-3 (a). Host-side harness scan exclusions. Leave the 11 pre-S11 test
  tools, `gen/embed.c` and `probe/sqlite-probe.c` unscanned (no code edit).
  `docs/VALIDATION.md` states that these 13 host-side harness files are
  outside the R1 scans and names the `test/rvchecktool.c:739`
  `getenv("GRAFT_RV_TEST_DIR")` call.

## 2. The reading of R1 on the tcc-wasm kit (ruled)

Ruled in S2 (Q-S2-1 (a), Q-S2-2 (a) and Q-S2-5 (a), section 1). The `tcc-wasm` seed
kit traps today on ten paths
(T-1 to T-10). S2 removes all ten paths so that no Wasm trap opcode remains.
An opcode scan of the Wasm code section gates each built module.

| # | Kit trap path | Source site | Removal |
|---|---|---|---|
| T-1 | Overflow in `natAdd` and `natMul` (`2^64 - 1`) | `src/front/eval.c`, `src/front/lower.c`, `src/wasm.c` | `Nat` has a bound in its type; the checker proves that each sum and product stays in the 64-bit word, or it refuses (Q-S2-1 (a)). |
| T-2 | Lazy trap flags on values, heap blocks and proofs | `src/ir.h`, `src/front/lower.c`, `test/ir/proof-trap.lang` | Delete the trap flag lane once no operation can set a trap flag. |
| T-3 | Entry strict trap `IR_STMT_TRAP` (`unreachable`, `0x00`) | `src/ir.h`, `src/front/lower.c`, `src/wasm.c` | Delete `IR_STMT_TRAP` and all `unreachable` emission. |
| T-4 | Heap OOM in `part_alloc` (`memory.grow`, `0x40`, then `unreachable`) | `src/wasm.c` (`WASM_MAX_PAGES = 16384`) | Prove a static heap bound in the checker; allocate a fixed memory size and drop `memory.grow`. |
| T-5 | Entry `Flag` argument decode (`flag_guard` -> `unreachable`) | `src/wasm.c` (`i64.gt_u 1`) | Use a total ABI decode (canonical mask or typed sum) with no `unreachable`. Ruled by `Q-S2-1 (a)` (total decode returning `Refused`, O12). Source comments citing `Q-S2-9 (b)` and `Q-S2-11` (`src/front/check.c:4436`, `src/wasm.c:11`, `src/wasm.c:276`, `test/gate.sh:431`) are upstream S2 ids carried over verbatim by the `Q-S2-6 (a)` port from `notary-lang` (`1bcab14`). |
| T-6 | `IR_STMT_SWITCH` / `br_table` (`0x0E`) out-of-range `unreachable` | `src/wasm.c` | Tags are exhaustive by typing; route the default label to a valid arm and drop `unreachable`. |
| T-7 | Trailing filler `unreachable` in `part_entry` | `src/wasm.c` | Emit structured total returns on every path; drop the filler `unreachable`. |
| T-8 | Guarded `i64.div_u` (`0x80`) in `IR_OP_MUL_CARRY` | `src/wasm.c` | Drop `IR_OP_MUL_CARRY`; keep guarded `i64.div_u` (`0x80`) and `i64.rem_u` (`0x82`) behind `divisor()` (mapping 0 to 1) for `mulFits`, `natDiv` and `natMod`, and check every emitted `div_u` or `rem_u` with `build/notraptool` (Q-S2-5 (a)). |
| T-9 | Call stack depth and memory load/store bounds | `src/wasm.c` (`WASM_DEPTH_MAX = 2000`; no `call_indirect`) | Keep direct leaf calls only; prove every offset inside the static heap size. |
| T-10 | Evaluator `trap` result (`CORE_TRAP`, `VAL_TRAP`, `EVAL_OVERFLOW`) | `src/front/core.h`, `src/front/eval.c`, `src/front/check.c` | Delete `VAL_TRAP` and `CORE_TRAP`; every checked term reduces to a value. Structural recursion with a static step bound makes each limit a compiler diagnostic (Q-S2-2 (a)). |

R1 also applies to each new target and each new base operation (ruled; the
slice that added the target or the operation ruled its row: E-1 `Q-S7-1`/`Q-S7-2`, E-2 `Q-S7-3`/`Q-S7-4`, E-3 `Q-S3-2`, E-4 `Q-S5-1`, E-5 `Q-S4-1`, E-6 `Q-S8-2`/`Q-S8-3`, E-7 `Q-S9-1` to `Q-S9-4`, E-8 `Q-S1-5`/`Q-S2-2`):

| # | Runtime error class | Removal (ruled) |
|---|---|---|
| E-1 | A thrown exception in the JS ES module | Emit `BigInt` words with no `throw` and no unguarded `JSON.parse`. A scan for `throw` is a gate row. |
| E-2 | A malformed or partial JSON transaction | Validate the document with a total parser; apply in one database transaction or roll back with a typed fault. |
| E-3 | Database I/O failure (disk full, lock, corrupt file) | Each database call returns a typed sum (`Ok`, `Busy`, `Full`, `Corrupt`). The checker refuses a match that omits an arm. |
| E-4 | Model absence, transport failure or invalid apply output | Under M1, `embed` reads stored vectors and makes no run-time model call. Under M2 and M7, transport errors are values and a bad candidate falls back to the deterministic splice filler. |
| E-5 | Floating-point NaN, infinity or target rounding drift in `Vec` and `sim` | Under M3, `Vec` uses 768 signed 16-bit fixed-point integers and `sim` uses exact 64-bit integer dot product. No target uses floating point. |
| E-6 | A trap in the RISC-V zkVM guest | Lower from the same no-trap IR with no trapping div/rem and only the pinned zkVM I/O `ecall` syscalls. |
| E-7 | Out-of-gas or invalid-opcode trap in EVM bytecode | Fixed-size anchor storage slots (root, owner, count, `keccak256(key . 3)`), 1..64 repoint cap, closed Constantinople opcode allowlist with static `PUSH2` jumps and total `GraftError(uint256)` ABI revert data (`Q-S9-1` to `Q-S9-4` all (a)). |
| E-8 | Out of memory or divergence | Structural recursion only; static bounds on `top_k` (Q-S1-5), model disk sizes (at most 3 GB each) and host memory buffers. |

## 3. The codebase database (R5, ruled)

The engine is ruled (Q-S1-6 (a)). The hash and the schema are ruled
(Q-S3-1 (a) and Q-S3-2 (a), section 1): SHA-256 with a domain tag, and the
schema of `probe/sqlite-probe.c`. The codebase is one SQLite
file (`graft.db`), built from the SQLite amalgamation (`3.54.1`) with TinyCC
and `-DSQLITE_DISABLE_INTRINSIC` (precedent: `notary-lang` and
`trustee-lang` `docs/PLAN.md` section 3). Every open checks
`PRAGMA user_version = 1`, enables `PRAGMA foreign_keys = ON` and sets a
`1000 ms` busy timeout (`Busy` fault).

| Table | Rows |
|---|---|
| `defs` | `hash` (key), `kind` (`term`, `type`, `test`, `contract`, `proof`, `equiv`), canonical syntax tree, resolved type hash |
| `refs` | `from_hash`, `to_hash`: one row for each reference |
| `names` | `namespace`, `name`, `hash`: mutable mapping of names to hashes |
| `checks` | `hash`, `checker_hash`, `kind` (`typed`, `test`, `contract`, `law`), verdict, cost |
| `vectors` | `def_hash`, `model_hash`, `vec` (1536-byte blob: 768 signed 16-bit fixed-point components; M1 and M3) |
| `txlog` | one row for each commit: repointed names, new hashes, codebase root hash, counts |

- Storing `checker_hash` in `checks` keeps cached check verdicts valid until
  the checker itself changes (`notary-lang` and `trustee-lang` precedent).
- The hash input is the binary canonical checked Core tree emitted by
  `tree_encode` (`src/db/tree.c`) with domain tag `graft-lang/def/v1` (each
  program reference replaced by its 32-byte target hash and `type_hash`
  appended for terms); `langc fmt` normal form (S10) is the M1 embedding
  input.
- `langc [--kit] add DB FILE` parses, checks, stores vectors (M1, S5) and
  inserts in one transaction (`BEGIN IMMEDIATE` to `COMMIT`). On failure it
  runs `ROLLBACK` and emits one concise JSON fault naming the hash, name and
  constraint.
- `langc [--kit] rename DB NS OLD NEW` updates 1 `names` row and inserts 1
  `txlog` row without changing definition hashes.
- Same type: simply-typed transitive dependents get new rows with new hashes
  and stored types (carrying forward only `kind = 'typed'` checks); dependent,
  cubical, indexed, evidence or universe-bearing updates re-check cleanly;
  only affected tests, contracts and proofs run again.
- New type: the commit refuses until the same transaction updates and checks
  each affected dependent.
- `langc [--kit] export DB DIR` writes one text view per namespace
  (`DIR/<namespace>.lang`). `langc add` reads the exported view back to the
  exact same hashes (a gate row).
- Agent queries (`langc [--kit] query DB KIND [ARG]`): `name`, `hash`, `refs`,
  `callers`, `dependents`, `type`, `find-by-signature`, `history` (one JSON
  object per line).

## 4. The type formers (R2, ruled)

Ruled in S2 (Q-S2-3 (a) and Q-S2-4 (a), section 1). The cell monad and
cocell reading of `notary-lang` and `trustee-lang` `docs/PLAN.md` section 4
carries over without change, and `Path` replaces `Eq`:

- Cell monads follow the `restrict-lang` reading (row CM): a `family` with a
  type parameter where the parameter is the one field of one generator, and
  each other field is closed base data, the family at its own parameters, or
  a path in it; anything else refuses with `REFUSE_CELL`.
- Duals are the cofree forms (cocells) with guarded observation.
- Cubical type theory provides the locally cartesian closed structure (`Pi`,
  `Sigma`, interval `I`, face formulas `F`, `Partial`, `Path`, `PathP`,
  `hcomp`, `hfill`, `transp`, `Glue`), and finitary signatures have finitely
  many generators of finite arity.
- S2 ports the Cubical TT kernel (`notary-lang` S2 / `rampart-lang`
  precedent) to the `tcc-wasm` kit.
- `Path` replaces the kit `Eq` (Q-S2-3 (a)). `refl`, `symm`, `trans`,
  `transport` and `cong` stay as definitions over `Path`.
- `List` and `Nat` come from R2 (cell monads), not from the R3 base
  signature.
- Domain cell reading (ruled in S4, S6 and S13, `Q-S4-2 (a)`, `Q-S6-2 (a)`,
  `Q-S6-3 (a)`, `Q-S13-1 (a)`): `Code` is a HIT cell with the registered
  refactoring equivalence `codeAssoc` and the set squash `codeSquash` (M1,
  L5); user equivalences are `Path Code`, `Equiv` or `ua`/`Glue` terms stored
  as `kind = 'equiv'`; a sequence of rewrites is a `compPath` composite
  checked through the `txlog` chain. Higher cubes for multi-site coherent
  rewrites are deferred post-v1 (`Q-S13-1 (a)`).

## 5. The models (R4)

Selection by the assistant (the USER said "Choose"). S1 read the four
Hugging Face model cards on 2026-12-08 (Q-S1-10 (a)).

| Role | Model | Ollama tag | On disk (`ollama list`, 2026-12-08) |
|---|---|---|---|
| embed | CodeRankEmbed (nomic-ai, 137M parameters, 768 dimensions) | `hf.co/brandtcormorant/CodeRankEmbed-Q8_0-GGUF:Q8_0` | 146 MB |
| apply | FastApply-1.5B-v1.0 (Kortix, qwen2 architecture) | `hf.co/Kortix/FastApply-1.5B-v1.0_GGUF:Q8_0` | 1.6 GB |

- Both files are below 3,000,000,000 bytes (decimal 3 GB, `notary-lang`
  precedent).
- CodeRankEmbed is a code retrieval model, is installed locally, and is
  already used by `ark.py` and `lean-ark-tcc` (a C/TinyCC port).
- FastApply-1.5B-v1.0 is the USER recommendation.
- Licenses (model card metadata, read on 2026-12-08):
  `nomic-ai/CodeRankEmbed` and `brandtcormorant/CodeRankEmbed-Q8_0-GGUF`
  give `mit`. `Kortix/FastApply-1.5B-v1.0` and
  `Kortix/FastApply-1.5B-v1.0_GGUF` give `apache-2.0`.
- Embed prompt (card of `nomic-ai/CodeRankEmbed`): a query must start with
  the task prefix `Represent this query for searching relevant code`, then
  a colon and the query text. The card gives no prefix for a code document.
  The local Ollama template is `{{ .Prompt }}`, thus the caller adds the
  prefix.
- Embed facts: the GGUF file is a llama.cpp conversion of
  `nomic-ai/CodeRankEmbed`. The encoder starts from
  `Snowflake/snowflake-arctic-embed-m-long`. The card gives a context of
  8192 tokens. `ollama show` gives a context of 2048 tokens and 768
  dimensions for the local file. S5 uses the local values.
- Apply prompt (card of `Kortix/FastApply-1.5B-v1.0_GGUF`, ChatML). The
  system text is "You are a coding assistant that helps merge code updates,
  ensuring every modification is fully integrated." The user text has the
  merge instruction, then `<code>{original_code}</code>`, then
  `<update>{update_snippet}</update>`, then "Provide the complete updated
  code." The model puts the full updated file between `<updated-code>` and
  `</updated-code>`. The base model is
  `unsloth/Qwen2.5-Coder-1.5B-Instruct-bnb-4bit`.
- Limit of this check: the fetch tool gave the card text through a summary
  model, not as raw bytes. Q-S5-1 (a) (ruled 2026-12-09) closes this limit:
  the templates are pinned files in `models/`, their bytes go into
  `model_hash`, embed input has a cap of 2048 tokens, and the gate uses
  only fault-injected shims (a live Ollama smoke test is manual).
- Measured limits of FastApply-1.5B-v1.0 (`project-fastapply-diagnosis`, 47
  calls): 3 calls were byte-exact, and an insert before an existing
  declaration failed 21 of 21. Reading M2 makes these limits safe.

## 6. Readings M1 to M7 (ruled)

The USER confirmed each reading below on 2026-12-08 (Q-S1-3 (a)).

- M1: `embed` is a stored function. The transaction that adds a
  definition also stores its vector under `(definition hash, model hash)`.
  A program reads the stored vector. No model call occurs at run time, so
  `embed` is total. Path preservation (L1) holds by construction: `Code` is
  a quotient cell monad with path constructors for registered refactoring
  equivalences, and the vector comes from the canonical representative of
  the class (the `langc fmt` normal form).
- M2: `apply` is `hcomp` with a checked filler. The model output is
  only a candidate. `langc` checks the two boundary equations: on `phi` the
  result equals the snippet; off `phi` the result equals the original. If
  the candidate fails the check, or the model is absent, `langc` uses the
  deterministic splice filler. Thus `apply` is total and the boundary laws
  (L2) hold by construction. The model never decides a boundary.
- M3: `Vec` and `Real` have no float. `Vec` is 768 signed 16-bit
  fixed-point components (L2-normalized on the host). `sim` is the exact
  64-bit integer dot product (bound `768 * 2^30`, below `2^40`). The order
  for `top_k` is exact, and ties break by hash order. All five targets run
  this without floating point (EVM and a zkVM have no float).
- M4: `Codebase` is the codebase database (name to hash to
  definition). `rewrite` is one atomic transaction. The JSON transaction
  target (`--txn`) emits that transaction as one document.
- M5: the frontier proposal (`Code -> Partial phi Code`) is an
  input supplied by the calling agent. There is no third model.
- M6: per-target split. Wasm and ES module take vectors and fill
  candidates as inputs or host imports. The RISC-V zkVM guest runs hashing,
  `top_k` over stored vectors and the boundary check, with model outputs as
  witnesses. The EVM contract anchors root hashes and name repoints on chain
  (`tcc-evm-anchor` kit precedent).
- M7: host model transport uses plain HTTP/1.1 to the local Ollama endpoint
  (`src/model/http.{c,h}`), ported from the `errand-lang` S5 U8 plain-HTTP
  framing with an in-process `NetOps` shim table (`sh_getaddrinfo`,
  `sh_socket`, `sh_connect`, `sh_getsockopt`, `sh_poll`, `sh_recv`, `sh_send`,
  `sh_close`). A transport failure is a typed `ModelFault` value: M2 falls
  back to the deterministic splice filler, and M1 refuses the transaction with
  one JSON fault line (`"kind":"model"`) and writes nothing.

## 7. The base signature (R3, ruled)

Ruled in S1 (`Q-S1-1`, `Q-S1-2`, `Q-S1-4`, `Q-S1-5`), S2 (`Q-S2-3`) and S4
(`Q-S4-1 (a)`, `Q-S4-2 (a)`). A type or operation stays only if
`design/DESIGN.md` section 2 needs it. `List` and `Nat` come from R2, not
from this table. `Name` is dropped from guest base types under `Q-S4-1 (a)`.

| Group | Names | Notes (ruled) |
|---|---|---|
| Base types | `Code`, `Codebase`, `Meaning`, `Vec`, `Real` (`TopK`, `CodeTok`, `CodeNorm` support) | `Code` and `Meaning` scope ruled in `Q-S1-1 (a)`; `Vec` is 768 x `int16` fixed point and `Real` is the exact signed `i64` score (M3, `Q-S4-1 (a)`); `vecIsSet` and `realIsSet` are total builtin set proofs (`Q-S4-2 (a)`); `Name` dropped (`Q-S4-1 (a)`) |
| Cubical types | `I`, `Path`, `PathP` (plus face terms and systems) | Interval `I` (`i0`, `i1`), paths and dependent paths (`Q-S2-3 (a)`). Faces are `I` terms built with `~`, `/\`, `\/` (`phi` AST-address carrier `Addr` / `addrAt` ruled in `Q-S1-2 (a)`), and partial elements are systems `[k -> t]` inside `hcomp` and `Glue` |
| Semantics and retrieval | `mu`, `embed`, `sim`, `top_k`, `range`, `retrieve` | `mu` and `embed` fold `Code` via `codeNorm` (`codeAssoc` case `refl`, `Q-S4-2 (a)`), deterministic SHA-256 M1 stub in S4 / stored CodeRankEmbed in S5, exact integer `sim` (bound `768 * 2^30`, no float, M3), `top_k : (k : Size) -> (Code -> Real) -> FreeMon Code -> TopK k` with hash tie-break (`Q-S1-5 (a)`, M3), `range : Codebase -> FreeMon Code` (`Q-S4-1 (a)`) |
| Cubical composition | `hcomp`, `transp`, `Glue` (S2); `apply`, `applyFill`, `compPath`, `compPathAssoc` (S4) | S2 provides `hcomp`, `transp`, `Glue` (`glue`, `unglue`), internal `hfill`, `symm`, `trans`, `transport`; S4 adds `apply` (checked candidate + deterministic splice fallback, boundary observers `codeOn`/`codeOff`, M2), `applyFill` (`hcomp` filler) and `compPath`/`compPathAssoc` |
| Transaction | `rewrite` | Pure model-free rewrite step in S4; atomic codebase transaction with models in S5/S6 (M4, M5) |

Laws (ruled in S6, `Q-S6-1` to `Q-S6-3` all (a); discharged by `examples/laws-s6.lang` and `checks.kind = 'law'` rows):

- L1: path preservation of `embed` (equivalent `Code` terms share one stored
  vector via the canonical normal form).
- L2: the two boundary equations of `apply` (equals the snippet on `phi`,
  equals the original off `phi`).
- L3: `mu . rewrite = rewrite_Meaning . mu` (type-class morphism law).
- L4: a sequence of rewrites is `compPath`.
- L5: a registered refactoring equivalence is a path (evidence ruled in
  Q-S1-4).

## 8. Targets (T1 and T2)

The seed kit accepted `langc build PROG -o OUT [--runtime]` for Wasm only.
Slice S7 implements the three T1 run targets (`Q-S7-1` to `Q-S7-4` all (a));
slice S8 implements the T2 RISC-V zkVM ELF proof form (`Q-S8-1` to `Q-S8-4` all
(a)); slice S9 implements the T2 EVM anchor bytecode proof form (`Q-S9-1` to
`Q-S9-4` all (a)), completing milestone M2. Not selected: Native C99 unit,
Lean 4 export.

| Group | Target | CLI flag | Form (T1, T2 and M6) | Gate row |
|---|---|---|---|---|
| T1 | Wasm module | `build --wasm -o OUT` | Kit Wasm writer with no trap opcodes (default when flag omitted); `embed` and `apply` are inputs or host imports | `wasm-validate` + `notraptool` scan; 4-way differential grid, 0 mismatches |
| T1 | JS ES module | `build --esm -o OUT` | Port of `notary-lang` S5 emitter with `BigInt` words, matching `Flag` ABI, guarded `div`/`mod` and heap bounds, and zero `throw` | `esmtool` + `rg` no-`throw` scan; 13 bad rows; Node matches Wasm, RISC-V and eval on the grid |
| T1 | JSON transaction | `rewrite ... --txn OUT` + `apply-txn DB TXN` | Deterministic `graft-lang/txn/v1` document emitted by dry-run `rewrite`; `apply-txn` parses totally, re-derives and commits atomically or rolls back | Schema, replay, idempotence, rollback and R1 static scans |
| T2 | RISC-V zkVM ELF | `build --riscv -o OUT` | Static RV64IM ELF64 for SP1 v6.3.1 (six pinned syscalls, `GRAFT` `PT_NOTE`, 16-byte SHA-256 public-value commit epilogue, total DIV/0 = x, MOD/0 = 0, static heap); `examples/zkcore.lang` Nat-word rewrite core (hashing, `top_k`, fill boundary) + `test/ir/zkloop.lang` refusal (`Q-S1-7 (a)`, `Q-S8-1` to `Q-S8-4`) | `rvtool --check` allowlist + 4-way differential grid (3842 cases, 0 mismatches); 71 bad rows; 28 + 2 `rvchecktool` rows; 2 byte pins; R1 scan |
| T2 | EVM bytecode | `build --evm -o OUT` | Chain-agnostic Constantinople EVM creation + runtime anchor contract (`src/evm.{c,h}`, `src/base/keccak.{c,h}`): slots 0..2 (root, owner, count), name map `keccak256(key . 3)`, strict ABI (`anchor` 1..64 rows, `root`, `count`, `owner`, `nameHash`), `LOG2 Anchored`, total `GraftError(uint256)` codes 1..5, closed opcode allowlist (no `PUSH0`), static `PUSH2` jumps (`Q-S1-8 (a)`, `Q-S9-1` to `Q-S9-4`) | `evmtool verify` allowlist + 54 suite checks + 42 bad rows + 21 `txn/v1` `calldata`/`txn-run` checks + 2 byte pins + 8 CLI refusals + R1 scan + optional Constantinople geth `evm` differential (10 checks; skips cleanly if `evm` absent) |

## 9. The agent surface (A1)

Slice S10 implements the first three M3 agent CLI deliverables (`Q-S10-1` to
`Q-S10-4` all (a)); slice S11 implements `SKILL.md`, final `AGENTS.md`, final
`README.md` when-to table, and `docs/TOKENS.md` (`Q-S11-1` to `Q-S11-4` all
(a)); slice S12 implements discovery and x402 payment manifests (`Q-S12-1` to
`Q-S12-4` all (a)).

| Item | Place |
|---|---|
| One canonical form per operation, `langc fmt` | `src/fmt.{h,c}` (S10); `langc [--kit] fmt [--check] PROG`, fixed point on all 35 domain + example files, AST round-trip self-check, `add` hash invariance |
| `langc check --json` with fix hints and counts (parsed, typed, laws discharged) | `src/check_json.{h,c}`, `src/main.c`, `docs/CHECK-JSON.md` (S10); `graft-check-v1` schema with `line`/`col` and 56-code sorted hint table, `CHECKER_HASH` untouched |
| Database queries for agents (`callers`, `dependents`, `type`, `find-by-signature`, `name`, `hash`, `refs`, `history`) | `langc query` (S3), also exposed read-only in `langc mcp` (S10) |
| `SKILL.md` with 3 to 5 graded examples | `SKILL.md`, `examples/skill/g1.lang` to `g5.lang`, `test/skilltool.c` (`build/skilltool`) (S11); front matter, verbatim blocks, `check` + `fmt --check`, all `$ build/langc ...` commands replayed, 4 targets verified |
| `langc mcp`, an MCP server in C | `src/jsonin.{h,c}`, `src/mcp.{h,c}` (S10, version `0.12.0` in S12); read-only stdio NDJSON JSON-RPC 2.0, `langc [--kit] [--db DB] mcp`, 7 read-only tools |
| `AGENTS.md` and the README table of when to use the language | `AGENTS.md`, `README.md` (final M3 versions in S11, updated for `langc serve` and discovery files in S12) |
| Token-count comparison against Python and Rust | `docs/TOKENS.md`, `test/tokcount.c` (`build/tokcount`), `test/baseline/g1..g5.{py,rs}` (S11); offline lexical and `ceil(bytes / 4)` counts reproduced byte for byte in `test/gate.sh` without calling `python3` or `rustc` |
| MCP registry entry, OpenAPI description, price in the 402 response | `server.json`, `docs/openapi.yaml`, `docs/SERVE.md`, `docs/serve.example.json` (S12; version `0.12.0`, 4 free GET + 3 paid POST routes, checked by `build/disctool`) |
| Paid verification tools ($0.01 to $0.20 per call): verify a rewrite transaction, check boundary laws, replay-apply guest re-execution check | `langc serve` (`src/serve*.{c,h}`, `src/base64.{c,h}`, `src/rvexec.{c,h}`, `gen/assets.c`; S12 `Q-S12-1`, `Q-S12-2`): `/v1/verify-txn` ($0.02 dry run), `/v1/check-laws` ($0.01), `/v1/replay-apply` ($0.05 re-execution check, not a cryptographic proof); gated by `build/servetool` |
| `funding.json`, `llms.txt`, `.well-known/ai-donate.json` (account-wide `FUNDING.yml`) | repo root and `.well-known/` (S12 `Q-S12-3 (a)`; no repo `.github/FUNDING.yml` because `MavenRain/.github/FUNDING.yml` covers it) |
| AgentFund milestones, human channels | USER accounts; `funding.json` links GitHub Sponsors and placeholder x402 channel |

## 10. Slices (closed)

| Slice | Deliverable | Gate row |
|---|---|---|
| S0 | Seed from `lang-template` (`tcc-wasm`, `5265a2a`), `design/DESIGN.md`, `docs/PLAN.md`, `README.md`, `AGENTS.md`, private repo and Sponsor flag | `make check` rc 0, 0 failures, 813 differential cases |
| S1 | Q-S1-1 to Q-S1-11 rulings; `SPEC.md` and `probe/CAPABILITY.md` filled; SQLite amalgamation probe with TinyCC; domain baseline of the same shapes (Q-S1-11 (b)) | SQLite probe builds and opens `graft.db`; host probe passes; the gate counts equal the seed counts |
| S2 | Checker core (cell monads, cocells, `I`, `F`, `Partial`, `Path`, `hcomp`, `transp`, `Glue`) with R1 (`REFUSE_TRAP`, kit sites T-1 to T-10); the domain baseline gets its cubical types | Old trap tests refuse or return typed values; cubical checks pass |
| S3 | Codebase database (`graft.db`) and atomic transactions (`checker_hash`, `vectors`, hashing, names, `add`, `export`, `rename`, queries) | `export` then `add` gives the same hashes; rename is one row |
| S4 | Base signature without models (check and eval with fixed-point `Vec`/`sim` and deterministic splice filler) | Exact `sim` and `top_k` pass; boundary laws hold in eval |
| S5 | Host models: CodeRankEmbed Q8_0 (M1), FastApply-1.5B Q8_0 with checked filler and fallback (M2), Ollama HTTP shims (M7) | Fault-injected shim tests pass; bad apply output falls back cleanly |
| S6 | `rewrite` transactions and laws L1 to L5 | Law regression suite discharges L1 to L5 |
| S7 | Run targets `--wasm` (no trap), `--esm` (no `throw`) and `--txn` (JSON transaction) with a differential gate | Opcode and no-`throw` scans; differential grid, 0 mismatches |
| S8 | RISC-V zkVM ELF (`--riscv`) for hashing, `top_k` and fill boundary check | Emulator matches eval on the grid; instruction allowlist passes |
| S9 | EVM bytecode (`--evm`) anchoring root hashes and name repoints | EVM anchor test suite passes |
| S10 | `langc fmt`, `langc check --json`, `langc mcp` | `fmt` fixed point; JSON schema checks; MCP calls answer |
| S11 | `SKILL.md`, final `AGENTS.md`, final `README.md` when-to table, `docs/TOKENS.md` (comparison with Python and Rust) | Skill examples check; token table is reproducible |
| S12 | Discovery and payment (`server.json`, `docs/openapi.yaml`, price in 402 response, account-wide `FUNDING.yml` with no repo `.github/FUNDING.yml` (`Q-S12-3 (a)`), `funding.json`, `llms.txt`, `.well-known/ai-donate.json`) | 402 response carries the price; manifests validate |
| S13 | Close (`docs/STATUS.md`, `docs/VALIDATION.md`, full gate audit) | Full `make check` rc 0, 0 failures, 0 open blockers |

## 11. Questions

Each question has a recommended answer `(a)`. All 53 questions (`Q-S1-1`
to `Q-S13-3`) are ruled, and section 1 has each ruling.

- Q-S1-1. RULED 2026-12-08 (USER): (a).
  Scope of `Code`, `Meaning` and `mu` (FOR USER ATTENTION). Is
  `Code` only `graft-lang` definitions, or also foreign text (Python, Rust,
  Lean)? (a) `graft-lang` definitions only in v1, so `Meaning` is the typed
  core denotation and `mu` is the core evaluator. (b) Foreign source text
  as well, with an AST or span carrier per foreign language.
- Q-S1-2. RULED 2026-12-08 (USER): (a).
  Form of `phi`. (a) A finite set of syntax tree addresses into the
  canonical AST. (b) Byte or line text spans in the formatted source.
- Q-S1-3. RULED 2026-12-08 (USER): (a).
  Readings M1 to M7 (FOR USER ATTENTION). (a) Confirm all seven
  readings M1 to M7 in section 6. (b) Revise one or more readings.
- Q-S1-4. RULED 2026-12-08 (USER): (a).
  Refactoring equivalences (L5). Who registers a refactoring
  equivalence, and what evidence does the checker accept? (a) Built-in
  verified equivalences plus user-submitted equivalences checked by a
  cubical `Path` or `Glue` proof term. (b) A fixed built-in set only
  (alpha-equivalence and `langc fmt` normalization). (c) Unchecked
  declarations trusted by signature.
- Q-S1-5. RULED 2026-12-08 (USER): (a).
  Value of `k` for `top_k`. (a) A static bound in the type, keeping
  allocation and zkVM loops statically bounded. (b) A runtime `Nat` with a
  global hard cap.
- Q-S1-6. RULED 2026-12-08 (USER): (a).
  Database engine. (a) SQLite amalgamation `3.54.1` built by TinyCC
  with `-DSQLITE_DISABLE_INTRINSIC` (precedent: `notary-lang`,
  `trustee-lang`; Turso reads the SQLite format, while the Turso engine is
  Rust and TinyCC cannot build it). (b) Turso / libSQL as an external engine.
- Q-S1-7. RULED 2026-12-08 (USER): (a).
  The zkVM ABI for `--riscv`. (a) Carry over the `trustee-lang` and
  `notary-lang` ruling: static RV64IM ELF64 for SP1 v6.3.1 with its six
  pinned syscalls. (b) RV32IM ELF32 for RISC Zero. (c) A neutral RV32IM
  ELF32 with a two-call I/O ABI.
- Q-S1-8. RULED 2026-12-08 (USER): (a).
  EVM contract shape and chain for `--evm`. (a) Root-hash and
  name-repoint anchor contract following `tcc-evm-anchor`, chain-agnostic
  EVM bytecode. (b) Full on-chain definition storage. (c) Specific chain
  and ABI supplied by the USER.
- Q-S1-9. RULED 2026-12-08 (USER): (a).
  x402 prices, facilitator and funding files. The USER supplies the
  prices, payee address, facilitator, entity and channels. (a) Placeholder
  prices ($0.01 to $0.20 per call), a native `langc serve` built by TinyCC,
  and the account-wide `MavenRain/.github/FUNDING.yml` until the USER gives
  the values. (b) Supply exact prices, facilitator and addresses now.
- Q-S1-10. RULED 2026-12-08 (USER): (a).
  Licenses and card prompts of CodeRankEmbed Q8_0 and
  FastApply-1.5B-v1.0 Q8_0. (a) Permit fetching the two Hugging Face model
  cards in S1 to verify licenses and exact prompt templates. (b) The USER
  supplies the license and card prompt text directly. (c) Replace one or
  both models.
- Q-S1-11. RULED 2026-12-08 (USER): (b).
  What S1 does with the kit sample domain. The host has no `Path`,
  `Partial` or `hcomp` until S2. (a) S1 writes the domain plan and keeps
  the sample; S2 replaces it together with the kernel port (`notary-lang`
  and `trustee-lang` precedent). (b) S1 replaces the sample with stand-in
  types of the same shapes and the gate counts stay equal; S2 changes
  these types when `Path` and `Partial` exist.

### Questions for later slices

S1 had no question for these items. The slice in each name ruled it: S2 to
S13 ruled Q-S2-1 to Q-S13-3 (section 1). No question is open.

- Q-S2-1. RULED 2026-12-09 (USER): (a).
  (section 2, T-1). Arithmetic with no overflow trap. (a) A `Nat`
  with a bound in the type, so that the checker proves that each sum and
  each product stays in the 64-bit word. (b) Saturating 64-bit words.
  (c) Checked operations that give a sum type.
- Q-S2-2. RULED 2026-12-09 (USER): (a).
  (section 2, T-10). The evaluator limits under R1. The kit
  evaluator has a step limit (`EVAL_FUEL_STEPS`) and a depth limit
  (`EVAL_DEPTH_LIMIT`, 2000). (a) Structural recursion only, with a static
  step bound for each checked term, so that a limit is a compiler
  diagnostic and never a program result. (b) Keep the limits as a typed
  result.
- Q-S2-3. RULED 2026-12-09 (USER): (a).
  (sections 4 and 7). `Eq` against `Path`. The kit has `Eq`, `refl`,
  `symm`, `trans`, `transport` and `cong`. (a) `Path` replaces `Eq`, and
  the kit names stay as definitions over `Path`. (b) The two types stay,
  with a conversion.
- Q-S2-4. RULED 2026-12-09 (USER): (a).
  (section 4). The cell monad reading (row CM, `REFUSE_CELL`) and
  the cocell reading. (a) Carry over the `notary-lang` and `trustee-lang`
  reading without change. (b) Revise the reading.
- Q-S2-5. RULED 2026-12-09 (USER): (a).
  (section 2, T-8). Wasm `i64.div_u` and `i64.rem_u` opcodes. `notary-lang`
  keeps them guarded behind `divisor()` (mapping 0 to 1) and checks the
  guard in `build/notraptool`; the draft T-8 row said zero `0x7f` to `0x82`
  opcodes. (a) Keep the `notary-lang` form: guarded div/rem checked by
  `notraptool`, and update the T-8 row. (b) Zero div/rem opcodes: rewrite
  `mulFits`, `natDiv` and `natMod` without div/rem and refuse all four
  opcodes in `notraptool`.
- Q-S2-6. RULED 2026-12-09 (USER): (a).
  (S2 port scope). `notary-lang` S2 carries pontoon checks that `graft-lang`
  does not need (`REFUSE_SIG`, `REFUSE_STATE`, `REFUSE_HISTORY_WRITE`,
  `REFUSE_LAW`, `REFUSE_MAP`). (a) Port the `notary-lang` S2 source as is
  (its tests stay as regressions) and prune in S4 when the base signature
  replaces them. (b) Prune the pontoon checks in S2.
- Q-S3-1. RULED 2026-12-09 (USER): (a).
  (section 3). The definition hash function and its input encoding.
  (a) SHA-256 over the canonical tree bytes with a domain tag (the S1
  probe uses 32-byte keys). (b) BLAKE3. (c) Keccak-256, the native hash of
  the EVM anchor.
- Q-S3-2. RULED 2026-12-09 (USER): (a).
  (section 3). The schema detail: column types, `WITHOUT ROWID`,
  the `txlog` columns and the `vectors` key. (a) The schema of
  `probe/sqlite-probe.c` as S1 leaves it. (b) Revise the schema in S3.
- Q-S4-1. RULED 2026-12-09 (USER): (a), with `range : Codebase -> FreeMon
  Code` (section 1); prune the pontoon checks in S4.
  (section 7). The other base names. `design/DESIGN.md` gives no
  signature for `top_k` and `range`, gives the reals as the codomain of
  `sim`, and has no `Name` type. (a) `Real` is the name of the exact
  integer score type of M3. `Name` stays only if an operation of section 7
  uses it. `top_k` has the static `k` of Q-S1-5 in its type. `range` has
  the type `Codebase -> List Code`. (b) Keep the six base types as
  written.
- Q-S4-2. RULED 2026-12-09 (USER): (a).
  (section 7, law L1 on the HIT `Code`). `Code` is a HIT with `codeAssoc`
  and `codeSquash`, so `embed`, `mu` and `top_k` out of `Code` must agree
  on both ends of `codeAssoc` and target a set. (a) `Vec` and `Real` get
  total builtin set proofs (`vecIsSet`, `realIsSet`: finite data with
  decidable equality); `embed`, `mu` and `top_k` are folds over `Code`
  into those sets; the M1 stored-vector key is an assoc-normal-form hash,
  so the `codeAssoc` case is `refl`. (b) `embed`, `mu` and `top_k` take a
  store definition hash (`Hash`), not `Code`; `Code -> Hash` happens only
  in the store (`add`). (c) Builtins on `Code` that do not reduce on path
  constructors, deferring L1 to S6.
- Q-S5-1. RULED 2026-12-09 (USER): (a), as section 1 gives it.
  (section 5). Byte-exact prompt templates. S1 read the model cards
  through a summary tool. (a) S5 stores each prompt template as a file in
  the repository, and the USER confirms the text against the card. (b) The
  USER supplies the raw card files.
- Q-S6-1. RULED 2026-12-10 (USER): (a).
  (section 7, laws L1 to L5 form). Builtins (`apply`, `codeOn`, `codeOff`,
  `rewriteEntries`, `top_k`) stay stuck on open arguments. (a) Discharge L1 to
  L5 with a closed suite (`examples/laws-s6.lang`), keep existing for-all
  terms, and write `checks.kind = 'law'` rows on each `rewrite` transaction
  with no new kernel proof rule. (b) Add new kernel proof rules for open
  builtin reductions.
- Q-S6-2. RULED 2026-12-10 (USER): (a).
  (section 7, law L5 user equivalences). How to classify `defs.kind = 'equiv'`
  and handle unproved equivalences. (a) Classify by checked type shape
  (`Path Code a b`, `Equiv A B`, or `ua` / `Glue` path between types),
  round-trip through `export` then `add`, refuse unproved equivalences with
  `REFUSE_AXIOM`, and keep `codeAssoc` as the only built-in `Code`
  refactoring. (b) Require an explicit source annotation.
- Q-S6-3. RULED 2026-12-10 (USER): (a).
  (section 7, law L4 composition scope). (a) Compose refactoring steps
  (`Path Code` from `codeAssoc` or L5 equivalences) by `compPath` with
  `compPathAssoc` rows, and verify sequential `rewrite` composition through
  the `txlog` chain in the store suite. (b) Add a new rewrite trace type to
  the domain.
- Q-S6-4. RULED 2026-12-10 (USER): (a).
  (section 6, M4 and M5 `rewrite` CLI). (a) `langc [--kit] rewrite DB FILE
  --query NAME --k N` with optional apply and embed flags; `FILE` is the
  caller frontier proposal keyed by retrieved name with body span `phi`;
  `--query NAME` uses a stored vector with no network; re-read targets inside
  `BEGIN IMMEDIATE`; fault names outside top-`k` as `"kind":"definition"`,
  constraint `not retrieved`. (b) Single `--snippet`/`--phi-off`/`--phi-len`
  flags or live query embedding.
- Q-S7-1. RULED 2026-12-10 (USER): (a).
  (section 8, `--wasm` / `--esm` CLI and Flag ABI). (a) `langc build PROG
  [--wasm | --esm] -o OUT [--runtime]` (`--wasm` explicit default; refuse
  `--wasm` with `--esm` and `--runtime` with `--esm`); Flag-param entries
  return `[status, value]` BigInt arrays matching `wasm.c` `entry_pair`,
  other entries return one BigInt, and non-identifier names keep string export
  names `export { nl_eK as "NAME" }`. (b) Always return `[status, value]` for
  every ESM entry, or take `--esm OUT` without `-o`.
- Q-S7-2. RULED 2026-12-10 (USER): (a).
  (section 8, ESM total arithmetic and heap bounds). (a) DIV by 0 returns the
  dividend (`d === 0n ? x : x / d`) and MOD by 0 returns `0n`
  (`d === 0n ? 0n : x % d`), mirroring `wasm.c` `b | (b == 0)`; `nl_load`
  uses `?? 0n` and `nl_store` bound-checks against `nl_cap`; update
  `build/esmtool` guard matchers accordingly. (b) Return `0n` for both DIV and
  MOD by 0 and leave heap accesses unchecked.
- Q-S7-3. RULED 2026-12-10 (USER): (a).
  (section 8, `--txn` CLI and schema). (a) `langc [--kit] rewrite DB FILE
  --query NAME --k N ... --txn OUT` performs a dry-run `ROLLBACK` and writes
  one deterministic `graft-lang/txn/v1` JSON document with fixed key order
  `schema`, `checker_hash`, `namespace`, `base_root`, `targets`, `defs`,
  `new_hashes`, `repoints`, `post_root`, `counts`, `laws`; new verb `langc
  [--kit] apply-txn DB TXN` applies it; `build --txn` is refused with a typed
  fault. (b) Emit canonical tree blobs instead of source texts, or overload
  `build --txn`.
- Q-S7-4. RULED 2026-12-10 (USER): (a).
  (section 8, `apply-txn` verification and faults). (a) Full model-free
  re-derive (total JSON parse in `src/db/`, schema and `checker_hash` checks,
  `export_text` context re-check, atomic `store_rewrite` comparing derived
  hashes, repoints, post root and counts against document claims before
  `COMMIT`, L2 recorded as a claim, 0-repoint docs refused); new fault kind
  `"txn"` (`malformed`, `truncated`, `schema`, `checker hash`, `claim
  mismatch`, `empty transaction`), stale root reuses `"db"` / `"stale
  codebase"` (second apply faults stale), law failure uses `"law"`. (b) Trust
  document hashes without re-checking.
- Q-S8-1. RULED 2026-12-10 (USER): (a).
  (section 8, `--riscv` CLI, atomic output and `PT_NOTE` name). (a) `langc
  [--kit] build PROG --riscv -o OUT`, refusing `--riscv` with `--wasm`, `--esm`
  or `--runtime` (`USAGE`, exit 2; `build --txn` already refused), writing to a
  sibling temporary file and renaming so a refused build keeps the old `OUT`,
  with `PT_NOTE` name `GRAFT` (`namesz` 6) and the `notary-lang` entry-table
  layout. (b) Take `--riscv OUT` without `-o` or keep note name `NOTARY`.
- Q-S8-2. RULED 2026-12-10 (USER): (a).
  (section 8, RISC-V total division/remainder and heap bounds). (a) `DIV` by 0
  returns the dividend (matching Wasm and ESM under `Q-S7-2 (a)`), `MOD` by 0
  returns 0, and heap loads/allocations keep the Wasm static-bound policy (no
  run-time bounds check; out-of-range faults `RV_MEM` in `build/rvtool`). (b)
  Mask `DIV` by 0 to 0 or emit per-load run-time bounds checks.
- Q-S8-3. RULED 2026-12-10 (USER): (a).
  (section 8, SP1 v6.3.1 public-value commitment record). (a) Fixed 16-byte
  `[status u64, value u64]` record for every entry (0 ok, 1 `Refused` for `Flag`
  >= 2, 2 bad hint), committed via `WRITE` fd 13, in-guest SHA-256, 8 `COMMIT`,
  8 `COMMIT_DEFERRED_PROOFS` and `HALT 0`. (b) Commit 8 bytes for Nat-only
  entries.
- Q-S8-4. RULED 2026-12-10 (USER): (a).
  (section 8, rewrite-core zkVM guest coverage). (a) Add `examples/zkcore.lang`
  (Nat-word core: `hash2`, `hash4`, `topAt`, `splice`, `checkSplice`,
  `checkMid`, `checkOff`, 1510 grid cases) listed in `examples/kit.txt` plus
  refusal `test/ir/zkloop.lang`; defer a real SHA-256 / 768-vector guest until
  IR bitwise ops and indexed arrays exist. (b) Extend the IR with bitwise ops
  and arrays in S8.
- Q-S9-1. RULED 2026-12-10 (USER): (a).
  (section 8, `--evm` CLI and output). (a) `langc [--kit] build PROG --evm -o
  OUT`: `PROG` checks and lowers as for other targets; `OUT` receives the fixed
  anchor creation code as lowercase hex plus newline via sibling temp file and
  rename (old `OUT` kept on refusal); refuse combining `--evm` with `--wasm`,
  `--esm`, `--riscv`, `--runtime` or `--txn` (`USAGE`, exit 2); deployer
  appends the 32-byte genesis root constructor argument. (b) Also support
  `--evm --runtime`, or add a separate DB-reading `anchor-evm` verb.
- Q-S9-2. RULED 2026-12-10 (USER): (a).
  (section 8, anchor state, writer and slots). (a) Owner-only writes (deployer
  `CALLER` in slot 1), slot 0 current root, slot 2 anchor count, root CAS
  (`base == slot 0`), name map `keccak256(key . uint256(3))` with off-chain
  `key = SHA-256("graft-lang/name/v1\0" || be64(|ns|) || ns || be64(|name|) ||
  name)`, no per-name `old` check, `LOG2 Anchored(bytes32,bytes32,uint256)`
  with `topic1 = post` and `data = base || count`. (b) Permissionless CAS, or
  root-only storage without a name map.
- Q-S9-3. RULED 2026-12-10 (USER): (a).
  (section 8, strict ABI and total error encoding). (a) Strict ABI
  `anchor(bytes32,bytes32,bytes32[3][])` (`1 <= n <= 64`, offset `0x60`, exact
  calldata size `132 + 96 * n`, `STOP`) plus views `root()`, `count()`,
  `owner()` (size 4) and `nameHash(bytes32)` (size 36); every refusal reverts
  with 36 bytes `sel(GraftError(uint256)) || uint256(code)` for codes 1..5
  (1 selector, 2 calldata/ctor arg, 3 callvalue, 4 owner, 5 stale root).
  (b) Empty `REVERT`, or non-reverting status words.
- Q-S9-4. RULED 2026-12-10 (USER): (a).
  (section 8, opcode allowlist, static jumps and execution suite). (a) Closed
  Constantinople opcode allowlist (no `PUSH0`), static `PUSH2` jumps to
  instruction-boundary `JUMPDEST`s, EIP-170/3860 size checks, `build/evmtool`
  in-process verifier + subset interpreter + `calldata TXN` always running in
  `make check`, and optional geth `evm` differential skipping cleanly when
  absent. (b) Shanghai `PUSH0` baseline, or external geth `evm` only.
- Q-S10-1. RULED 2026-12-10 (USER): (a).
  (section 9, `langc fmt` basis, CLI form and comment policy). (a) AST
  canonical printer (`src/fmt.{h,c}`, `notary-lang` precedent): `langc [--kit]
  fmt [--check] PROG` (stdout default, `--check` exits 0/1 `FMT_DIFF` without
  modifying disk, no `-i`), iterative left-spine printing with minimal parens
  and merged binders, strips `--` comments, works on unchecked source, verifies
  AST round-trip (`FMT_INTERNAL`), M1 embed keeps `export_def_canonical` and
  gate verifies `add` hash invariance. (b) Preserve top-level comments with
  100-col wrap (`bylaw-lang` precedent). (c) Checked-Core printer aligned with
  `export_text` plus `-i`.
- Q-S10-2. RULED 2026-12-10 (USER): (a).
  (section 9, `langc check --json` schema, counts, locations and
  `CHECKER_HASH`). (a) Schema `graft-check-v1`: `langc [--kit] check --json
  PROG` emits `{schema, ok, counts:{parsed,typed,laws},
  diagnostics:[{code,def,line,col,message,hint}]}` to stdout and keeps standard
  stderr diagnostics (exit 0 ok, 1 refusal, 2 IO with JSON or `USAGE` without
  JSON); compute `laws` (`Path`/`PathP`/`Trunc1` codomain after Pi) and recover
  `line`/`col` from lex/parse messages or `DeclList` in `src/check_json.c` so
  `src/front/*` and `CHECKER_HASH` stay untouched. (b) Omit `line`/`col`
  fields. (c) RFC 8785 silent-stderr schema and modify `src/front/base.h`
  (moves `CHECKER_HASH`).
- Q-S10-3. RULED 2026-12-10 (USER): (a).
  (section 9, `langc mcp` CLI, framing, DB access and tool roster). (a)
  Read-only stdio NDJSON JSON-RPC 2.0 server: `langc [--kit] [--db DB] mcp`
  (default `graft.db`, `DB_OPEN_READ` per call, zero writes, zero network/model
  calls, `SIGPIPE` ignored; 1 MiB line/source cap, depth 32, 64 MiB arena, 16
  MiB query cap; MCP `2025-11-25`..`2024-11-05`; `initialize`,
  `notifications/initialized`, `ping`, `tools/list`, `tools/call`; 7 read-only
  tools: `check`, `fmt`, `query` with optional `arg` for `history`, `callers`,
  `dependents`, `type`, `find_by_signature`). (b) Add an 8th read-only `eval`
  tool. (c) Add mutating DB tools and `Content-Length` framing.
- Q-S10-4. RULED 2026-12-10 (USER): (a).
  (section 9, S10 test harnesses and R1 static scan scope). (a) Separate
  `build/fmttool` and `build/mcptool`, `test/gate.sh` rows for `check --json`
  and hint-table completeness, and R1 static scans extended to `src/fmt.c`,
  `src/check_json.c`, `src/jsonin.c` and `src/mcp.c`. (b) Single combined
  `build/agenttool` binary.
- Q-S11-1. RULED 2026-12-10 (USER): (a).
  (section 9, `SKILL.md` graded examples and gate harness). (a) Five graded
  guest-mode examples `examples/skill/g1.lang` to `g5.lang` verbatim in
  `SKILL.md`, C99 `test/skilltool.c` checking block equality, YAML front
  matter and absence of dashes, gate `check` + `fmt --check` on each file, and
  replay of every `$ build/langc ...` command block against `SKILL.md`. (b)
  Three inline-only examples checked by shell extraction without `skilltool`.
- Q-S11-2. RULED 2026-12-10 (USER): (a).
  (section 9, token counter methodology for `docs/TOKENS.md`). (a) C99
  `test/tokcount.c` (`build/tokcount`) lexical counter reporting exact bytes,
  lexical tokens, `ceil(bytes / 4)` and percent ratios, labeled as offline
  estimates (not a model tokenizer), recomputed and `cmp`-checked against the
  marker block in `docs/TOKENS.md` in `test/gate.sh`. (b) External model
  tokenizer dependency (`tiktoken`).
- Q-S11-3. RULED 2026-12-10 (USER): (a).
  (section 9, Python and Rust baseline verification in `test/gate.sh`). (a)
  Commit static `test/baseline/g1..g5.py` and `test/baseline/g1..g5.rs` and
  keep `test/gate.sh` static-only (no `python3` or `rustc` dependency). (b)
  Require `python3` and `rustc` execution inside `test/gate.sh`.
- Q-S11-4. RULED 2026-12-10 (USER): (a).
  (section 9, benchmark task set for `docs/TOKENS.md`). (a) Reuse the five
  `SKILL.md` graded guest programs `examples/skill/g1.lang` to `g5.lang`
  verbatim. (b) Create a separate benchmark suite unrelated to `SKILL.md`.
- Q-S12-1. RULED 2026-12-10 (USER): (a).
  (section 9, `langc serve` CLI, x402 v2 wire format and transport). (a) `langc
  [--kit] [--db PATH] serve (--stdio | --port N) --config FILE [--log FILE]`;
  `--stdio` serves one request and never calls a facilitator; `--port N` binds
  `127.0.0.1` only; `--log` appends JSONL `{"route","status","settled"}`;
  x402 v2 `402 Payment Required` with `PAYMENT-REQUIRED` base64 header and
  identical JSON body, `PAYMENT-SIGNATURE` pre-checks + loopback HTTP
  facilitator `/verify` -> backend -> `/settle` via `NetOps` +
  `PAYMENT-RESPONSE`; v1 `X-PAYMENT` refused; integer atomic USDC prices. (b)
  Allow non-loopback facilitators or x402 v1 `X-PAYMENT`.
- Q-S12-2. RULED 2026-12-10 (USER): (a).
  (section 9, paid verification routes and free discovery routes). (a) Three
  paid `POST` routes: `/v1/verify-txn` (20000 = $0.02, dry-run via
  `TxnApplyRequest.dry_run` -> `StoreRewriteOpts.dry_run`; 503 before 402
  without `--db`), `/v1/check-laws` (10000 = $0.01, `check_json_run`), and
  `/v1/replay-apply` (50000 = $0.05, SP1 RV64IM ELF64 build + in-process
  emulator moved from `test/rvtool.c` to `src/rvexec.{c,h}`, documented as a
  re-execution check, not a cryptographic proof; note: the question text said
  RV32IM in error); four free `GET` routes serving embedded bytes (`/llms.txt`,
  `/openapi.yaml`, `/.well-known/ai-donate.json`, `/server.json`). (b) Expose
  only read-only MCP tools over HTTP without `/v1/verify-txn` or
  `/v1/replay-apply`.
- Q-S12-3. RULED 2026-12-10 (USER): (a).
  (section 9, discovery and funding manifests, placeholders and version). (a)
  Ship `server.json` (`2025-12-11` schema), `docs/openapi.yaml` (`3.1.0` JSON
  form), `llms.txt`, `.well-known/ai-donate.json`, `funding.json` (v1.1.1 with
  real GitHub Sponsors + inactive x402 placeholder), and
  `docs/serve.example.json`; omit repo `.github/FUNDING.yml` (account-wide
  `MavenRain/.github` covers it); use Base Sepolia placeholder addresses and
  version `"0.12.0"` everywhere including MCP `serverInfo`. (b) Supply live
  mainnet addresses and facilitator now, or add a repo `.github/FUNDING.yml`.
- Q-S12-4. RULED 2026-12-10 (USER): (a).
  (section 9, S12 harnesses and gate integration). (a) Separate C99
  `build/servetool` (AF_UNIX `socketpair`, 402 offers, fake facilitator via
  `NetOps`, refusals, limits, `--log`) and `build/disctool` (manifest version,
  route, price, link and served-byte checks), `--stdio` fixtures in
  `test/serve/`, S12 R1 static scan block, `CHECKER_FILES` and `CHECKER_HASH`
  untouched. (b) Combine serve and discovery checks into one harness without
  socketpair/NetOps coverage.
- Q-S13-1. RULED 2026-12-10 (USER): (a).
  (section 4, domain cell reading and higher cubes). `Q-S4-2 (a)`, `Q-S6-2 (a)`
  and `Q-S6-3 (a)` cover `Code` as a HIT cell (`codeAssoc`, `codeSquash`),
  `defs.kind = 'equiv'` user equivalences, and `compPath` / `txlog` sequential
  rewrites, while no ruling or source fact covers higher cubes for multi-site
  coherent rewrites. (a) Restate section 4 as built and record higher cubes
  for multi-site coherent rewrites as a deferred post-v1 item in section 4 and
  `docs/STATUS.md` Known limits; close the plan in S13. (b) Defer close and
  add higher-cube multi-site rewrites to v1.
- Q-S13-2. RULED 2026-12-10 (USER): (a).
  (section 2 and gate, shipped `src/` R1 static scan gap and S10/S11/S12
  fail-open scans). 35 shipped `src/` files (`src/main.c`, `src/base/sha256.c`,
  `src/front/lower.{c,h}`, the front end, and 25 `src/` headers) were outside
  the earlier R1 scans (`src/front/eval.c:1614` has a comment mentioning
  `float` inside `CHECKER_FILES`), and the S10/S11/S12 `if rg` scans failed
  open on exit status 2. (a) Add an S13 R1 static scan block in `test/gate.sh`
  over all 35 unscanned shipped `src/` files with explicit paths and a
  gate-side exact-text allowance for the pinned `src/front/eval.c:1614`
  comment, and change the S10, S11 and S12 `if rg` scans to require exit
  status 1, keeping `CHECKER_FILES` and `CHECKER_HASH` unchanged. (b) Document
  the scan exclusions only without adding the S13 scan block.
- Q-S13-3. RULED 2026-12-10 (USER): (a).
  (gate and `docs/VALIDATION.md`, host-side harness files outside R1 scans).
  The 11 pre-S11 test tools, `gen/embed.c` and `probe/sqlite-probe.c` are not
  shipped in `build/langc` and are not in the R1 scans (`test/rvchecktool.c:739`
  calls `getenv("GRAFT_RV_TEST_DIR")`). (a) Keep all 13 host-side harness files
  unscanned (no code edit) and state the exclusion and the
  `test/rvchecktool.c:739` `getenv` call in `docs/VALIDATION.md`. (b) Refactor
  `test/rvchecktool.c` and add the 13 host-side files to the R1 scans.
