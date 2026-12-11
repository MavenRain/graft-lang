# AGENTS.md

These are the instructions for a coding agent that works in this repository.

## Routing rule

Use graft-lang when a task needs codebase rewriting that cannot trap at run
time, checked cubical `Path` laws (L1 to L5, `apply` as `hcomp`), a SQLite
content-addressed codebase database, or one source compiled to WebAssembly
(`--wasm`), a no-`throw` JS ES module (`--esm`), a deterministic JSON
transaction (`--txn` / `apply-txn`), a SP1 v6.3.1 RISC-V zkVM ELF64
(`--riscv`), or chain-agnostic EVM anchor bytecode (`--evm`).

Use another language for quick scripts (Python), general systems code or raw
IO (Rust or C), floating-point computation (Python or Rust), unbounded loops,
or user interfaces. `README.md` has the decision table. `SKILL.md` has five
graded examples with exact command output.

## The loop

Build the compiler once with `make build`. Then do these steps for each change:

1. Do not scan text exports to understand a database codebase. Query the
   SQLite database with `build/langc query` or over stdio with
   `build/langc [--db DB] mcp`.
2. Format source files to canonical form with `build/langc fmt PROG` and write
   the output back to `PROG`. `build/langc fmt --check PROG` exits 0 only when
   `PROG` is canonical (`fmt` strips `--` comments).
3. Run `build/langc check --json PROG`. Read the single `graft-check-v1` JSON
   line on stdout (`docs/CHECK-JSON.md`).
4. If `ok` is `false`, inspect `diagnostics[0]` (`code`, `def`, `line`, `col`,
   `message`, `hint`), apply the repair named in `hint`, and return to step 2.
5. If `ok` is `true`, evaluate with `build/langc eval PROG NAME`, commit or
   rewrite atomically in SQLite (`add`, `rename`, `rewrite`, `apply-txn`), or
   compile targets with `build/langc build PROG [--wasm | --esm | --riscv |
   --evm] -o OUT`.

## Commands

`sh test/gate.sh` requires `node`, `rg`, `wasm-validate`, `wasm-objdump`, and
`wat2wasm` (geth `evm` is optional and skips cleanly if absent).

Build and gate:

- `make build`: builds `build/langc`, `build/fronttool`, `build/pathtool`,
  `build/notraptool`, `build/esmtool`, `build/rvtool`, `build/rvchecktool`,
  `build/evmtool`, `build/storetool`, `build/modeltool`, `build/fmttool`,
  `build/mcptool`, `build/skilltool`, `build/tokcount`, `build/servetool`,
  `build/disctool`, and `build/checker_hash.h` with TinyCC.
- `make check-clang`: checks all 18 C targets with `-std=c99 -Wall -Wextra
  -Wswitch-enum -Werror`.
- `make check`: builds all tools, runs `make check-clang`, `sh test/gate.sh`,
  `sh test/review.sh`, `build/fronttool`, and `build/pathtool`.
- `build/skilltool SKILL.md examples/skill`: verifies front matter, sections,
  absence of dashes, and byte-exact equality of all 5 program blocks in
  `SKILL.md`.
- `build/tokcount examples/skill test/baseline`: recomputes the offline
  token-count comparison tables of `docs/TOKENS.md`.

Compiler and database CLI:

- `build/langc [--kit] check [--json] PROG`: checks `PROG`; `--json` emits one
  `graft-check-v1` JSON line on stdout (stderr keeps standard diagnostics).
- `build/langc [--kit] fmt [--check] PROG`: prints canonical AST surface text
  or verifies canonical form (`--check`, exit 0 or 1 `FMT_DIFF`).
- `build/langc [--kit] eval [--db DB [--embed-model ID] [--embed-template PATH]] PROG NAME [ARGS...]`:
  normalizes and prints `NAME`.
- `build/langc [--kit] ir PROG` and `build/langc [--kit] abi PROG`: prints
  first-order IR or exported target ABI names.
- `build/langc [--kit] build PROG [--wasm | --esm | --riscv | --evm] -o OUT [--runtime]`:
  compiles `PROG` to the selected target (`--wasm` is the default).
- `build/langc [--kit] add DB FILE [--embed-url URL] [--embed-model ID] [--embed-template PATH]`:
  checks `FILE` and commits definitions atomically to `DB`.
- `build/langc [--kit] rename DB NS OLD NEW`: repoints one name in one
  metadata row.
- `build/langc [--kit] export DB DIR`: exports deterministic `.lang` views.
- `build/langc [--kit] query DB KIND [ARG]`: queries `name`, `hash`, `refs`,
  `dependents`, `history`, `callers`, `type`, or `find-by-signature`.
- `build/langc [--kit] apply --url URL --orig FILE --snippet FILE --phi-off N --phi-len N [--model ID] [--template PATH]`:
  calls the host fast-apply shim with L2 boundary verification and splice
  fallback.
- `build/langc [--kit] rewrite DB FILE --query NAME --k N [--apply-url URL ...] [--embed-url URL ...] [--txn OUT]`:
  runs an atomic top-`k` codebase rewrite, or emits a dry-run
  `graft-lang/txn/v1` JSON document when `--txn OUT` is passed.
- `build/langc [--kit] apply-txn DB TXN`: verifies and applies a
  `graft-lang/txn/v1` document atomically without calling any model.

MCP server (`langc mcp`):

- `build/langc [--kit] [--db DB] mcp`: serves read-only stdio NDJSON JSON-RPC
  2.0 (default `graft.db`, `DB_OPEN_READ` per call, zero disk writes, zero
  network or model calls, 1 MiB line/source cap, depth 32, 64 MiB arena, 16
  MiB query cap, MCP `2025-11-25` to `2024-11-05`).
- Methods: `initialize`, `notifications/initialized`, `ping`, `tools/list`,
  `tools/call`.
- Read-only tools (7): `check`, `fmt`, `query` (optional `arg` for `history`),
  `callers`, `dependents`, `type`, `find_by_signature`.

HTTP and x402 v2 server (`langc serve`, `docs/SERVE.md`):

- `build/langc [--kit] [--db DB] serve (--stdio | --port N) --config FILE [--log FILE]`:
  native HTTP/1.1 + x402 v2 server (`127.0.0.1` only in `--port` mode;
  `--stdio` reads one request and never calls a facilitator).
- Free `GET` routes (4, build-time embedded via `gen/assets.c`): `/llms.txt`,
  `/openapi.yaml`, `/.well-known/ai-donate.json`, `/server.json`.
- Paid `POST` routes (3, x402 v2 `PAYMENT-REQUIRED` / `PAYMENT-SIGNATURE` /
  `PAYMENT-RESPONSE`; v1 `X-PAYMENT` refused): `/v1/verify-txn` (dry run
  against `--db`; 503 before 402 when `--db` is absent), `/v1/check-laws`
  (`graft-check-v1`), and `/v1/replay-apply` (SP1 RV64IM re-execution check,
  not a cryptographic proof).

## Rules for a change

- Gate: `make check` must pass with 0 failures before a change is complete.
  Do not weaken checks or edit expected outputs to hide a regression.
- R1 (no runtime error or trap): a program that can trap must not typecheck.
  Only `domain/domain.lang` can declare a `family` or `cofamily`
  (`REFUSE_DATA`). Axioms (`REFUSE_AXIOM`) and general recursion
  (`REFUSE_REC`) are refused. Do not use `abort`, `exit`, `_Exit`, `assert`,
  `strtod`, `strtof`, `getenv`, `raise`, `float`, or `double` in shipped `src/`
  sources, `gen/assets.c`, or S11/S12 test tools (`test/gate.sh` enforces R1
  static scans over all 75 shipped `src/` files with one pinned comment
  allowance at `src/front/eval.c:1614`; `docs/VALIDATION.md` lists the 7 scan
  blocks and the 13 excluded host-side harness files).
- `CHECKER_FILES` and `CHECKER_HASH`: `Makefile` hashes `domain/domain.lang`,
  `src/db/tree.{c,h}`, and `src/front/*.{c,h}` (excluding `lower.{c,h}`). Do
  not modify those files unless the slice explicitly changes the checker or
  domain.
- C99 with TinyCC and strict Clang: `make build` compiles with TinyCC and
  `make check-clang` must produce 0 warnings across all 18 targets. Do not
  use variable-length arrays. Do not put `default:` in a `switch` over an
  enum.
- Prose and dashes: use Simplified Technical English and ASCII. Zero U+2013
  (en dash) or U+2014 (em dash) characters may exist outside
  `design/DESIGN.md`. Do not edit `design/DESIGN.md`.
- No commit or push by an agent: stage changes only when requested. A human
  makes every commit and push.

## Discovery and funding

Under rulings `Q-S1-9 (a)` and `Q-S12-3 (a)`, the repository ships version
`0.12.0` discovery and funding manifests (`server.json`, `docs/openapi.yaml`,
`docs/SERVE.md`, `docs/serve.example.json`, `llms.txt`,
`.well-known/ai-donate.json`, and `funding.json`) with Base Sepolia test
placeholders until live addresses and channels are supplied. The repository
contains no `.github/FUNDING.yml` because the account-wide
`MavenRain/.github/FUNDING.yml` covers human sponsorship.

## Files

- `src/main.c`: CLI dispatch for all 15 `langc` verbs.
- `src/front/`: lexer, parser, cubical type checker, evaluator, and IR
  lowering.
- `src/wasm.c`, `src/esm.c`, `src/riscv.c`, `src/evm.c`: target emitters.
- `src/base/`: `sha256.{c,h}` and `keccak.{c,h}`.
- `src/db/`: SQLite `3.54.1` codebase database (`schema.h`, `db`, `tree`,
  `store`, `export`, `query`, `txn`, `checkerhashtool`).
- `src/model/`: Ollama plain-HTTP transport (`http`), `embed`, `apply`,
  `bind`, and `rewrite`.
- `src/fmt.{c,h}`, `src/check_json.{c,h}`, `src/jsonin.{c,h}`, `src/mcp.{c,h}`:
  agent CLI formatter, `graft-check-v1` JSON reporter, strict integer-only
  JSON parser, and read-only stdio MCP server (version `0.12.0`).
- `src/serve.{c,h}`, `src/serve_cfg.{c,h}`, `src/serve_net.{c,h}`,
  `src/base64.{c,h}`, `src/rvexec.{c,h}`, `src/assets.h`, `gen/assets.c`:
  HTTP/1.1 + x402 v2 server, strict RFC 4648 base64, SP1 RV64IM ELF64
  emulator, and build-time asset embedder.
- `domain/domain.lang`: cubical prelude and `graft-lang` base signature.
- `models/`: pinned prompt templates for CodeRankEmbed Q8_0 and
  FastApply-1.5B-v1.0 Q8_0 (SHA-256 hashes in `PIN`).
- `examples/` and `examples/skill/`: 34 suite examples plus 5 graded `SKILL.md`
  examples (`g1.lang` to `g5.lang`).
- `test/`: `gate.sh`, `review.sh`, C test harnesses (`fronttool`, `pathtool`,
  `notraptool`, `esmtool`, `rvtool`, `rvchecktool`, `evmtool`, `storetool`,
  `modeltool`, `fmttool`, `mcptool`, `skilltool`, `tokcount`, `servetool`,
  `disctool`), `--stdio` serve fixtures (`test/serve/`), and static
  Python/Rust comparison baselines (`test/baseline/`).
- `server.json`, `llms.txt`, `.well-known/ai-donate.json`, `funding.json`,
  `docs/openapi.yaml`, `docs/SERVE.md`, `docs/serve.example.json`:
  discovery, OpenAPI 3.1.0, x402 server docs, and placeholder funding files.
- `SKILL.md`: Agent Skills guide with 5 graded verified examples.
- `SPEC.md`, `docs/PLAN.md`, `docs/CHECK-JSON.md`, `docs/TOKENS.md`,
  `docs/STATUS.md`, `docs/VALIDATION.md`: specification, rulings, JSON schema,
  reproducible token comparison, status, and validation log.
- `design/DESIGN.md`: the original request, verbatim.
