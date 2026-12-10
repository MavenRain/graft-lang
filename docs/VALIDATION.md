# Validation

Date: 2026-12-10. TinyCC: `0.9.28rc 2026-09-04 mob@0fb54300` (AArch64
Darwin), Node `v23.10.0`, `wasm-validate` `1.0.39`, `wasm-objdump`
`1.0.39`, `wat2wasm` `1.0.39`, SQLite amalgamation `3.54.1`, optional geth
`evm` `1.14.12-stable`. Host executable: `build/langc` on S11 commit `4e0fb59`
with slice S12 changes on disk (M3 discovery and x402 v2 payment manifests).

The S12 clean gate passed (`graft-lang-work/s12/S12-gate.log`). The gate
runs `make clean` then builds `build/langc`, `build/fronttool`,
`build/pathtool`, `build/notraptool`, `build/esmtool`, `build/rvtool`,
`build/rvchecktool`, `build/evmtool`, `build/storetool`, `build/modeltool`,
`build/fmttool`, `build/mcptool`, `build/skilltool`, `build/tokcount`,
`build/servetool`, `build/disctool`, `build/checkerhashtool`,
`build/checker_hash.h`, `build/assets.c` and `build/probe/sqlite-probe` with
TinyCC (`-std=c99 -Wall -Werror`), runs Clang syntax and warning checks
(`-std=c99 -Wall -Wextra -Wswitch-enum -Werror`) across all eighteen targets,
and runs `test/gate.sh`, `test/review.sh`, `build/fronttool` and
`build/pathtool`. Counts: 34 examples (0 failed), 16 parse refusals, 147 check
refusals, 8 kit-only refusals, 1 time hint, 130 evals, 1 build check, 34 IR
lowerings, 7 IR refusals, 2 golden IR lowerings, 3 notrap module checks, 10
notrap bad rows (including unguarded `div_u`/`rem_u` and `i64.div_s` `0x7F`),
13 ESM bad rows, 12 spine evals, 37 validated and `notraptool`-clean Wasm
modules (with explicit `--wasm` byte-identical to `-o`), 37 `esmtool`-clean
and no-`throw` ESM modules (with Flag ABI shape verified), 37 `rvtool --check`
valid RV64IM ELF64 modules, 3842 four-way differential cases (`langc eval` ==
Wasm == ESM == RISC-V) with 0 mismatches, 0 traps and 0 throws, 14 `zkcore`
rewrite-core checks, 7 `--riscv` IR refusal checks (no output file created), 2
deterministic ELF64 byte pins (`natops.elf`, `algebra.elf`), 71 RISC-V bad
rows (63 mutated ELF rows in `test/rvcheck/expect.txt` plus 8 CLI/file rows),
28 in-process + 2 `--cli` `build/rvchecktool` rows, the SQLite `3.54.1` probe
(`user_version 1`, `tables 6`, `defs 1`, `foreign_keys 1`), 29 store checks
(all S3 to S7 checks, 143 `build/modeltool` checks with 0 failed, and R1
static scans), 8 EVM CLI refusals and refused-build output-preservation
checks, 2 EVM creation-hex byte pins (0 mismatches), 54 in-process EVM suite
checks, 42 EVM bad bytecode and hex rows (36 in-process + 6 CLI `verify`), 21
EVM `txn/v1` `calldata` and integration checks, 10 Constantinople geth `evm`
differential checks (skips cleanly if `evm` absent), `build/fmttool unit` ok
and `fixed` across 35 files (0 skipped, 0 diffs), 16 `fmt` CLI checks, 48
`check --json` checks (56 hints / 0 missing), `build/mcptool unit` ok and
`serve` (45 requests, 23 tool calls, 23 error checks, DB SHA-256 read-only
invariance, MCP `serverInfo.version` `"0.12.0"`) plus 5 `mcp` CLI refusal
checks, S11 `skill` checks (5 examples, 31 commands replayed, 4 targets
verified, 0 failed), S11 `tokens` checks (15 files counted, `docs/TOKENS.md`
table reproduced), S12 `serve stdio` (22 rows checked across 20 fixtures in
`test/serve/`, `--db` `/v1/verify-txn` 402 offer and `--log` append; 11 serve
CLI and config refusals), S12 `build/servetool` (`serve pay: 53 rows checked`
over AF_UNIX `socketpair` and scripted `NetOps` fake facilitator covering all
3 paid routes, dry-run DB invariance, x402 v2 offers, `X-PAYMENT` v1 refusal,
verify/settle failures, timeouts, limits, malformed requests/configs and
`--log`), S12 `build/disctool` (`discovery: 5 files checked, 4 served routes
matched, 0 failed`, verifying version `0.12.0` across `src/mcp.c`,
`server.json` and `docs/openapi.yaml`, price agreement across `openapi.yaml`,
`docs/serve.example.json` and `funding.json`, `llms.txt` link resolution,
absence of `.github/FUNDING.yml`, and served-byte equality via `serve_stdio`),
S12 R1 static scan over `src/serve*.c`, `src/base64.c`, `src/rvexec.c`,
`gen/assets.c`, `test/servetool.c` and `test/disctool.c`, the dash scan (0
U+2013 or U+2014 outside `design/DESIGN.md`), review regressions, domain
regressions (`build/fronttool`) and path regressions (`build/pathtool`), with
0 failures.

The S12 slice (`Q-S12-1` to `Q-S12-4` all (a), A1, R1) adds the native
HTTP/1.1 + x402 v2 server and machine-readable discovery and funding manifests
outside `CHECKER_FILES` (leaving `CHECKER_HASH` unchanged at
`981bab1a54b2c028d2ce7f2deb60781c5ae6a829199d61c0f7aec844a0a62dc6`):
`TxnApplyRequest.dry_run` in `src/db/txn.{h,c}`, `src/rvexec.{h,c}` (extracted
from `test/rvtool.c`), `src/base64.{h,c}`, `src/assets.h`, `gen/assets.c`,
`src/serve_cfg.{h,c}`, `src/serve_net.{h,c}`, `src/serve.{h,c}`, `CMD_SERVE`
in `src/main.c`, version `0.12.0` in `src/mcp.c` and `test/mcptool.c`,
`server.json`, `docs/openapi.yaml`, `docs/SERVE.md`, `docs/serve.example.json`,
`llms.txt`, `.well-known/ai-donate.json`, `funding.json` (no repo
`.github/FUNDING.yml`), `test/servetool.c` (`build/servetool`),
`test/disctool.c` (`build/disctool`), 20 `--stdio` fixtures in `test/serve/`,
and `Makefile` (18 Clang targets) plus `test/gate.sh` S12 rows.

The S11 slice (`4e0fb59`, `Q-S11-1` to `Q-S11-4` all (a), A1, R1) adds the M3 agent
documentation and reproducible offline token comparison outside `CHECKER_FILES`
(leaving `CHECKER_HASH` unchanged at
`981bab1a54b2c028d2ce7f2deb60781c5ae6a829199d61c0f7aec844a0a62dc6`):
`SKILL.md` with YAML front matter (`name: graft-lang`, `description`), 4
required sections and 5 graded guest-mode examples (`examples/skill/g1.lang`
to `g5.lang`), `test/skilltool.c` (`build/skilltool`), final `AGENTS.md`,
final `README.md` when-to decision table, `test/tokcount.c` (`build/tokcount`),
10 static baselines (`test/baseline/g1..g5.{py,rs}`, verified one-time with
`Python 3.15.2`, `rustc 1.96.0-nightly` and `rustfmt 1.9.0-nightly` with 0
warnings and matching outputs), `docs/TOKENS.md`, and `Makefile` (16 Clang
targets) plus `test/gate.sh` S11 rows.

The S10 slice (`8345e39`, `Q-S10-1` to `Q-S10-4` all (a), A1, R1) adds the M3 agent CLI
surface outside `CHECKER_FILES` (leaving `CHECKER_HASH` unchanged):
`src/fmt.{h,c}` (canonical AST printer with iterative left-spine output,
minimal parens L0 to L5, merged binders/fields, comment stripping and isolated
scratch-arena AST round-trip self-verification) wired to `langc [--kit] fmt
[--check] PROG`; `src/check_json.{h,c}` and `docs/CHECK-JSON.md`
(`graft-check-v1` schema with `parsed`/`typed`/`laws` counts, `line`/`col`
recovery, 56-code strictly sorted hint table plus fallback, stderr kept) wired
to `langc [--kit] check --json PROG`; `src/jsonin.{h,c}` (strict integer-only
RFC 8259 parser, depth 32, duplicate-key and UTF-8 refusal) and `src/mcp.{h,c}`
(read-only stdio NDJSON JSON-RPC 2.0 server, `SIGPIPE` ignored, default
`graft.db`, `DB_OPEN_READ` per call, 1 MiB line/source cap, 64 MiB arena, 16
MiB query cap, MCP `2025-11-25`..`2024-11-05`, 7 read-only tools) wired to
`langc [--kit] [--db DB] mcp`; and `test/fmttool.c` (`build/fmttool`) plus
`test/mcptool.c` (`build/mcptool`) integrated into `Makefile` (14 Clang
targets) and `test/gate.sh` with extended R1 static scans.

The S9 slice (`617497b`, `Q-S1-8 (a)`, `Q-S9-1` to `Q-S9-4` all (a), R1) adds the
chain-agnostic Constantinople EVM anchor proof-form backend `src/evm.{c,h}`
and `src/base/keccak.{c,h}` (two-pass assembler, 493-byte creation image with
runtime offset 82 and 411-byte runtime, slots 0..2 for root/owner/count, name
map `keccak256(key . uint256(3))`, strict ABI `anchor(bytes32,bytes32,
bytes32[3][])` with 1..64 row cap and views `root()`/`count()`/`owner()`/
`nameHash(bytes32)`, `LOG2 Anchored`, total `GraftError(uint256)` codes 1..5,
closed Constantinople opcode allowlist with no `PUSH0`, static `PUSH2` jumps),
wires `langc [--kit] build PROG --evm -o OUT` in `src/main.c` via sibling temp
file `.graft-evm.XXXXXX` plus rename preserving existing `OUT` on refusal
(refusing `--evm` with `--wasm`, `--esm`, `--riscv`, `--runtime` or `--txn` as
`USAGE` exit 2, keeping `CHECKER_FILES` untouched), implements
`test/evmtool.c` (`build/evmtool`: independent static verifier, 256-bit
in-process subset interpreter, selector/Keccak/byte pins, bad bytecode rows,
`calldata TXN` and `txn-run` over `graft-lang/txn/v1`), adds `build/evmtool`
and its `check-clang` row in `Makefile`, and extends `test/gate.sh` with the
S9 CLI/emission/suite/bad/txn/geth-differential rows and R1 static scans over
`src/evm.c` and `src/base/keccak.c`.

The S8 slice (`cba72f3`, `Q-S1-7 (a)`, `Q-S8-1` to `Q-S8-4` all (a), R1) adds the SP1
v6.3.1 RV64IM ELF64 proof-form backend `src/riscv.{c,h}` (ported and adapted
from `notary-lang` with `DIV` by 0 returning the dividend matching Wasm/ESM,
`MOD` by 0 returning 0, Wasm static heap policy, `GRAFT` `PT_NOTE` `namesz` 6
entry table, six pinned SP1 syscalls and fixed 16-byte `[status u64, value
u64]` SHA-256 public-value commitment epilogue), wires `langc [--kit] build
PROG --riscv -o OUT` in `src/main.c` using sibling temp file
`.graft-riscv.XXXXXX` plus rename so refused builds keep any existing `OUT`
(refusing `--riscv` with `--wasm`, `--esm`, `--runtime` or `--txn` as typed
`USAGE` faults, keeping `CHECKER_FILES` untouched), ports and adapts
`test/rvtool.c`, `test/rvchecktool.c` and `test/rvcheck/expect.txt` (63 mutated
ELF rows updated for D1 offset shift and `GRAFT` note plus 8 CLI/file rows = 71
bad rows, 28 in-process + 2 `--cli` checks, 2 byte pins), adds
`examples/zkcore.lang` (listed in `examples/kit.txt`; 7 entries exercising
prime-modulus hash folding, signed-offset `top_k` with tie-break and off-`phi`
/ on-`phi` fill boundary checks across 1510 grid cases) plus refusal
`test/ir/zkloop.lang`, adds `build/rvtool` and `build/rvchecktool` and their
`check-clang` rows to `Makefile`, and extends `test/gate.sh` to the 37-module
3842-case four-way differential grid and R1 static scan over `src/riscv.c`.

The S7 slice (`479819a`, `Q-S7-1` to `Q-S7-4` all (a), R1 / E-1, R1 / E-2, M4, M6) adds
explicit `--wasm` and `--esm` on `langc build` (refusing `--wasm` + `--esm`,
`--esm` + `--runtime` and `build --txn` with typed `USAGE` faults), ports and
adapts `src/esm.{c,h}`, `test/esmtool.c`, `test/run-esm.mjs` and the 13 bad
rows in `test/esm/bad/` from `notary-lang` (`bbb7b39`) with Wasm-parity `Flag`
ABI (`[status, value]` BigInt arrays for Flag entries, one BigInt otherwise),
total `nl_div` (`d === 0n ? x : x / d`) and `nl_mod`
(`d === 0n ? 0n : x % d`), `nl_load` (`?? 0n`) and bound-checked `nl_store`,
adds dry-run / `txn_hook` support and `STORE_KIND_TXN` (`"txn"`) to
`src/db/store.{c,h}`, adds `src/db/txn.{c,h}` under `src/db/` implementing
deterministic `graft-lang/txn/v1` JSON writing via `store_json*`, total
integer-only JSON parsing, and full model-free re-derive atomic application
(`txn_apply_run`), wires `langc [--kit] rewrite ... --txn OUT` and `langc
[--kit] apply-txn DB TXN` in `src/main.c` and `src/model/rewrite.{c,h}`
(keeping `CHECKER_FILES` unchanged), adds 34 C checks in `test/modeltool.c`
(143 total checks, 0 failed), and extends `test/gate.sh` with `--wasm` parity,
13 ESM bad rows, 36-module 3-way differential testing and store rows 26 to 29.

The S6 slice (`012fd9c`, `Q-S6-1` to `Q-S6-4` all (a), defaults D1 to D3, M4, M5) adds
`meaningCode`, `embedMeaning`, `muRange` and `rewriteMeaning` to
`domain/domain.lang` (moving `CHECKER_HASH`, verified by gate rows 11 and 12),
adds the guest L1 to L5 laws suite `examples/laws-s6.lang` and unproved L5
refusal rows (`test/check/s6-unproved-equiv.lang` `PATH_END`,
`test/check/s6-axiom-equiv.lang` `REFUSE_AXIOM`), adds `defs.kind = 'equiv'`
classification by checked type shape (`Path Code a b`, `Equiv A B`, `ua`/`Glue`
type paths) across `src/db/store.c`, `src/db/export.c` and `src/db/query.c`,
adds `STORE_KIND_LAW` (`"law"`), `checks.kind = 'law'` rows under
`CHECKER_HASH`, integer-only host `store_topk_vectors` (score desc, hash asc,
name asc), `store_lookup_name`, `store_ns_dependents` and atomic `store_rewrite`
with in-transaction target and codebase root re-verification in
`src/db/store.{c,h}`,
exposes `apply_splice` in `src/model/apply.{c,h}`, adds
`model_embed_machine_missing` in `src/model/bind.{c,h}`, implements
`model_rewrite_run` in `src/model/rewrite.{c,h}` (outside `CHECKER_FILES`),
wires `langc [--kit] rewrite DB FILE --query NAME --k N` plus apply and embed
flags in `src/main.c`, and gates all rewrite, rollback, law and static scan
paths via `build/modeltool` (109 checks, 0 failed), `build/storetool` and gate
store rows 21 to 25.

The S5 slice (`9b76190`, `Q-S5-1 (a)`, M1, M2, M3, M7) pins `models/coderankembed.prompt`
(59 bytes) and `models/fastapply.prompt` (596 bytes) with hashes in `PIN`,
adds `src/model/` outside `CHECKER_FILES` (`model.{c,h}`, `http.{c,h}`,
`embed.{c,h}`, `apply.{c,h}`, `bind.{c,h}`), extends `src/db/store.{c,h}` with
`store_vector_put`/`store_vector_get`/`store_add_vectors`, adds optional
read-only `Machine.embed_lookup` in `src/front/core.h` and `src/front/eval.c`
(kept NULL in `check_program`), wires `langc add --embed-url`, `langc eval
--db` and `langc apply` in `src/main.c`, and gates all transport, JSON,
quantization, tag, L2 boundary, FK, pre-transaction refusal and L1 lookup paths via
`build/modeltool` (81 deterministic fault-injected checks, zero network) and
gate rows 17 to 20.

S5 review adds seven C checks on Darwin (six on hosts without
`SO_NOSIGPIPE`): truncated JSON objects must be refused by both adapters,
IPv6 request hosts must be bracketed, SIGPIPE setup failures must close the
socket before sending, and apply JSON must preserve embedded NUL bytes.
Each defect was reproduced before its fix. The full `make check` gate was
rerun after the fixes.

The S4 slice (`93678b2`, `Q-S4-1 (a)` and `Q-S4-2 (a)`) prunes the five unused pontoon
checks kept under `Q-S2-6 (a)` (`REFUSE_LAW` + `sealed`/`law`, `REFUSE_SIG`
tables while keeping the Orbit/DAO splice, `state`/`history` `REFUSE_STATE`/
`REFUSE_HISTORY_WRITE`, and `Map K V` `OP_KMAP*`/`REFUSE_MAP`) without
weakening Cubical TT, R1 no-trap, cofamily/cocell `REFUSE_CELL` or S3 store
invariants, and implements the model-free `graft-lang` base signature in
`domain/domain.lang`, `src/front/` and `src/db/export.c`: guest `Real`
(exact signed `i64`, no float), guest `Vec` (768 x `int16` packed as 192
`u64` words), total set proofs `realIsSet` and `vecIsSet`, `Code` extended
with `codeAtom` and `codeNorm` (`codeAssoc` = `refl`), `Meaning`/`mu`,
`embed` (deterministic SHA-256 M1 stub over assoc-normal-form tokens), exact
`sim` (`|sim| <= 768 * 2^30`), `Codebase`/`range : Codebase -> FreeMon Code`,
statically bounded `TopK : Size -> Type 0` and `top_k`/`retrieve` with
SHA-256 hash tie-break, `apply` (M2 checked candidate + deterministic splice
fallback with L2 boundary slices `codeOn`/`codeOff`), cubical `hcomp` filler
`applyFill`, `compPath`/`compPathAssoc`, and pure model-free `rewrite`.
Verified by `examples/base-signature.lang`, `examples/sim-bounds.lang`,
`examples/codebase.lang`, 6 S4 refusal tests (`s4-*.lang`), 18 new eval rows,
`test/ir/base-sim.lang`, `test/fronttool.c` S4 round-trips and store row 16
(`export` -> `add` identical hashes for both guest and kit S4 programs).

S4 review also covers zero-limit rewrites, preservation of unselected
entries and duplicate multiplicity. Exact `realBits` and `vecBits` literal
syntax preserves large scores and nonuniform vectors during export and
re-import, including normalized proof types.

The S3 slice (`eabca38`, `Q-S3-1 (a)` and `Q-S3-2 (a)`) links vendored SQLite `3.54.1`
into `build/langc` and `build/storetool`, shares the verbatim 6-table schema
in `src/db/schema.h` between `src/db/db.c` and `probe/sqlite-probe.c`, adds
domain-tagged SHA-256 hashing (`src/base/sha256.{c,h}`, tags
`graft-lang/def/v1`, `graft-lang/checker/v1`, `graft-lang/root/v1`),
canonical tree encoding and reference mapping (`src/db/tree.{c,h}`),
generated `build/checker_hash.h` (`src/db/checkerhashtool.c`), typed total
`DbFault` (`Ok`, `Busy`, `Full`, `Corrupt`) with zero `abort`/`exit`/`assert`
in `src/db/`, atomic `add` and 1-row metadata `rename` (`src/db/store.{c,h}`),
multi-namespace `export` (`src/db/export.{c,h}`), all 8 read queries
(`src/db/query.{c,h}`), positional CLI verbs in `src/main.c`, and 15 store
gate checks (`test/storetool.c`, `test/db/*.lang`, `test/gate.sh`) covering
FIPS 180-4 SHA-256 vectors and empty root hash, alpha/comment invariance,
FK/CHECK/`equiv`/1536-byte vector constraints, static R1 scan, multi-namespace
`export` -> `add` identical hashes and dependency order, idempotent `add`,
1-row metadata `rename` (exact 2-change count and 4 fault refusals),
transitive same-type dependent rehash with 0 checker calls and namespace
isolation, type-change refusal + rollback + atomic all-dependents update,
type-alias breakage re-check + rollback, `checker_hash` list/header match and
1-byte sensitivity, `checker_hash` invalidation forcing re-check, `Corrupt`/
`Full`/`Busy`/trigger-blocked `txlog` negative controls, all 8 query kinds
plus faults, and the S3 review regressions (soundness re-check on dependent,
indexed and R1 updates, hash-swap rehash, typed-only check copy, alias
re-check, canonical elim/fold/LEB/depth checks, export round-trip over
Prod/Option/PLAM/hcomp/fresh binders, and CLI edge-case guards).

The S2 slice (`fb52e86`, `graft-lang-work/s2/S2-review-gate.log` and
`S2-gate.log`) ports the Cubical TT kernel and R1 no-trap checker (removing
kit trap sites T-1 to T-10) from `notary-lang` commit `1bcab14` (`Q-S2-1`
to `Q-S2-6`), adds `def symm` over `sym` (`Q-S2-3 (a)`), adds `div-s.wat`
(`0x7F`) to `test/notrap/bad/`, reconciles `docs/PLAN.md` section 7 with
the kernel surface syntax, and upgrades the domain baseline in
`domain/domain.lang` (`Kind`, `Entry`, `Addr`/`AddrRegion`, `Code` cell
with `codeAssoc` and `codeSquash`, and `Hits (bound)`) with positive and
refusal coverage (`examples/codebase.lang`, `examples/equality.lang`,
`test/check/codebase-path-end.lang`, `test/check/hits-bound.lang`,
`test/check/domain-name.lang`). `probe/sqlite-probe.c` is untouched and
`make probe-sqlite` stays green.

The S0 seed review (commit `4dba639`, `graft-lang-work/s0/seed-gate.log`)
verified the unmodified `tcc-wasm` kit from `lang-template` (`5265a2a`) at
10 examples, 9 parse refusals, 19 check refusals, 32 evals, 10 IR
lowerings, 13 validated Wasm modules, 813 differential cases with 0
mismatches, review regressions and domain regressions.

The S1 slice adds the SQLite `3.54.1` amalgamation probe
(`probe/sqlite-probe.c`, wired into `Makefile` and `test/gate.sh`), the
host capability probe (`probe/CAPABILITY.md`, logged in
`graft-lang-work/s1/probe/probe.log`), and the same-shape domain baseline
(`domain/domain.lang`, `examples/codebase.lang`, `examples/algebra.lang`,
`examples/laws.lang`, `test/eval/expect.txt`, `test/check/domain-name.lang`,
`test/ir/spine.lang`, `test/ir/tree.lang`, `test/review.sh` and
`test/gate.sh`). The SQLite probe checks round-trip writes and reads across
all 6 tables (`defs`, `refs`, `names`, `checks` with `checker_hash`,
`vectors`, `txlog`) and reopen persistence of `user_version = 1` and
`foreign_keys = 1`. Negative controls cover short hashes, text hashes, text
type hashes, dangling foreign keys on `checks` and `vectors`, short
`checker_hash` and short `vec` blobs. Language refusals cover
`test/parse/expect.txt` (9 cases), `test/check/expect.txt` (19 cases,
including `domain-name.lang` on `entryWeight`), `test/ir/closure.lang`
(`REFUSE_RUNTIME_CLOSURE`) and `test/ir/tree.lang` (`REFUSE_RUNTIME_TREE`
on `Code`). All gate counts match the S0 seed baseline (`graft-lang-work/s1/S1-gate.log`).
