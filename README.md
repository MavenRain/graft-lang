# graft-lang

graft-lang is a cubical type theory domain-specific language for codebase
rewriting with an embedding model and a fast apply model (`hcomp`). The
compiler refuses each program that can cause a runtime error or a trap. A
codebase is one SQLite database of typed, checked definitions. Each
definition has the hash of its syntax tree as its key. Text files are an
input format and an export view.

It comes from lang-template with the tcc-wasm host (TinyCC). Status: M0
complete (slices S0 to S2), M1 complete (slices S3 to S6: SQLite `3.54.1`
codebase database `graft.db`, SHA-256 content hashing, atomic `add`/`rename`/
`export`/`rewrite` and 8-kind `query` CLI, base signature `Code`, `Codebase`,
`Meaning`, `Vec`, `Real`, `mu`, `meaningCode`, `muRange`, `embed`, `sim`,
`top_k`, `range`, `retrieve`, `apply`, `compPath`, `rewrite` and
`rewriteMeaning`, host models CodeRankEmbed Q8_0 and FastApply-1.5B Q8_0 over
fault-injected plain-HTTP Ollama shims with pinned templates in `models/`, and
the L1 to L5 cubical laws regression suite in `examples/laws-s6.lang`), and M2
complete (slices S7 to S9: T1 run targets `--wasm` no-trap, `--esm` no-`throw`
JS ES module and `--txn` / `apply-txn` deterministic `graft-lang/txn/v1` JSON
transactions; T2 proof form `--riscv` static RV64IM ELF64 for SP1 v6.3.1 with
`build/rvtool`, `examples/zkcore.lang` and a 4-way differential gate; and T2
proof form `--evm` chain-agnostic Constantinople EVM anchor bytecode with
`build/evmtool` verifier, in-process interpreter and `txn/v1` calldata
bridge), and M3 slice S10 complete (agent CLI: `langc fmt [--check]`, `langc
check --json` with `docs/CHECK-JSON.md`, and read-only stdio JSON-RPC 2.0
`langc [--db DB] mcp` server with 7 read-only tools). Slice S11 (`SKILL.md`,
final `AGENTS.md`, final `README.md` when-to table, `docs/TOKENS.md`) comes
next. `docs/PLAN.md` holds the rulings, the readings, the slices and the open
questions.

## When to use graft-lang (draft)

| Use it when | Use something else when |
|---|---|
| A codebase rewrite must not fail or trap at run time | Quick scripts where a crash is acceptable (Python) |
| One source must give Wasm, a JS ES module, a JSON transaction, a RISC-V zkVM ELF or EVM anchor bytecode | General systems code (Rust, C) |
| Agents retrieve and apply code changes and must see only checked database states | The code is not in the graft-lang database |
| An apply step must obey checked cubical boundary laws even when a model fails | Free-form text edits with no boundary check |

## Files

- `design/DESIGN.md`: the request, verbatim. It is the only source of the
  core types and the core operations.
- `docs/PLAN.md`: the rulings, the readings, the slices and the open
  questions.
- `AGENTS.md`: how an agent uses the language (draft).
- `SPEC.md`: the specification (draft at slice S10).
- `docs/CHECK-JSON.md`: the `graft-check-v1` schema for `langc check --json`.
- `models/`: pinned prompt templates for CodeRankEmbed Q8_0 and FastApply-1.5B
  Q8_0 (SHA-256 hashes in `PIN`).
- `formers/FORMERS.md`: the type formers. `formers/tcc-wasm.md` gives their
  status on the tcc-wasm host.
- `probe/CAPABILITY.md`: the host probe.
- `docs/STATUS.md` and `docs/VALIDATION.md`: the status and the gate results.
- `docs/host/README.md`: how to build and test the host kit;
  `domain/README.md` documents the cubical prelude and S4 base signature.
