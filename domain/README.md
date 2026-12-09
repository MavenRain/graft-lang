# Domain slot

In S2 the domain holds the ported Cubical TT kernel prelude and IR test
families (from `notary-lang` commit `1bcab14`, ruling `Q-S2-6 (a)`) plus
the `graft-lang` cubical domain baseline (`Kind`, `Entry`, `Addr`,
`AddrRegion`, `Code`, `Hits (bound)`).
`domain/domain.lang` holds the domain. At build time, `tcc -run
gen/embed.c` copies it into `build/domain.c`, so the domain is part of
`build/langc`. `langc` loads the domain first, then the program.

## What the file holds

- `family` declarations. Only this file can declare a family. In a
  program, `family` is refused with `REFUSE_DATA` (rule R1).
- `def` operations, written in the language.
- Line comments that start with `--`.

Each family, constructor, field and definition name in this file becomes
a core name. A program cannot use one of them as a new definition name
(rule R4, `REFUSE_NAME`).

## Family syntax

```
family NAME (param : T)* := ctor (field : T)* | ctor (field : T)* ...
```

- A family with only nullary constructors is an enum.
- A family with one constructor is a record. It gets one projection for
  each field name.
- A field can have the type of its own family. Such a field is recursive.
- A parameter is an index (former F15). A constructor takes the indices
  first.
- A `fold` over a family takes one argument for each constructor, in
  declaration order. A constant constructor takes a value. A constructor
  with fields takes a function. A recursive field arrives folded.

In the IR, a constructor value is a heap block. Word 0 is the constructor
index, in declaration order. Each op is total; a value is one word.
Field K is word 1 + K.
A `fold` over a family with one recursive field lowers to a loop.
A family with two or more recursive fields cannot be folded at run time
(`REFUSE_RUNTIME_TREE`, see `docs/host/CAPABILITY.md`).

## The prelude

The prelude comes from the Cubical TT kernel port (`notary-lang` `1bcab14`,
ruling `Q-S2-6 (a)`). The kit sample (`Color`, `Item`, `Stack`, `Lot`) is
absent, so those names are free (`test/review.sh`). S4 prunes prelude
families that the `graft-lang` base signature replaces.

| Kind | Names |
|---|---|
| Families | `S1`, `Trunc1`, `Trunc0`, `Size`, `Stream`, `Parity`, `Empty`, `Bag`, `FreeMon`, `Pos`, `SwapWord`, `ChoiceBag`, `OrbitN`, `Charter`, `Ratified` |
| Path operations | `transport`, `subst`, `J`, `JRefl`, `symm`, `trans`, `isProp`, `isSet` |
| Size and word operations | `sExtend`, `sDuplicate`, `sizeFlip`, `sizeEven`, `sizePred`, `OpPos`, `consP`, `swapFront`, `actW` |
| Free monoid operations | `fmCons`, `fmIsSet`, `fmFold`, `fmBind`, `fmMap` |
| Equivalences | `isContr`, `fiber`, `isEquiv`, `Equiv`, `idEquiv`, `isoCap`, `isoPath`, `isoToEquiv`, `ua`, `uaArrow` |

## The graft-lang cubical baseline

S2 updates the S1 domain baseline (`Q-S1-11 (b)`) to cubical types and
R1 fits evidence (`Q-S2-1 (a)`):

| Family or def | Meaning | Ruling |
|---|---|---|
| `Kind`, `Entry` | Code entry kind enum and size/use record (`entryWeight`, `isTerm`, `codeWeight`, `termWeight` returning `Option Nat` via `addFits`/`mulFits`) | `Q-S1-11 (b)`, `Q-S2-1 (a)` |
| `Addr`, `AddrRegion` | Canonical AST address spine (`addrDepth`) and `Bag Addr` region carrier for face formulas `phi` | `Q-S1-2 (a)` |
| `Code` | Cubical cell with point constructors `codeLeaf`, `codeNode`, registered refactoring equivalence path `codeAssoc`, and set squash `codeSquash` | `Q-S1-4 (a)` |
| `Hits (bound : Nat)` | Indexed result family with static retrieval bound `bound` in the type | `Q-S1-5 (a)` |

`examples/codebase.lang`, `examples/laws.lang`, `test/check/domain-name.lang`,
`test/check/codebase-path-end.lang`, `test/check/hits-bound.lang`,
`test/ir/spine.lang` and `test/eval/expect.txt` test these declarations.

## The IR test families

S2 keeps `Tree`, `Signal`, `Window`, `Hop` and `Echo` from the kernel port
for the IR rows. `Size` is in the prelude.

| Family | Kind | Use |
|---|---|---|
| `Tree` | two recursive fields, `forkLeft` and `forkRight` | the tree refusal `test/ir/tree.lang` |
| `Size` | one recursive field, `szPred` | `sizeSum` and `sizeTrap`; `test/ir/spine.lang` (the heap refusal and the spine evals) |
| `Signal`, `Window` | a block with no recursive field | the block case split `test/ir/block.lang` |
| `Hop`, `Echo` | a block; each has one recursive field of the other family | the block refusal `test/ir/hop.lang` |

`family Tree` exists only for the tree refusal. The gate row checks that
the lowering refuses a fold over a run-time tree with
`REFUSE_RUNTIME_TREE`. Rule R1 lets only this file declare a family, so
the family must be here. The blocks `Signal` / `Window` and `Hop` /
`Echo` exist only for the block rows.

## How to replace the domain

1. Write your families and definitions in `domain/domain.lang`. Keep the
   names apart from the core names in `README.md`.
2. Change the examples and the tests that use the prelude names and the
   IR test families: the kernel rows in `examples/`, `test/check/` and
   `test/eval/`, their lines in the `expect.txt` files, and
   `test/ir/spine.lang`, `test/ir/tree.lang`, `test/ir/block.lang` and
   `test/ir/hop.lang`.
3. Keep a family with two recursive fields for `test/ir/tree.lang`, or
   remove that file and its block in `test/gate.sh`.
4. Run `make check` in the kit directory. The build makes `build/domain.c`
   again when `domain/domain.lang` changes.
