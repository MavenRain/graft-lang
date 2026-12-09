# AGENTS.md (draft, S0)

graft-lang is a cubical type theory language for codebase rewriting with an
embedding model and a fast apply model (`hcomp`). A codebase is one SQLite
file of checked definitions. Each definition has a hash key. Names point to
hashes.

Status: S0 seed. The commands below are the plan (`docs/PLAN.md` section 9).
Most are not built yet.

- Use the language when a codebase rewrite must not trap at run time and
  must give Wasm, a JS ES module, a JSON transaction, a RISC-V zkVM ELF or
  EVM anchor bytecode from one source.
- Do not read text files to learn the codebase. Query the database:
  `langc query callers|dependents|type|find-by-signature`.
- Add code with `langc add FILE`. The command checks the file and commits
  it in one transaction, or it names the definition at fault.
- Read `langc check --json` for fix hints and progress counts.
- `langc fmt` gives the one canonical form.
- The gate: `make check`.
