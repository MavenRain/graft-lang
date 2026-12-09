# Domain slot

`domain/domain.lang` holds the domain baseline of slice S1 (ruling
Q-S1-11 (b) in `docs/PLAN.md`). The families are stand-ins. They have the
names of graft-lang ideas and the shapes of the kit sample domain. S2
gives them their cubical types. S4 adds the base signature.
At build time, `tcc -run gen/embed.c` copies the file into
`build/domain.c`, so the domain is part of `build/langc`. `langc` loads
the domain first, then the program.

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
  first: `makeHits 3 250 : Hits 3`.
- A `fold` over a family takes one argument for each constructor, in
  declaration order. A constant constructor takes a value. A constructor
  with fields takes a function. A recursive field arrives folded.

In the IR, a constructor value is a heap block. Word 0 is the constructor
index, in declaration order. Each field has a word and a trap flag.
A `fold` over a family with one recursive field lowers to a loop.
A family with two or more recursive fields cannot be folded at run time
(`REFUSE_RUNTIME_TREE`, see `docs/host/CAPABILITY.md`).

## The baseline

| Family | Shape | Stand-in for | Use |
|---|---|---|---|
| `Kind` | enum: `termKind`, `typeKind`, `testKind` | the kind of a definition | `isTerm`, `kindCode` in `examples/algebra.lang` |
| `Entry` | record: `entryKind`, `entrySize`, `entryUses` | one definition row of the codebase | `entryWeight`, `codeWeight`, `termWeight` |
| `Addr` | one recursive field, `stepRest` | an AST address (Q-S1-2) | `addrDepth`, and the spine loop in `test/ir/spine.lang` |
| `Code` | two recursive fields | a graft-lang definition tree (Q-S1-1) | the tree mutant `test/ir/tree.lang` |
| `Hits (bound : Nat)` | indexed record | a retrieval result with a static bound (Q-S1-5) | `examples/codebase.lang`, `examples/laws.lang` |

The definitions are `entryWeight`, `isTerm`, `codeWeight`, `termWeight`
and `addrDepth`.

In S1, only the tree mutant uses `family Code`. The mutant checks that the
lowering refuses a fold over a run-time tree. Rule R1 lets only this file
declare a family, so the family must be here.

The baseline keeps the shapes of the kit sample, so the gate counts stay
equal to the seed counts: 13 Wasm modules and 813 differential cases.

## How to change the domain

1. Write your families and definitions in `domain/domain.lang`. Keep the
   names apart from the core names in `docs/host/README.md`.
2. Change the examples and the tests that use the domain names:
   `examples/algebra.lang`, `examples/codebase.lang`,
   `examples/laws.lang`, `test/eval/expect.txt`,
   `test/check/domain-name.lang`, `test/ir/spine.lang`,
   `test/ir/tree.lang`, `test/review.sh` and the entry names of the spine
   loop in `test/gate.sh`.
3. Change the evidence cells and the examples in `formers/tcc-wasm.md`.
4. Keep a family with two recursive fields for `test/ir/tree.lang`, or
   remove that file and its block in `test/gate.sh`.
5. Run `make check` in the repository root. The build makes
   `build/domain.c` again when `domain/domain.lang` changes.
