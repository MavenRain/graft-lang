# graft-lang

graft-lang is a cubical type theory domain-specific language for codebase
rewriting with a stored embedding model (`embed`) and a checked fast apply
model (`apply` as `hcomp`). The compiler refuses every program that can cause
a runtime error or trap (rule R1). A codebase is a single SQLite database of
typed, checked definitions keyed by canonical syntax tree SHA-256 hash. Text
files are an input format and an export view.

It comes from lang-template with the tcc-wasm host (TinyCC). Status: M0
complete (slices S0 to S2), M1 complete (slices S3 to S6: SQLite `3.54.1`
codebase database `graft.db`, SHA-256 content hashing, atomic `add`/`rename`/
`export`/`rewrite` and 8-kind `query` CLI, base signature `Code`, `Codebase`,
`Meaning`, `Vec`, `Real`, `mu`, `meaningCode`, `muRange`, `embed`, `sim`,
`top_k`, `range`, `retrieve`, `apply`, `compPath`, `rewrite` and
`rewriteMeaning`, host models CodeRankEmbed Q8_0 and FastApply-1.5B Q8_0 over
fault-injected plain-HTTP Ollama shims with pinned templates in `models/`, and
the L1 to L5 cubical laws regression suite in `examples/laws-s6.lang`), M2
complete (slices S7 to S9: T1 run targets `--wasm` no-trap, `--esm` no-`throw`
JS ES module and `--txn` / `apply-txn` deterministic `graft-lang/txn/v1` JSON
transactions; T2 proof form `--riscv` static RV64IM ELF64 for SP1 v6.3.1 with
`build/rvtool`, `examples/zkcore.lang` and a 4-way differential gate; and T2
proof form `--evm` chain-agnostic Constantinople EVM anchor bytecode with
`build/evmtool` verifier, in-process interpreter and `txn/v1` calldata
bridge), and M3 complete (slices S10 to S13; S10 agent CLI: `langc fmt
[--check]`, `langc check --json` with `docs/CHECK-JSON.md`, and read-only
stdio JSON-RPC 2.0 `langc [--db DB] mcp` server with 7 tools; S11 agent docs
and offline token comparison: `SKILL.md` with 5 graded verified examples,
final `AGENTS.md`, final `README.md` decision table, and reproducible
`docs/TOKENS.md` against Python and Rust; S12 discovery and x402 v2 payment
manifests: native `langc [--db DB] serve` with 4 free embedded GET routes and
3 paid POST routes `/v1/verify-txn`, `/v1/check-laws` and `/v1/replay-apply`
(a deterministic re-execution check, not a cryptographic proof),
`server.json`, `docs/openapi.yaml`, `docs/SERVE.md`,
`docs/serve.example.json`, `llms.txt`, `.well-known/ai-donate.json`, and
`funding.json`, version `0.12.0` everywhere, no repo `.github/FUNDING.yml`
because account-wide `MavenRain/.github/FUNDING.yml` applies; S13 close and
full gate audit). The M0 to M3 plan is closed. `docs/PLAN.md` holds the
rulings, readings, slices, and the ruled questions (none open).

## When to use graft-lang

| Task | Use graft-lang | Use instead |
|---|---|---|
| Codebase rewriting that must not trap or crash at run time | Yes | - |
| Checked cubical `Path` laws (L1 `embed` invariance, L2 `apply` boundaries, L3 `mu` morphism, L4 `compPath`, L5 equivalences) | Yes | - |
| Agent retrieval and atomic code changes over a content-addressed SQLite codebase DB (`add`, `query`, `rewrite`, `apply-txn`, `mcp`) | Yes | - |
| One source compiled to Wasm (`--wasm`), no-`throw` JS ES module (`--esm`), JSON transaction (`--txn`), SP1 RISC-V zkVM ELF (`--riscv`), and EVM anchor bytecode (`--evm`) | Yes | - |
| Fast-apply model edits guarded by deterministic boundary checks and splice fallback (`apply` as `hcomp`) | Yes | - |
| Quick ad-hoc scripts where a runtime exception is acceptable | No | Python |
| General systems programming, networking, or raw file and OS IO | No | Rust or C |
| Unbounded loops or general non-structural recursion | No | Rust, C, or Python; graft-lang allows structural recursion (`fold` / `elim`) only |
| Floating-point math or dense ML training | No | Python or Rust; graft-lang uses exact integer fixed-point `Vec` and `Real` only |
| Free-form text edits to foreign repositories outside `graft.db` | No | Host editor or Python/Rust scripts; v1 `Code` covers `graft-lang` definitions only (`Q-S1-1 (a)`) |
| Interactive user interfaces | No | A front-end language calling the compiled `--esm` or `--wasm` module |

## Agent discovery and documentation

- `SKILL.md`: Agent Skills guide (`name` and `description` YAML front matter)
  with 5 graded examples in `examples/skill/g1.lang` to `g5.lang`, checked
  verbatim by `build/skilltool` and replayed by `test/gate.sh`.
- `AGENTS.md`: coding-agent workflow, full CLI and MCP tool reference, R1 and
  TinyCC/Clang rules, and funding pointer (`Q-S1-9 (a)`).
- `docs/CHECK-JSON.md`: `graft-check-v1` schema for `langc check --json`.
- `docs/TOKENS.md`: offline token-count comparison against static Python and
  Rust baselines (`test/baseline/`), reproduced byte for byte by
  `build/tokcount` in `test/gate.sh`.
- `docs/SERVE.md`, `docs/openapi.yaml`, `docs/serve.example.json`: HTTP/1.1 +
  x402 v2 server documentation, OpenAPI 3.1.0 description, and Base Sepolia
  placeholder configuration (`build/servetool` and `build/disctool`).
- `server.json`, `llms.txt`, `.well-known/ai-donate.json`, `funding.json`:
  machine-readable MCP registry, LLM index, and placeholder funding manifests
  (version `0.12.0`; account-wide `MavenRain/.github/FUNDING.yml` applies).

## Files

- `design/DESIGN.md`: the request, verbatim. It is the only source of the core
  types and core operations.
- `docs/PLAN.md`: the 53 rulings (`Q-S1-1` to `Q-S13-3`), readings M1 to M7,
  slices, and the ruled questions (none open).
- `SPEC.md`: the language specification.
- `SKILL.md` and `AGENTS.md`: the Agent Skills guide (5 graded examples) and
  coding-agent instructions.
- `docs/CHECK-JSON.md`, `docs/TOKENS.md`, `docs/SERVE.md`, `docs/openapi.yaml`,
  and `docs/serve.example.json`: JSON checker schema, offline token-count
  comparison, x402 server guide, OpenAPI 3.1.0 spec, and placeholder config.
- `server.json`, `llms.txt`, `.well-known/ai-donate.json`, and `funding.json`:
  discovery and placeholder funding manifests (version `0.12.0`).
- `examples/` and `examples/skill/`: 34 language examples and 5 graded
  `SKILL.md` programs.
- `test/baseline/`: static Python and Rust baselines for `docs/TOKENS.md`.
- `models/`: pinned prompt templates for CodeRankEmbed Q8_0 and FastApply-1.5B
  Q8_0 (SHA-256 hashes in `PIN`).
- `formers/FORMERS.md` and `formers/tcc-wasm.md`: type formers and host
  realization status.
- `probe/CAPABILITY.md`: host capability probe.
- `docs/STATUS.md`, `docs/VALIDATION.md`, and `PIN`: build status, gate
  results, and pinned toolchain versions.
- `docs/host/README.md` and `domain/README.md`: host kit build guide and
  cubical prelude plus S4 base signature notes.
