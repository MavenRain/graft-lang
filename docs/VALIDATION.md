# Validation

Date: 2026-12-09. TinyCC: `0.9.28rc 2026-09-04 mob@0fb54300` (AArch64
Darwin), Node `v23.10.0`, `wasm-validate` `1.0.39`, `wasm-objdump`
`1.0.39`, `wat2wasm` `1.0.39`, SQLite amalgamation `3.54.1`. Host
executable: `build/langc` on S2 commit `fb52e86` with slice S3 changes on
disk.

`make clean && make check` passes (`graft-lang-work/s3/S3-gate.log`): it
builds `build/langc`, `build/fronttool`, `build/pathtool`, `build/notraptool`,
`build/storetool`, `build/checkerhashtool`, `build/checker_hash.h` and
`build/probe/sqlite-probe` with TinyCC (`-std=c99 -Wall -Werror`), runs
Clang syntax and warning checks (`-std=c99 -Wall -Wextra -Wswitch-enum
-Werror`) across all seven targets, and runs `test/gate.sh`, `test/review.sh`,
`build/fronttool` and `build/pathtool`. Counts: 32 examples (0 failed), 17
parse refusals, 173 check refusals, 10 kit-only refusals, 1 time hint, 113
evals, 1 build check, 32 IR lowerings, 6 IR refusals, 2 golden IR lowerings,
4 notrap module checks, 10 notrap bad rows (including unguarded
`div_u`/`rem_u` and `i64.div_s` `0x7F`), 12 spine evals, 35 validated and
`notraptool`-clean Wasm modules, 2333 differential cases with 0 mismatches
and 0 traps, the SQLite `3.54.1` probe (`user_version 1`, `tables 6`,
`defs 1`, `foreign_keys 1`), 15 S3 store checks, the dash scan (0 U+2013 or
U+2014 outside `design/DESIGN.md`), review regressions, domain regressions
(`build/fronttool`) and path regressions (`build/pathtool`), with 0 failures.

The S3 slice (`Q-S3-1 (a)` and `Q-S3-2 (a)`) links vendored SQLite `3.54.1`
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
