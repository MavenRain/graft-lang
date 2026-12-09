# Validation

Date: 2026-12-08. TinyCC: `0.9.28rc 2026-09-04 mob@0fb54300` (AArch64
Darwin), Node `v23.10.0`, `wasm-validate` `1.0.39`, `wasm-objdump`
`1.0.39`, SQLite amalgamation `3.54.1`. Host executable: `build/langc` at
seed commit `4dba639` with slice S1 changes on disk.

`make check` passes: it builds `build/langc`, `build/fronttool` and
`build/probe/sqlite-probe` with TinyCC, runs Clang syntax and warning
checks (`-std=c99 -Wall -Wextra -Wswitch-enum -Werror`), runs
`test/gate.sh`, `test/review.sh` and `build/fronttool`, and checks 10
examples, 9 parse refusals, 19 check refusals, 32 evals, 10 IR lowerings,
13 validated Wasm modules, 813 differential cases (0 mismatches), the
SQLite `3.54.1` probe (`user_version 1`, `tables 6`, `defs 1`,
`foreign_keys 1`), the dash scan, review regressions and domain regressions
with zero failures. Under `probe/guard.py`, `make check` ran in 6.929
seconds (50.9 MB peak RSS; host load average above 10).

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
