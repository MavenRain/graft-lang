# Validation

Date: 2026-12-09. TinyCC: `0.9.28rc 2026-09-04 mob@0fb54300` (AArch64
Darwin), Node `v23.10.0`, `wasm-validate` `1.0.39`, `wasm-objdump`
`1.0.39`, `wat2wasm` `1.0.39`, SQLite amalgamation `3.54.1`. Host
executable: `build/langc` on S1 commit `6613505` with slice S2 changes on
disk.

`make check` passes (review run: `graft-lang-work/s2/S2-review-gate.log`;
initial run: `graft-lang-work/s2/S2-gate.log`): it builds
`build/langc`, `build/fronttool`, `build/pathtool`, `build/notraptool` and
`build/probe/sqlite-probe` with TinyCC (`-std=c99 -Wall -Werror`), runs
Clang syntax and warning checks (`-std=c99 -Wall -Wextra -Wswitch-enum
-Werror`) across all five targets, and runs `test/gate.sh`,
`test/review.sh`, `build/fronttool` and `build/pathtool`. Counts: 32
examples (0 failed), 17 parse refusals, 173 check refusals, 10 kit-only
refusals, 1 time hint, 113 evals, 1 build check, 32 IR lowerings, 6 IR
refusals, 2 golden IR lowerings, 4 notrap module checks, 10 notrap bad rows
(including unguarded `div_u`/`rem_u` and `i64.div_s` `0x7F`), 12 spine
evals, 35 validated and `notraptool`-clean Wasm modules, 2333 differential
cases with 0 mismatches and 0 traps, the SQLite `3.54.1` probe
(`user_version 1`, `tables 6`, `defs 1`, `foreign_keys 1`), the dash scan
(0 U+2013 or U+2014 outside `design/DESIGN.md`), review regressions, domain
regressions (`build/fronttool`) and path regressions (`build/pathtool`),
with 0 failures. The review restores the seven shared-expression eval
rows in `examples/entries.lang` using checked arithmetic. The Wasm grid
also exercises these entries. `Flag` entry results require Wasm
multi-value; MVP-only validation correctly refuses those modules.

The S2 slice ports the Cubical TT kernel and R1 no-trap checker (removing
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
