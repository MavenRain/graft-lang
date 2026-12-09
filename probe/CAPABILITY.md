# Host capability probe: tcc-wasm

Date: 2026-12-08. Host tree: `/Users/oobi/Documents/graft-lang` at seed
commit `4dba639` (tree `07bad52a6d06f44258f2a2ecfaebc68aea37f743`) with
the S1 SQLite wiring and the S1 domain baseline on disk, read only during
the probe. Driver: `build/langc` (built 2026-12-08 22:41:06, `make -q
build/langc` exit 0). Tools: TinyCC `0.9.28rc 2026-09-04 mob@0fb54300`
(AArch64 Darwin), Node `v23.10.0`, `wasm-validate` `1.0.39`,
`wasm-objdump` `1.0.39`. Other work loaded the machine during the run:
`uptime` reported load averages `15.49, 12.35, 11.55` at start (`L2`) and
`14.28, 12.24, 11.53` at end (`L455`). Each wall time below is an upper
bound.

To run the probe again: `zsh -f ~/Documents/graft-lang-work/s1/probe/probe.sh`
runs all steps and logs to `~/Documents/graft-lang-work/s1/probe/probe.log`
(cited below as `Ln`). To run one step, invoke `python3 -P probe/guard.py
--rss-mb 4096 --timeout 120 -- <command>`. Each step runs below
`probe/guard.py`, which stops a command above 4096 MB resident memory or
above 120 s wall time. The probe writes only below
`~/Documents/graft-lang-work/s1/probe/` (`in/`, `out/`, `kit/`,
`probe.log`). The largest process in the probe used 673.2 MB (step
`eval-fuel`, `L226`, `L456`). Without `eval-fuel`, the peak was 41.7 MB
(step `run1000`, `L423`, `L457`).

## Questions

Each host must answer these questions. Each answer is one numbered section
below. An answer sets the status of a former in `formers/tcc-wasm.md`.

| Question | Section | Formers |
|---|---|---|
| Which commands check a file, print a normal form, build and run? | 1 | all |
| Does the host take several files, or must the driver join them? | 2 | all |
| Which recursion does the host accept, and how does it refuse the rest? | 3 | F6, F7 |
| Which `Nat` primitives exist? Does `Nat` have an eliminator? | 4 | F6, F7 |
| How does a result leave the host? | 5 | target |
| What do check and build cost (time and resident memory) at N = 100 and N = 1000? | 6 | all |
| Can a family take a parameter? Can a constructor of such a family appear in a term? | 7 | F4, F12, F15 |
| Can a program project a Sigma? Does the kernel accept Sigma eta? | 8 | F11 |
| How does a program use equality: transport, cong, an index type? | 9 | F12, F13 |
| How does the host report an axiom? | 10 | R2 |

## 1. Commands

| Job | Command | Result |
| --- | --- | --- |
| Check | `build/langc check FILE` | `ok` and exit 0 (`L40-L43`, and each of the 10 examples in `examples/*.lang`, `L44-L83`); a refusal exits 1 with `langc: CODE: DEF: ...` |
| Print normal form | `build/langc eval FILE NAME [ARGS...]` | The normal form on stdout and exit 0 (`square 7` gives `49`, `L84-L87`); an overflow prints `trap` on stdout and `EVAL_OVERFLOW` on stderr with exit 0 (`L88-L92`); a missing argument gives `EVAL_ARGS` and exit 2 (`L93-L96`) |
| Build | `build/langc build FILE -o OUT [--runtime]` | One Wasm module and exit 0 (1366 bytes for `examples/entries.lang`, `L109-L111`, `L435`; 151 bytes for `examples/sigma.lang`, `L143-L145`, `L437`); `--runtime` writes identical bytes (`cmp` exit 0, `L121-L126`, `L436`) |
| Run | `node test/run-wasm.mjs WASM NAME [ARGS...]` | The export result on stdout and exit 0 (`square 7` gives `49`, `L127-L130`; `addPrice (2^64-1) 1` and `pick 2 4 9` print `trap`, `L131-L134`, `L139-L142`) |

- Other host commands: `build/langc ir FILE` prints the lowered first-order
  functions (2588 bytes for `examples/entries.lang`, `L97-L102`);
  `build/langc abi FILE` prints one entry name per line (10 names for
  `entries.lang`, 2 for `sigma.lang`, `L103-L108`, `L149-L153`, `L443`).
  No arguments gives `USAGE` and exit 2; the usage text lists only `check`,
  `eval`, `ir`, `abi` and `build` (`L31-L39`).
- Limits and absent commands: each command takes one program file only.
  There is no `run` verb on `build/langc`. These forms are not in the host
  and each exits 2 with `USAGE`: `check --json` (`L154-L162`), `--kit`
  (`L163-L171`), `explain` (`L172-L180`) and `sim` (`L181-L189`). There are
  no `add`, `export`, `fmt`, `query`, `mcp`, `serve`, `--esm`, `--txn`,
  `--riscv` or `--evm` flags in this kit.
- Not probed: interactive stdin, files larger than 1 MiB, and host target
  flags not yet implemented.

## 2. Several files

No. Passing two files to `build/langc check` fails with exit 2 and
`langc: USAGE: -: too many arguments` (`L190-L198`). An `import domain`
line fails with exit 1 and `PARSE_EXPECT` (`expected 'def', 'axiom' or
'family', found a name`, `L199-L202`). Domain names compiled into
`build/langc` need no import (`def k : Kind := termKind` checks `ok`,
`L207-L210`). Because rule R3 forbids forward references (`L219-L222`), a
driver that joins several files into one input must place definitions in
dependency order (earlier definitions first).

## 3. Recursion and totality

Only `fold` and `unfold` recurse (`fold` over `Nat` computes `3`,
`L265-L268`). The checker refuses every other recursive form with exit 1
and `REFUSE_REC` (kit rule R3):

- `test/check/rec.lang`: `langc: REFUSE_REC: loop: def rec is refused (rule R3); use fold or unfold` (`L211-L214`).
- `test/check/self.lang`: `langc: REFUSE_REC: loop: loop is this definition or a later one; a definition can use only earlier ones (rule R3)` (`L215-L218`).
- `test/check/later.lang`: `langc: REFUSE_REC: early: late is this definition or a later one; a definition can use only earlier ones (rule R3)` (`L219-L222`).

The evaluator also has two runtime limits that exit 1: a fuel limit of
20000000 steps (`square 4294967296` gives `langc: EVAL_FUEL: square: the
evaluation takes more than 20000000 steps` in 1.053 s and 673.2 MB,
`L223-L226`), and a nesting depth limit of 2000 (`d1000` gives `langc:
EVAL_DEPTH: d1000: the evaluation nests deeper than 2000 levels`,
`L416-L419`).

## 4. Nat

`Nat` is an unsigned 64-bit integer core type. Its primitives are `natAdd`,
`natSub`, `natMul` (`Nat -> Nat -> Nat`), and `natEq`, `natLe`
(`Nat -> Nat -> Flag`).

- Subtraction saturates at zero: `natSub 4 9` evaluates to `0` (`L227-L230`).
- The largest literal and largest value that can leave the host is
  `2^64 - 1 = 18446744073709551615` (`L231-L234`, `L257-L260`, `L135-L138`).
  `18446744073709551616` (`2^64`) refuses at lexing with `LEX_NAT_RANGE`
  (`L281-L284`).
- `natAdd` and `natMul` return `Nat` (not `Option Nat`, `TYPE_MISMATCH` at
  `L244-L247`) and trap on u64 overflow: `natAdd (2^64 - 1) 1` and
  `natMul 4294967296 4294967296` print `trap` on stdout and `EVAL_OVERFLOW`
  on stderr with exit 0 (`L239-L243`, `L252-L256`). `natMul 4294967295
  4294967297` evaluates to `18446744073709551615` without trapping
  (`L257-L260`). On Wasm, overflow also traps (`L131-L134`).
- Traps are lazy in the kit: `flagIf flagYes 1 (natAdd (2^64 - 1) 1)`
  evaluates to `1` (`L261-L264`).
- Recursion on `Nat` uses `fold` (`L265-L268`). `natDiv`, `natMod` and
  `natRec` are absent (`NAME_UNKNOWN`, `L269-L280`).

## 5. How a result leaves the host

A result leaves the host either as printed text on stdout (`eval`, `ir`,
`abi`, `L84-L108`) or as one binary WebAssembly MVP module written by
`build -o OUT` (`L109-L111`). `wasm-validate` accepts the module
(`L112-L114`, `L146-L148`), `wasm-objdump -x -j Export` lists its 10
exported entry functions (`L115-L120`, `L444-L454`), and Node runs an
export through `test/run-wasm.mjs` (`L127-L142`). The kit has no JSON
output, no JS ES module output, no RISC-V or EVM output, and no database
output.

## 6. Cost

The input is a chain `chainN.lang` of `def d0 : Nat := 0` followed by
`def dI : Nat := natAdd dJ 1` (`3100` bytes at N = 100, `32801` bytes at
N = 1000, `L440-L441`), concatenated with `examples/entries.lang` as
`entriesN.lang` for the Wasm build. RSS values are `max(peak_polled_mb,
peak_child_mb)` from `probe/guard.py`. Load averages during the run were
15.49 to 14.28 (1-minute) and 11.55 to 11.53 (15-minute), so wall times are
upper bounds.

| Step | N = 100 | N = 1000 |
| --- | --- | --- |
| Check | 0.023 s, 2.0 MB (`L388-L391`) | 0.027 s, 5.5 MB (`L406-L409`) |
| Build | 0.023 s, 2.6 MB (`L392-L394`); `wasm-validate` 0.027 s, 2.2 MB (`L395-L397`) | 0.027 s, 6.9 MB (`L410-L412`); `wasm-validate` 0.028 s, 4.0 MB (`L413-L415`) |
| Run | `eval` 0.024 s, 2.2 MB, output `100` (`L398-L401`); `node` 0.052 s, 41.4 MB, output `100` (`L402-L405`) | `eval` `EVAL_DEPTH` in 0.028 s, 7.0 MB (`L416-L419`); `node` 0.164 s, 41.7 MB, output `1000` (`L420-L423`) |

The built Wasm module grows from 1366 bytes (`entries.wasm`) to 3820 bytes
at N = 100 and 28994 bytes at N = 1000 (`L435-L439`). The minimum guarded
wall time for any process in this run is about 0.022 s (`guard.py` polls at
0.02 s).

## 7. Parametric families

A program cannot declare a family: `test/check/data.lang` and `in/box.lang`
both fail with exit 1 and `REFUSE_DATA` (`a program cannot declare a family
(rule R1); only domain/domain.lang can`, `L285-L292`).

The S1 baseline `domain/domain.lang` includes one Nat-indexed family,
`family Hits (bound : Nat) := makeHits (hitCount : Nat)`:

- `eval examples/codebase.lang hits` prints `makeHits 3 250` (`L293-L296`).
- `in/hits-noidx.lang` (`makeHits 250`) refuses with `TYPE_ARITY`
  (`makeHits needs 2 arguments, found 1`, `L297-L300`).
- `in/hits-wrong.lang` (`def h : Hits 4 := makeHits 3 250`) refuses with
  `TYPE_MISMATCH` (`L301-L304`).
- `in/hits-fun.lang` (`(n : Nat) -> (h : Hits n) -> Nat`) checks `ok`
  (`L305-L308`).

No baseline family takes a type parameter (`in/wrap-arg.lang` on the
unmodified binary gives `NAME_UNKNOWN: w: unknown name Wrap`, `L309-L312`).
In a temporary copy of the kit (`probe/kit/`) with `family Wrap (A : Type 0)
:= wrap (unwrap : A)` appended to `domain/domain.lang`, `make -j 2
build/langc` succeeds (0.094 s, 9.4 MB, `L313-L318`), `examples/codebase.lang`
checks `ok` (`L319-L322`), `in/wrap-arg.lang` (`def w : Wrap Nat := wrap Nat
3`) checks `ok` (`L323-L326`) and evaluates to `wrap Nat 3` (`L331-L334`),
and `in/wrap-noarg.lang` (`wrap 3`) refuses with `TYPE_ARITY` (`wrap needs 2
arguments, found 1`, `L327-L330`). A constructor of a parametric family can
appear in a term, and it takes the type parameter first.

## 8. Sigma projection and eta

- `witness` and `payload` check and project `pack`: `eval examples/sigma.lang
  offered` gives `1200` (`L335-L338`), `offer` gives `pack 1200 refl`
  (`L339-L342`), and `in/proj.lang` checks `ok` (`L343-L346`) and evaluates
  `w` to `1200` (`L347-L350`).
- Dot projection (`s0.1`, `in/dot.lang`) and pair patterns
  (`fun ((n, p) : ...) => n`, `in/pat.lang`) do not lex: both refuse with
  `LEX_CHAR` (`unexpected byte 0x2e` at `L351-L354`, `unexpected byte 0x2c`
  at `L355-L358`).
- Sigma eta holds definitionally: `in/eta.lang` checks
  `Eq (Sigma (n : Nat) (Eq Nat n 1200)) (pack (witness s) (payload s)) s`
  by `refl` (`ok`, `L359-L362`).

## 9. Equality

`Eq`, `refl`, `symm`, `trans`, `transport` and `cong` are core names.
`examples/equality.lang` checks `ok` (`L56-L59`) and `eval
examples/equality.lang moved` normalizes to `fun P => fun u => u`
(`L363-L366`). One `Eq` family serves every type: `in/eq-types.lang` checks
`refl` at `Eq Flag`, `Eq Kind` and `Eq Entry` (`ok`, `L367-L370`). The host
has no cubical `Path` type (`in/path.lang` gives `NAME_UNKNOWN: p: unknown
name Path`, `L371-L374`).

## 10. Axiom detection

No command lists the axioms of a file (`check --json test/check/axiom.lang`
gives `USAGE`, exit 2, `L379-L387`). A program cannot declare an axiom:
`build/langc check test/check/axiom.lang` exits 1 with
`langc: REFUSE_AXIOM: magic: an axiom has no proof (rule R2)` (`L375-L378`).
A file with no axiom exits 0 and prints `ok` (`in/one.lang`, `L203-L206`).

## SQLite amalgamation probe (S1)

The same probe script compiles `vendor/sqlite/sqlite3.c` (amalgamation
`3.54.1`), links `probe/sqlite-probe.c`, and runs the probe against a fresh
file under `probe/guard.py --rss-mb 4096 --timeout 120` (writing only below
`probe/out/`):

| Step | Command | Result | Cost (wall, peak RSS) |
| --- | --- | --- | --- |
| Compile | `tcc $SQLITE_FLAGS -c vendor/sqlite/sqlite3.c` | exit 0 (`L424-L426`) | 0.123 s, 14.0 MB |
| Link | `tcc -std=c99 -Wall -Werror -Isrc -Ivendor/sqlite probe/sqlite-probe.c sqlite3.o` | exit 0 (`L427-L429`) | 0.050 s, 8.9 MB |
| Run | `sqlite-probe graft.db` | exit 0, `PROBE OK sqlite 3.54.1 user_version 1 tables 6 defs 1 foreign_keys 1` (`L430-L433`) | 0.286 s, 4.1 MB |

`SQLITE_FLAGS` includes `-DSQLITE_DISABLE_INTRINSIC`, which is required so
TinyCC on AArch64 avoids `__uint128_t`. The probe verifies all 6 tables of
the schema draft (`defs`, `refs`, `names`, `checks`, `vectors`, `txlog`),
checks `PRAGMA user_version = 1` and `PRAGMA foreign_keys = ON` after
closing and reopening the file, and checks negative controls for hash
length, text hashes, missing foreign keys and vector length.

## Consequences for M0

1. Remove all kit trap paths in S2 (sections 1, 3, 4; `SPEC.md` O12, O13).
   `natAdd` and `natMul` trap on u64 overflow (`EVAL_OVERFLOW`), `pick 2 4
   9` traps on Wasm, and lazy trap flags remain on proofs and values. R1
   requires removing kit sites T-1 to T-10 so no checked program can trap.
2. Address evaluator fuel and depth limits under R1 in S2 (sections 3, 6;
   `SPEC.md` O13). `eval-fuel` stops at 20000000 steps (673.2 MB) and
   `eval1000` stops at depth 2000 (`EVAL_DEPTH`) even when Wasm runs
   `d1000` cleanly.
3. Port the Cubical TT kernel in S2 and settle `Eq` against `Path` (section
   9; `SPEC.md` O14). The host kit has `Eq` only and no `Path`, `I`, `F`,
   `Partial`, `hcomp`, `transp` or `Glue`.
4. Settle the cell monad reading and host representation of base types
   (section 7; `SPEC.md` O15, O18). Only `domain/domain.lang` can declare a
   family (`REFUSE_DATA`), constructors take parameter arguments first, and
   run-time folds over multi-branch trees (`Code`) hit `REFUSE_RUNTIME_TREE`.
5. Keep the single-file host CLI boundary in mind until S3 and S10
   (sections 1, 2, 5; `SPEC.md` O20). `langc` takes one file with no
   `import`, no `--json` and no database or multi-target commands; S3 adds
   the SQLite store CLI, S7 to S9 add `--esm`, `--txn`, `--riscv` and
   `--evm`, and S10 adds `fmt`, `--json` and `mcp`.
6. Enable `PRAGMA foreign_keys = ON` on every SQLite connection in S3
   (SQLite section; `SPEC.md` O17). Because `foreign_keys` is a
   per-connection setting, every open of `graft.db` must enable it, set the
   1000 ms busy timeout, and check `PRAGMA user_version = 1`.
7. Keep the `probe/guard.py` budget at 4096 MB and 120 s (section 6). Every
   non-fuel step stays under 42 MB, and the SQLite compile and probe stay
   under 14 MB and 0.3 s even under heavy host load.
