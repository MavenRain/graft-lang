# graft-lang status

This build completes slice S13 (M3 close and full gate audit: `Q-S13-1` to
`Q-S13-3` all (a), fail-closed S10/S11/S12 R1 static scans, new S13 R1 static
scan over all 35 remaining shipped `src/` files covering all 75 shipped `src/`
files with one pinned comment allowance at `src/front/eval.c:1614`, full doc
and manifest audit reconciliation, keeping `CHECKER_FILES` and `CHECKER_HASH`
untouched) on top of milestone M0 (S0 seed `4dba639`, S1 `6613505`, S2
`fb52e86`), milestone M1 (S3 `eabca38`, S4 `93678b2`, S5 `9b76190`, S6
`012fd9c`), milestone M2 (S7 `479819a`, S8 `cba72f3`, S9 `617497b`), and
milestone M3 slices S10 (`8345e39`), S11 (`4e0fb59`) and S12 (`1f6ac98`).
Slice S13 closes the M0 to M3 plan: slices S0 to S13 are complete, with 0 open
blockers.

## Implemented

- M3 close and full gate audit (`Q-S13-1` to `Q-S13-3` all (a), R1):
  `test/gate.sh` changes the S10, S11 and S12 R1 static scans to require exit
  status 1 (fixing fail-open on exit status 2) and adds the S13 shipped-source
  R1 static scan over all 35 previously unscanned shipped `src/` files
  (`src/main.c`, `src/base/sha256.c`, `src/front/lower.{c,h}`, the front end,
  and all 25 remaining `src/` headers) with explicit paths and a gate-side
  exact-text allowance for the pinned comment at `src/front/eval.c:1614`
  (`r1 shipped scan: 35 files checked, 1 allowed comment`), bringing R1 scan
  coverage to all 75 shipped `src/` files (80 of 93 tracked `.c`/`.h` files
  outside `vendor/sqlite/`; the 13 pre-S11 host-side harness files stay
  excluded and are documented in `docs/VALIDATION.md` under `Q-S13-3 (a)`);
  `CHECKER_FILES` (16 files) and `CHECKER_HASH` stay unchanged; `docs/PLAN.md`,
  `SPEC.md`, `README.md`, `llms.txt`, `AGENTS.md`, `PIN`, `docs/host/README.md`,
  `docs/STATUS.md` and `docs/VALIDATION.md` are reconciled to the closed M0 to
  M3 plan (53 rulings `Q-S1-1` to `Q-S13-3`, SPEC O1 to O29 closed, 0 open
  blockers).

- M3 discovery and x402 v2 payment manifests (`A1`, `Q-S1-9 (a)`, `Q-S12-1` to
  `Q-S12-4` all (a), R1): `src/db/txn.{h,c}` adds `TxnApplyRequest.dry_run`
  forwarding to `StoreRewriteOpts.dry_run` (default `0` in `apply-txn`);
  `src/rvexec.{h,c}` extracts the SP1 v6.3.1 RV64IM ELF64 static checker and
  emulator from `test/rvtool.c` with zero mutable globals, error sink,
  `rvexec_free` and fixed `realloc` path while keeping `build/rvtool` output
  byte-identical; `src/base64.{h,c}`, `src/assets.h`, `gen/assets.c`,
  `src/serve_cfg.{h,c}`, `src/serve_net.{h,c}`, and `src/serve.{h,c}`
  implement `langc [--kit] [--db DB] serve (--stdio | --port N) --config FILE
  [--log FILE]` (127.0.0.1-only listener, `--stdio` never calls a facilitator,
  `--log` JSONL append, strict RFC 4648 base64, integer-only USDC atomic
  prices, x402 v2 `PAYMENT-REQUIRED` / `PAYMENT-SIGNATURE` /
  `PAYMENT-RESPONSE`, v1 `X-PAYMENT` refused with 402, loopback plain-HTTP
  facilitator routed through `NetOps` of `src/model/http.c`, C99 `tmpfile()`
  capture, 4 free build-time-embedded GET routes `/llms.txt`, `/openapi.yaml`,
  `/.well-known/ai-donate.json` and `/server.json`, and 3 paid POST routes:
  `/v1/verify-txn` dry run at 20000 = $0.02 answering 503 before 402 when
  `--db` is absent, `/v1/check-laws` at 10000 = $0.01 via `check_json_run`,
  and `/v1/replay-apply` at 50000 = $0.05 deterministic RV64IM re-execution
  check, explicitly documented as not a cryptographic proof); `src/main.c`
  wires `CMD_SERVE` and prefix `--db` for `serve`; `src/mcp.c` and
  `test/mcptool.c` bump MCP `serverInfo.version` from `"s10"` to `"0.12.0"`;
  discovery and funding manifests (`server.json`, `docs/openapi.yaml`,
  `docs/SERVE.md`, `docs/serve.example.json`, `llms.txt`,
  `.well-known/ai-donate.json`, `funding.json`) carry version `0.12.0` and
  Base Sepolia test placeholders with `.github/FUNDING.yml` kept absent
  (account-wide `MavenRain/.github/FUNDING.yml` applies); `Makefile` builds
  `build/assets.c`, `build/servetool` and `build/disctool` (18 TinyCC + Clang
  targets) with `CHECKER_FILES` and `CHECKER_HASH` untouched; `test/gate.sh`
  checks 22 `--stdio` rows (20 fixtures in `test/serve/` plus `--db` 402 offer
  and `--log` append), 11 serve CLI/config refusals, 53 `build/servetool`
  rows (AF_UNIX `socketpair`, NetOps fake facilitator, all 3 paid routes,
  refusals, timeouts, limits and `--log`), `build/disctool` (5 manifests, 4
  served routes matched, 0 failed), and S12 R1 static scans over the new `.c`
  sources and tools (`src/serve*.c`, `src/base64.c`, `src/rvexec.c`,
  `gen/assets.c`, `test/servetool.c`, `test/disctool.c`; headers are covered
  by the S13 shipped-source scan).

- M3 docs and offline token comparison (`A1`, `Q-S11-1` to `Q-S11-4` all (a),
  R1): `SKILL.md` follows the Agent Skills standard (`name: graft-lang` and
  `description` YAML front matter, `Routing rule`, `The loop`, `Verbs`, and
  `Examples`) with 5 graded canonical guest-mode examples
  (`examples/skill/g1.lang` to `g5.lang`: basic `Vec`/`Real`/`sim`, cubical
  `Path` L1 and `compPath`, `apply`/`hcomp` L2 boundaries and fallback,
  `rewrite` L3 morphism plus SQLite `add`/`query` workflow, and multi-target
  `OpPos` verification across `--wasm`, `--esm`, `--riscv` and `--evm`);
  `test/skilltool.c` (`build/skilltool`) verifies front matter, sections,
  balanced code fences, absence of U+2013/U+2014 dashes, and byte-exact block
  equality with `examples/skill/g1..g5.lang`; `AGENTS.md` and `README.md` are
  upgraded from S0 drafts to M3 versions covering the 14 S11 CLI verbs (before
  S12 added `serve`, making 15 CLI verbs total), 7
  MCP tools, concrete decision table against Python and Rust, and funding
  pointer (`Q-S1-9 (a)`); `test/tokcount.c` (`build/tokcount`) computes exact
  bytes, lexical tokens, `ceil(bytes / 4)`, and half-up percent ratios across
  all 15 files (`examples/skill/g1..g5.lang` and static
  `test/baseline/g1..g5.{py,rs}`, explicitly labeled offline estimates and not
  a model tokenizer); `docs/TOKENS.md` records the disclosures, reproduced
  tables (58% lexical tokens / 76% estimate vs Python; 32% / 48% vs Rust),
  and one-time `python3`/`rustc` baseline check; `Makefile` adds
  `build/skilltool` and `build/tokcount` (16 Clang targets) with
  `CHECKER_FILES` untouched; `test/gate.sh` checks R1 static scans on both new
  C tools, `skilltool`, `check` + `fmt --check` on `g1..g5.lang`, replays all
  31 `$ build/langc ...` commands in `SKILL.md`, verifies all 4 G5 targets
  (Wasm, ESM, RISC-V, EVM), and compares `build/tokcount` byte for byte
  against `docs/TOKENS.md` without calling `python3` or `rustc`.

- M3 agent CLI (`A1`, `Q-S10-1` to `Q-S10-4` all (a), R1): `src/fmt.{h,c}`
  implements an AST canonical surface syntax printer (`langc [--kit] fmt
  [--check] PROG`, no `-i`, iterative left-spine printing with minimal parens
  L0 to L5, merged binder and field runs, stripping `--` comments, working on
  unchecked source, self-verifying the AST round-trip in isolated scratch
  arenas with `FMT_INTERNAL` on mismatch, `--check` exiting 0 or 1 `FMT_DIFF`
  without modifying disk); `src/check_json.{h,c}` and `docs/CHECK-JSON.md`
  implement `langc [--kit] check --json PROG` (`graft-check-v1` schema with
  `parsed`, `typed` and `laws` counts over `ORIGIN_PROGRAM` defs, `line`/`col`
  recovery from lex/parse messages or `DeclList`, 56-row strictly sorted static
  hint table plus fallback, stderr preserved, exit 0/1/2, `src/front/*` and
  `CHECKER_HASH` untouched); `src/jsonin.{h,c}` and `src/mcp.{h,c}` implement
  `langc [--kit] [--db DB] mcp` (read-only stdio NDJSON JSON-RPC 2.0 server,
  `SIGPIPE` ignored, default `graft.db`, `DB_OPEN_READ` per call, zero disk
  writes or network/model calls, strict integer-only RFC 8259 parser with 1 MiB
  line/source cap, depth 32, duplicate-key and UTF-8 refusal, 64 MiB per-request
  arena, 16 MiB query output cap, MCP `2025-11-25`..`2024-11-05`, `initialize`,
  `notifications/initialized`, `ping`, `tools/list`, `tools/call`, and 7
  read-only tools: `check`, `fmt`, `query` with optional `arg` for `history`,
  `callers`, `dependents`, `type`, `find_by_signature`); `test/fmttool.c`
  (`build/fmttool`) and `test/mcptool.c` (`build/mcptool`) gate unit,
  fixed-point (35 files / 0 skipped / 0 diffs), `fmt` CLI (16 checks incl. `add`
  DB hash invariance), `check --json` (48 checks incl. 56 hints / 0 missing),
  `mcp` end-to-end (45 requests / 23 tool calls / 23 error checks, DB SHA-256
  read-only invariance, 5 CLI refusals) and R1 static scans over `src/fmt.c`,
  `src/check_json.c`, `src/jsonin.c` and `src/mcp.c`.

- T2 proof form `--evm` (`Q-S1-8 (a)`, `Q-S9-1` to `Q-S9-4` all (a), R1):
  `src/evm.{c,h}` and `src/base/keccak.{c,h}` implement a two-pass assembler
  emitting deterministic chain-agnostic Constantinople EVM creation and
  runtime bytecode (493 bytes creation, runtime offset 82, 411 bytes runtime,
  lowercase hex plus newline, SHA-256
  `66afd26f9d982977fd670dfb5c0f1b0b6f16183179c5fc20bd97808646eee649`) with
  fixed storage slots 0..2 (current root, owner, anchor count), name map
  `keccak256(key . uint256(3))` keyed by off-chain
  `SHA-256("graft-lang/name/v1\0" || be64(|ns|) || ns || be64(|name|) ||
  name)`, strict ABI `anchor(bytes32,bytes32,bytes32[3][])` (1..64 rows,
  owner-only root CAS, `LOG2 Anchored`, `STOP`) and views `root()`,
  `count()`, `owner()` (`8da5cb5b`) and `nameHash(bytes32)`, total
  `GraftError(uint256)` 36-byte revert data for codes 1..5 in constructor and
  runtime, closed Constantinople opcode allowlist (no `PUSH0`, `INVALID`,
  `SELFDESTRUCT`, `DELEGATECALL`, `CALL*`, `CREATE*`, `TLOAD`, `TSTORE`,
  `MCOPY`), and static `PUSH2` jumps to instruction-boundary `JUMPDEST`s;
  `src/main.c` wires `langc [--kit] build PROG --evm -o OUT` via sibling
  temporary file (`.graft-evm.XXXXXX`) and rename preserving existing `OUT`
  on refusal and refusing `--evm` with `--wasm`, `--esm`, `--riscv`,
  `--runtime` or `--txn` (`USAGE` exit 2); `test/evmtool.c` (`build/evmtool`)
  provides independent verification, an in-process 256-bit subset interpreter,
  `calldata TXN` and `txn-run` over `graft-lang/txn/v1`; gated across 8 CLI
  refusals, 2 byte pins, 54 suite checks, 42 bad rows, 21 `txn/v1` integration
  checks, optional Constantinople geth `evm` differential (10 checks; skips
  cleanly if `evm` absent) and R1 static scans extended to `src/evm.c` and
  `src/base/keccak.c`; `CHECKER_FILES` untouched.

- T2 proof form `--riscv` (`Q-S1-7 (a)`, `Q-S8-1` to `Q-S8-4` all (a), R1):
  `src/riscv.{c,h}` emits deterministic static RV64IM ELF64 images for SP1
  v6.3.1 with its six pinned syscalls (`0x00` HALT, `0x02` WRITE fd 13, `0x10`
  COMMIT, `0x1A` COMMIT_DEFERRED_PROOFS, `0xF0` HINT_LEN, `0xF1` HINT_READ),
  strict RV64IM instruction allowlist, `GRAFT` `PT_NOTE` entry table (`namesz`
  6, type 1), fixed 16-byte `[status u64, value u64]` public-value record
  (0 ok, 1 `Refused` for `Flag` >= 2, 2 bad hint) with in-guest SHA-256
  commitment epilogue, total division/remainder matching Wasm and ESM (`DIV` by
  0 returns the dividend, `MOD` by 0 returns 0), and static per-entry heap
  bounds; `src/main.c` wires `langc [--kit] build PROG --riscv -o OUT` via a
  sibling temporary file (`.graft-riscv.XXXXXX`) and rename so a refused build
  keeps any existing `OUT`, refusing `--riscv` with `--wasm`, `--esm`,
  `--runtime` or `--txn` with typed `USAGE` faults (exit 2); `test/rvtool.c`,
  `test/rvchecktool.c` and `test/rvcheck/expect.txt` verify ELF64 headers,
  RV64IM opcodes, syscalls, memory bounds, fuel cap and SHA-256 commitments
  across 71 bad rows, 28 in-process + 2 `--cli` rows and 2 byte pins
  (`natops.elf`, `algebra.elf`); `examples/zkcore.lang` (listed in
  `examples/kit.txt`) exercises Nat-word hashing, signed-offset `top_k` with
  tie-break and off-`phi` / on-`phi` fill boundary checks across 1510 grid
  cases, paired with refusal fixture `test/ir/zkloop.lang`; zero
  `abort`/`exit`/`_Exit`/`assert`/`float`/`double` in `src/riscv.c`;
  `CHECKER_FILES` untouched; gated across 37 Wasm + 37 ESM + 37 RISC-V modules
  and 3842 four-way differential cases (0 mismatches, 0 traps, 0 throws).

- T1 run targets `--wasm`, `--esm` and `--txn` / `apply-txn` (`Q-S7-1` to
  `Q-S7-4` all (a), R1 / E-1, R1 / E-2, M4, M6): `src/main.c` adds explicit
  `--wasm` (default preserving `build PROG -o OUT`) and `--esm` on `langc
  build`, refuses `--wasm` + `--esm`, `--esm` + `--runtime` and `build --txn`
  with typed `USAGE` faults (exit 2), adds `--txn OUT` to `langc rewrite`, and
  adds the new verb `langc [--kit] apply-txn DB TXN`; `src/esm.{c,h}` emits
  standalone 64-bit unsigned `BigInt` ES modules with zero `throw` statements,
  matching Wasm `Flag` ABI (`[status, value]` BigInt arrays for entries with a
  `Flag` parameter, one BigInt otherwise, string export names), total `nl_div`
  (`d === 0n ? x : x / d`) and `nl_mod` (`d === 0n ? 0n : x % d`), `nl_load`
  (`?? 0n`), and bound-checked `nl_store` (`0n <= i && i < nl_cap`), gated by
  `build/esmtool` (`test/esmtool.c`), 13 bad rows in `test/esm/bad/`, `rg`
  no-`throw` scans and `test/run-esm.mjs`; `src/db/store.{h,c}` adds
  `STORE_KIND_TXN` (`"txn"`), typed `txn_fresh`/`txn_repoints` tracking, and
  dry-run / `txn_hook` support on `StoreRewriteOpts`; `src/db/txn.{h,c}`
  implements deterministic `graft-lang/txn/v1` JSON output via `store_json*`,
  total integer-only JSON parsing (depth cap 32, size cap 4 MiB, item cap
  65536), and model-free full re-derive atomic application (`txn_apply_run`)
  with claim checks before `COMMIT`, 0-repoint refusal and full `ROLLBACK` on
  any fault; `src/model/rewrite.{h,c}` wires dry-run `--txn` emission; zero
  `abort`/`exit`/`_Exit`/`assert`/`float`/`double` in `src/db/`, `src/model/`,
  `src/wasm.c` and `src/esm.c`; `CHECKER_FILES` untouched; gated by
  `build/modeltool` (0 failed), 36 Wasm + 36 ESM modules across
  2332 three-way differential cases (0 mismatches, 0 traps, 0 throws), and 29
  store checks.

- Atomic `rewrite` transactions and laws L1 to L5 regression suite (`Q-S6-1` to
  `Q-S6-4` all (a), defaults D1 to D3, M4, M5): `domain/domain.lang` adds
  `codeEndoIsSet`, `codeTokCode`, `normCodeBox`, `meaningCode`, `embedMeaning`,
  `muRange` and `rewriteMeaning`; `examples/laws-s6.lang` discharges L1 to L5
  in guest mode (for-all and concrete L1 `embed` path preservation, L2
  `codeOn`/`codeOff` on rewrite-produced entries, L3 closed `refl` morphism
  `muRange . rewrite = rewriteMeaning . muRange`, L4 `compPath`/`compPathAssoc`
  and sequential rewrites, L5 `Path Code`, `Equiv` and `ua`/`Glue` paths);
  `test/check/s6-unproved-equiv.lang` (`PATH_END`) and
  `test/check/s6-axiom-equiv.lang` (`REFUSE_AXIOM`) refuse unproved
  equivalences; `src/db/store.{c,h}`, `src/db/export.c` and `src/db/query.c`
  classify `defs.kind = 'equiv'` by checked type shape (`Path Code a b`,
  `Equiv A B`, `ua`/`Glue` type path) with full `export` -> `add` round-trip,
  add `STORE_KIND_LAW` (`"law"`), `checks.kind = 'law'` rows under
  `CHECKER_HASH`, integer-only host `store_topk_vectors` in M3/D2 order,
  `store_lookup_name`, `store_ns_dependents` and atomic `store_rewrite` with
  in-transaction target and codebase root re-verification (TOCTOU guard);
  `src/model/apply.{c,h}` exposes `apply_splice`; `src/model/bind.{c,h}` adds
  `model_embed_machine_missing`; `src/model/rewrite.{c,h}` orchestrates the
  full rewrite transaction from a consistent read snapshot and embeds all
  changed dependents, including rechecked laws; `src/main.c` wires
  `langc [--kit] rewrite DB FILE
  --query NAME --k N` with optional apply and embed flags; zero
  `abort`/`exit`/`_Exit`/`assert`/`float`/`double` in both `src/db/` and
  `src/model/`; gated by `build/modeltool` (109 checks, 0 failed),
  `build/storetool` (`seed-vec`, `rewrite-block`, top-`k` review check) and
  gate store rows 21 to 25 (25 store checks total).

- Host models and fault-injected Ollama HTTP shims (`R4`, `Q-S5-1 (a)`, M1,
  M2, M3, M7, `R1 / E-4`): pinned prompt templates
  `models/coderankembed.prompt` (59 bytes) and `models/fastapply.prompt` (596
  bytes) with SHA-256 hashes in `PIN`; domain-tagged `model_hash`
  (`graft-lang/model-hash/v1` over model id, NUL and template bytes) and
  UTF-8-boundary 2046-byte embed cap (`src/model/model.{c,h}`); plain-HTTP/1.1
  client with in-process `NetOps` shim table (`sh_getaddrinfo`, `sh_socket`,
  `sh_connect`, `sh_getsockopt`, `sh_poll`, `sh_recv`, `sh_send`, `sh_close`),
  fixed loop bounds, monotonic deadlines, 4 MiB response cap and
  `SO_NOSIGPIPE`/`MSG_NOSIGNAL` (`src/model/http.{c,h}`); CodeRankEmbed Q8_0
  adapter with integer-only JSON number decoder, exact integer L2
  normalization and 768 x `int16` little-endian quantization
  (`src/model/embed.{c,h}`); FastApply-1.5B Q8_0 adapter building ChatML
  prompts, parsing `/api/generate` (including `\u003c`/`\u003e` escapes),
  checking both L2 boundary equations (off `phi` = original, on `phi` =
  snippet) and falling back cleanly to deterministic splice
  (`src/model/apply.{c,h}`); store binding (`src/model/bind.{c,h}`,
  `store_vector_put`/`store_vector_get`/`store_add_vectors` in
  `src/db/store.{c,h}`, read-only `Machine.embed_lookup` kept NULL in `check`,
  and CLI `add --embed-url`, `eval --db` and `apply` in `src/main.c`); zero
  `abort`/`exit`/`_Exit`/`assert`/`float`/`double` in `src/model/`; and
  deterministic fault-injection suite `build/modeltool` (81 checks, 0 failed).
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
- S1 to S13 rulings `Q-S1-1` to `Q-S1-11`, `Q-S2-1` to `Q-S2-6`, `Q-S3-1`,
  `Q-S3-2`, `Q-S4-1`, `Q-S4-2`, `Q-S5-1`, `Q-S6-1` to `Q-S6-4` (with
  defaults D1 to D3), `Q-S7-1` to `Q-S7-4`, `Q-S8-1` to `Q-S8-4`, `Q-S9-1`
  to `Q-S9-4`, `Q-S10-1` to `Q-S10-4`, `Q-S11-1` to `Q-S11-4`, `Q-S12-1`
  to `Q-S12-4` and `Q-S13-1` to `Q-S13-3` (53 rulings, 0 open) recorded in
  `docs/PLAN.md` and
  `SPEC.md`; Hugging Face model card licenses checked via WebFetch
  (`CodeRankEmbed` `mit`, `FastApply-1.5B-v1.0` `apache-2.0`) and exact prompt
  templates pinned in `models/`.
- SQLite amalgamation `3.54.1` vendored in `vendor/sqlite/`, built with
  TinyCC and `-DSQLITE_DISABLE_INTRINSIC`, linked into `build/langc`,
  `build/evmtool`, `build/storetool` and `build/modeltool`, and gated by
  `probe/sqlite-probe.c` (`make probe-sqlite` green, sharing `src/db/schema.h`).
- Host capability probe (`probe/CAPABILITY.md`) run under `probe/guard.py`
  (`4096 MB`, `120 s`).
- Gate (`make check`): TinyCC build, Clang `-Wall -Wextra -Wswitch-enum
  -Werror` check across 18 targets, 34 examples, 16 parse refusals, 147
  check refusals, 8 kit-only refusals, 1 time hint, 130 evals, 1 build check,
  34 IR lowerings, 7 IR refusals, 2 golden IR lowerings, 3 notrap module
  checks, 10 notrap bad rows, 13 ESM bad rows, 12 spine evals, 37 validated
  and `notraptool`-clean Wasm modules (with explicit `--wasm` byte-identical
  to `-o`), 37 `esmtool`-clean and no-`throw` ESM modules, 37 `rvtool --check`
  valid RISC-V ELF64 modules, 3842 four-way differential cases (`eval` == Wasm
  == ESM == RISC-V) with 0 mismatches, 0 traps and 0 throws, 14 `zkcore` spot
  checks, 7 `--riscv` IR refusal checks, 2 ELF64 byte pins, 71 RISC-V bad
  rows, 28 + 2 `rvchecktool` rows, SQLite probe, 29 store checks (including
  `build/modeltool` with 0 failed and R1 scans over `src/db/`, `src/model/`,
  `src/wasm.c`, `src/esm.c`, `src/riscv.c`, `src/evm.c` and
  `src/base/keccak.c`), 8 EVM CLI refusals, 2 EVM byte pins, 54 EVM suite
  checks, 42 EVM bad rows, 21 EVM `txn/v1` checks, 10 optional Constantinople
  geth `evm` differential checks, S10 fail-closed R1 scans (`src/fmt.c`,
  `src/check_json.c`, `src/jsonin.c`, `src/mcp.c`), `build/fmttool unit` and
  `fixed` (35 files / 0 skipped / 0 diffs), 16 `fmt` CLI checks, 48
  `check --json` checks (56 hints / 0 missing), `build/mcptool unit` and
  `serve` (45 requests / 23 tool calls / 23 error checks; DB read-only shasum
  invariant) plus 5 `mcp` CLI refusals, S11 fail-closed R1 scans
  (`test/skilltool.c`, `test/tokcount.c`), `skill` (5 examples, 31 commands
  replayed, 4 targets verified, 0 failed) and `tokens` (15 files counted,
  table reproduced), S12 fail-closed R1 scans (`src/serve*.c`, `src/base64.c`,
  `src/rvexec.c`, `gen/assets.c`, `test/servetool.c`, `test/disctool.c`), S13
  shipped-source R1 scan (`r1 shipped scan: 35 files checked, 1 allowed
  comment`, covering all 75 shipped `src/` files), S12 `serve stdio` (22 rows;
  11 CLI refusals), `serve pay` (53 rows) and `discovery` (5 files, 4 served
  routes matched, 0 failed), dash scan, review regressions, domain regressions
  (`build/fronttool`) and path regressions (`build/pathtool`), with 0 failures.

S4 review also covers zero-limit rewrites, preservation of unselected
entries and duplicate multiplicity. Exact `realBits` and `vecBits` literal
syntax preserves large scores and nonuniform vectors during export and
re-import, including normalized proof types.

## Remaining work

None. S13 closes the M0 to M3 plan (`docs/PLAN.md` section 10) with 0 open
blockers. Deferred post-v1 items (ruled, not open): placeholder x402 prices,
payee and asset addresses, entity, contact and absent facilitator URL in
`docs/serve.example.json`, `.well-known/ai-donate.json` and `funding.json`
stay Base Sepolia placeholders until the USER gives the values (`Q-S1-9 (a)`,
`Q-S12-3 (a)`); the full SHA-256 and 768-vector zkVM guest waits for IR
bitwise operations and indexed arrays (`Q-S8-4 (a)`); higher cubes for
multi-site coherent rewrites are deferred post-v1 (`Q-S13-1 (a)`); the live
Ollama smoke test stays optional and manual (`Q-S5-1 (a)`).

## Known limits

- Host limits in `docs/host/CAPABILITY.md`: `REFUSE_RUNTIME_CLOSURE` (F9,
  no closures in the first-order IR), `REFUSE_RUNTIME_TREE` (F6, no
  run-time fold over two-branch trees such as `Tree`), `REFUSE_LOWER` when
  run-time heap use has no static bound (`test/ir/spine.lang`,
  `test/ir/lazy.lang`, `test/ir/zkloop.lang`) or when lowering S4
  `Real`/`Vec` base-signature ops (`test/ir/base-sim.lang`), single-file
  source input with no `import`, 1 MiB source file cap and 1 GiB arena cap.
- Real SHA-256 and 768-vector zkVM guest lowering is deferred post-v1
  (`Q-S8-4 (a)`): the first-order IR has no bitwise/shift operations or
  run-time indexed arrays yet, so S8 validates the Nat-word rewrite core in
  `examples/zkcore.lang`.
- Higher cubes for multi-site coherent rewrites are deferred post-v1
  (`Q-S13-1 (a)`).
- Local Ollama CodeRankEmbed context is 2048 tokens (card 8192); embed inputs
  are capped at 2046 bytes on a UTF-8 boundary (`Q-S5-1 (a)`). Live Ollama
  smoke tests are optional and manual; `make check` runs deterministic
  fault-injected shims only.
- Payment and funding values are placeholders (`Q-S1-9 (a)`, `Q-S12-3 (a)`):
  `payTo` `0x000000000000000000000000000000000000dEaD` (`docs/serve.example.json`,
  `.well-known/ai-donate.json`, `docs/SERVE.md`), Base Sepolia USDC `asset`
  `0x036CbD53842c5426634e7929541eC2318f3dCF7e` (`docs/serve.example.json`,
  `.well-known/ai-donate.json`, `docs/SERVE.md`), `network` `eip155:84532`
  (`docs/serve.example.json`, `.well-known/ai-donate.json`), entity `"Example
  Entity (placeholder, not a real recipient)"` and contact
  `https://example.invalid/contact` (`.well-known/ai-donate.json`,
  `funding.json`, `docs/SERVE.md`), channel address `https://example.invalid`
  (`funding.json`), prices `20000` / `10000` / `50000`
  (`docs/serve.example.json`), and no `facilitatorUrl` key in
  `docs/serve.example.json` so paid routes fail closed. Live addresses, entity
  details and a facilitator are post-v1.
- `/v1/replay-apply` is a deterministic SP1 RV64IM re-execution check in
  `src/rvexec.c`, not a cryptographic proof.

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
database faults (`DbFault`), `defs.kind = 'equiv'` classification, atomic
transactions (`store_add`, `store_add_vectors`, `store_rewrite`,
`store_rename`), host top-`k` vector retrieval (`store_topk_vectors`), vector
put/get (`store_vector_put`, `store_vector_get`), multi-namespace export
(`export_program`), all 8 read queries (`query.c`), and deterministic
`graft-lang/txn/v1` JSON transaction emission and model-free total parsing /
atomic application (`txn.{c,h}`). `src/db/schema.h` is shared verbatim with
`probe/sqlite-probe.c` so the runtime database and the S1 SQLite probe stay
aligned.

The host model layer (`src/model/`, `models/`, `test/modeltool.c`) stays
outside `CHECKER_FILES` and provides plain-HTTP/1.1 Ollama transport over
in-process `NetOps` shims (`http.{c,h}`), pinned prompt template loading and
`model_hash` (`model.{c,h}`), CodeRankEmbed Q8_0 integer-only JSON parsing and
L2 quantization (`embed.{c,h}`), FastApply-1.5B Q8_0 L2 boundary verification
and splice fallback (`apply.{c,h}`), store-model binding (`bind.{c,h}`), and
atomic rewrite orchestration (`rewrite.{c,h}`). Guest `embed` reads stored
vectors only through optional read-only `Machine.embed_lookup` (NULL in
`check`), so checking and `checker_hash` never depend on the database or
network.

The WebAssembly, ES module and RISC-V zkVM back ends (`src/wasm.c`,
`src/wasmop.h`, `src/target.h`, `src/esm.{c,h}`, `src/riscv.{c,h}`,
`test/notraptool.c`, `test/notrap/bad/`, `test/esmtool.c`, `test/esm/bad/`,
`test/rvtool.c`, `test/rvchecktool.c`, `test/rvcheck/expect.txt`,
`test/run-wasm.mjs`, `test/run-esm.mjs`, `test/grid.awk`,
`examples/zkcore.lang`, `test/ir/zkloop.lang`) lower first-order IR directly to
trap-free WebAssembly 1.0 bytes, throw-free 64-bit `BigInt` ES modules and
deterministic SP1 v6.3.1 RV64IM ELF64 images with matching `Flag` Refused
semantics, fixed bounded memory/heap and guarded division/remainder (`DIV` by 0
returns the dividend, `MOD` by 0 returns 0). `test/gate.sh` checks every built
Wasm module with `wasm-validate`, `build/notraptool` and `wasm-objdump -x`,
checks every built ES module with `build/esmtool` and an `rg` no-`throw` scan,
checks every built RISC-V ELF64 image with magic and `build/rvtool --check`
allowlist verification, verifies all 10 notrap bad rows, 13 ESM bad rows, 71
RISC-V bad rows, 28 + 2 `rvchecktool` rows and 2 ELF64 byte pins, and runs the
3842-case four-way differential grid comparing `langc eval`, Wasm, ESM and
RISC-V with zero traps, throws or mismatches.

The EVM anchor back end (`src/evm.{c,h}`, `src/base/keccak.{c,h}`,
`test/evmtool.c`) emits deterministic chain-agnostic Constantinople EVM
creation and runtime bytecode anchoring 32-byte SHA-256 codebase roots and
name repoints in fixed storage slots with strict ABI dispatch and total
`GraftError(uint256)` revert data. `test/gate.sh` checks CLI flag refusals
and refused-build output preservation, emitted hex format and SHA-256 byte
pins, `build/evmtool verify` independent allowlist and jump verification,
`build/evmtool suite` (54 checks) and 42 bad rows, `build/evmtool calldata`
and `txn-run` over live `graft-lang/txn/v1` documents (21 checks), R1 static
scans over `src/evm.c` and `src/base/keccak.c`, and optional Constantinople
geth `evm` differential checks (10 checks; skips cleanly when `evm` is
absent).

The agent CLI layer (`src/fmt.{h,c}`, `src/check_json.{h,c}`,
`src/jsonin.{h,c}`, `src/mcp.{h,c}`, `docs/CHECK-JSON.md`, `test/fmttool.c`,
`test/mcptool.c`) stays outside `CHECKER_FILES` so `CHECKER_HASH` never
changes. `src/fmt.c` prints canonical AST syntax iteratively on left spines
and verifies AST round-trip in isolated scratch arenas. `src/check_json.c`
emits `graft-check-v1` JSON with `parsed`, `typed` and `laws` counts,
`line`/`col` locations and a 56-code sorted static hint table. `src/jsonin.c`
and `src/mcp.c` serve read-only newline-delimited JSON-RPC 2.0 over stdio
opening `graft.db` with `DB_OPEN_READ` per call and zero disk writes or
network calls. `test/gate.sh` verifies R1 static scans over all four agent
source files, `build/fmttool unit` and `fixed` across 35 files, 16 `fmt` CLI
checks (including `add` DB hash invariance), 48 `check --json` checks
(including 56-code hint completeness), `build/mcptool unit` and `serve` (45
requests, 23 tool calls, 23 error checks, DB SHA-256 read-only invariance)
and 5 `mcp` CLI refusal checks.

The serve and discovery layer (`src/serve.{h,c}`, `src/serve_cfg.{h,c}`,
`src/serve_net.{h,c}`, `src/base64.{h,c}`, `src/rvexec.{h,c}`, `src/assets.h`,
`gen/assets.c`, `test/servetool.c`, `test/disctool.c`, `test/serve/`) and the
agent docs tools (`test/skilltool.c`, `test/tokcount.c`, `examples/skill/`,
`test/baseline/`) stay outside `CHECKER_FILES`. `test/gate.sh` verifies 22
`--stdio` rows and 11 serve CLI refusals, 53 `build/servetool` rows,
`build/disctool` (5 files, 4 served routes), `build/skilltool` (5 examples, 31
commands, 4 targets), `build/tokcount` (15 files, table reproduced), and the
S13 R1 static scan over all 35 remaining shipped `src/` files (`r1 shipped
scan: 35 files checked, 1 allowed comment`, covering all 75 shipped `src/`
files).
