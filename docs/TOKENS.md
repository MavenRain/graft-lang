# Token-count comparison (offline estimates)

This document compares the size of five `graft-lang` programs against plain
Python and Rust baselines.

The numbers in this document are offline estimates.
They are not the counts of a model tokenizer.

## Tasks

The comparison uses the five graded guest-mode programs of `SKILL.md` verbatim
(`Q-S11-4 (a)`):

- G1 (`examples/skill/g1.lang`): integer fixed-point 768-dimension axis
  vectors (`Vec`), exact integer dot product (`sim`), orthogonal dot product,
  and non-negativity check (`realLe`).
- G2 (`examples/skill/g2.lang`): left-associated and right-associated `Code`
  trees, `codeAssoc` refactoring path and inverse, L1 `embed` path
  preservation (`l1Assoc`, `l1ViaPath`, `embedPreserves`), `compPath`
  round-trip path, `mu` equivalence, and similarity bound (`selfGe`).
- G3 (`examples/skill/g3.lang`): `apply` at AST address `phi` with
  deterministic splice (`none`), accepted re-associated candidate (`goodCand`),
  rejected off-`phi` candidate falling back to splice (`badCand`), L2
  `codeOn`/`codeOff` laws, and `applyFill` cubical `hcomp` open-box filler.
- G4 (`examples/skill/g4.lang`): 3-definition `Codebase`, top-1 `retrieve`,
  `rewrite`, and L3 type-class morphism law `muRange . rewrite =
  rewriteMeaning . muRange`.
- G5 (`examples/skill/g5.lang`): multi-target rewrite program exposing three
  `OpPos` entry counts (`cbCount`, `topCount`, `rwCount`) and preservation law
  `countKept`.

Each task has a matching static Python file `test/baseline/gN.py` and a
matching static Rust file `test/baseline/gN.rs` (`Q-S11-3 (a)`).

## Baseline rules and disclosures

Each baseline uses only the standard library of its language, holds no
comments, and implements the behavior of the matching `.lang` file. Eight
choices affect the counts and must be read alongside the tables:

1. All 15 files (`g1..g5` across `.lang`, `.py`, and `.rs`) hold zero
   comments. `examples/skill/g1.lang` to `g5.lang` are in canonical
   `langc fmt --check` form (which strips `--` comments).
2. `domain/domain.lang` provides the cubical prelude and base signature
   (`Size`, `Code`, `codeNorm`, `Vec`, `Real`, `embed`, `sim`, `Codebase`,
   `top_k`, `retrieve`, `apply`, `codeOn`, `codeOff`, `applyFill`, `compPath`,
   `rewrite`, `mu`, `muRange`, `rewriteMeaning`, `OpPos`, `len`) outside the
   counted `.lang` files. The standard-library-only Python and Rust baselines
   define their own tree, normalizer, deterministic fixed-point embedding,
   dot product, boundary projections, splice, retrieval, and rewrite helpers
   inline in each file. This domain library difference is the primary driver
   of the G3, G4, and G5 ratios.
3. Python and Rust have no `eval NAME` verb, so each baseline prints the
   values of the `eval` rows of `SKILL.md` to stdout. The counts include those
   print statements.
4. `graft-lang` discharges cubical `Path` laws at type-check time (`laws` in
   `check --json`: 9 on G2, 9 on G3, 2 on G4, 1 on G5). In Python and Rust,
   those laws become runtime `assert` / `assert_eq!` checks on concrete
   inputs, which are runtime tests rather than compile-time proofs.
5. In G2, G4, and G5, the `graft-lang` M1 model-free stub uses SHA-256 over
   canonical `codeNorm` bytes, while Python and Rust stdlib baselines use a
   self-contained 64-bit FNV-1a mixer over canonical `code_norm` tokens to
   avoid external crates in Rust and keep Python and Rust identical. Both
   deterministically map equivalent `code_norm` trees to identical 768-slot
   `int16` vectors and rank `seqRight` first on G4 and G5.
6. In G1, `examples/skill/g1.lang` builds unary Peano `Size` constants
   (`sz1`, `sz2`, `sz3`) and `Real` wrappers (`r2`, `r3`) explicitly in guest
   mode, whereas Python and Rust use native integer literals `0`, `1`, `2`,
   `3`.
7. In G5, `examples/skill/g5.lang` compiles directly to four no-trap targets
   (`--wasm`, `--esm`, `--riscv`, `--evm`) from the single `.lang` file. The
   Python and Rust baselines implement only the single host execution and do
   not include Wasm, JS, zkVM, or EVM emission.
8. None of the 15 files was tuned or compressed to alter the measured ratios.

## Counting rules

The C99 tool `test/tokcount.c` (`build/tokcount`, `Q-S11-2 (a)`) counts all 15
files offline with integer arithmetic:

- Bytes: the exact byte count of the file.
- Lexical tokens: each maximal run of ASCII letters (`A-Z`, `a-z`), digits
  (`0-9`), and `_` is 1 token. Each other byte that is not ASCII white space
  (` `, `\t`, `\n`, `\r`, `\v`, `\f`) is 1 token.
- Estimate (`ceil(bytes / 4)`): `(bytes + 3) / 4`.
- Ratios: `graft-lang` against Python and against Rust, in percent, rounded
  half up with `(2 * num * 100 + den) / (2 * den)`.

These numbers are offline estimates.
They are not the counts of a model tokenizer.

## Result

Across all five tasks combined, `graft-lang` uses 58% of the lexical tokens
and 76% of `ceil(bytes / 4)` compared with Python, and 32% of the lexical
tokens and 48% of `ceil(bytes / 4)` compared with Rust. The breakdown reflects
two opposing effects:

- On G1 (basic vector arithmetic), `graft-lang` uses fewer lexical tokens than
  Python (74%) and Rust (43%), while `ceil(bytes / 4)` is nearly equal to
  Python (102%, 389 vs 384 bytes) because guest mode builds `sz1..sz3` and
  `r2..r3` explicitly.
- On G2 (cubical `Path` laws), `graft-lang` is slightly larger than Python
  (101% lexical tokens, 127% `ceil(bytes / 4)`) because G2 states nine typed
  `Path` proofs explicitly whereas Python checks three concrete assertions;
  `graft-lang` remains smaller than Rust (60% lexical tokens, 86% estimate).
- On G3, G4, and G5 (`apply`/`hcomp` boundary checks, `rewrite` + L3
  morphism, and multi-target counts), `domain/domain.lang` supplies the
  rewriting primitives outside the file, so `graft-lang` is smaller than both
  Python (62%, 44%, 43% lexical tokens; 86%, 55%, 55% estimate) and Rust
  (35%, 24%, 23% lexical tokens; 56%, 35%, 32% estimate).

## Tables

<!-- tokcount:begin -->
| File | Bytes | Lexical tokens | ceil(bytes / 4) |
|---|---|---|---|
| `examples/skill/g1.lang` | 389 | 96 | 98 |
| `test/baseline/g1.py` | 384 | 129 | 96 |
| `test/baseline/g1.rs` | 590 | 224 | 148 |
| `examples/skill/g2.lang` | 1158 | 291 | 290 |
| `test/baseline/g2.py` | 912 | 289 | 228 |
| `test/baseline/g2.rs` | 1349 | 484 | 338 |
| `examples/skill/g3.lang` | 1416 | 314 | 354 |
| `test/baseline/g3.py` | 1651 | 510 | 413 |
| `test/baseline/g3.rs` | 2516 | 892 | 629 |
| `examples/skill/g4.lang` | 1098 | 279 | 275 |
| `test/baseline/g4.py` | 1981 | 634 | 496 |
| `test/baseline/g4.rs` | 3182 | 1151 | 796 |
| `examples/skill/g5.lang` | 919 | 230 | 230 |
| `test/baseline/g5.py` | 1666 | 537 | 417 |
| `test/baseline/g5.rs` | 2837 | 1019 | 710 |

| Task | Tokens against Python | Tokens against Rust | Estimate against Python | Estimate against Rust |
|---|---|---|---|---|
| G1 | 74% | 43% | 102% | 66% |
| G2 | 101% | 60% | 127% | 86% |
| G3 | 62% | 35% | 86% | 56% |
| G4 | 44% | 24% | 55% | 35% |
| G5 | 43% | 23% | 55% | 32% |
| Total | 58% | 32% | 76% | 48% |
<!-- tokcount:end -->

## Reproduction

Run from the repository root:

```sh
make build/tokcount
build/tokcount examples/skill test/baseline
```

`test/gate.sh` runs `build/tokcount examples/skill test/baseline` and compares
its output byte for byte against the block between the two marker lines above.
`test/gate.sh` does not run `python3` or `rustc` (`Q-S11-3 (a)`).

## One-time baseline run

Date: `2026-12-10`.

Tool versions:

- `Python 3.15.2`
- `rustc 1.96.0-nightly (cf7da0b72 2026-03-30)`
- `rustfmt 1.9.0-nightly (cf7da0b727 2026-03-30)`

Commands run for `N` in `1 2 3 4 5` (with compiled Rust binaries placed in
`/tmp/graft-s11-rs` and removed after the run):

```sh
python3 test/baseline/gN.py
rustfmt --check test/baseline/gN.rs
rustc -D warnings test/baseline/gN.rs -o /tmp/graft-s11-rs/gN
/tmp/graft-s11-rs/gN
```

Every command exited with code `0`, `rustc -D warnings` produced `0` warnings,
`rustfmt --check` produced `0` diffs, stderr was empty, and all printed
results matched the corresponding `eval` rows of `SKILL.md`:

- G1: `6`, `0`, `True` / `true`
- G2: `True` / `true`
- G3: accepted `goodCand` tree `Node(Node(Atom(0), Atom(3)), Atom(2))` and
  fallback splice tree `Node(Atom(0), Node(Atom(3), Atom(2)))`
- G4: `1`
- G5: `3`, `2`, `3`
