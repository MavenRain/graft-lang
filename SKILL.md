---
name: graft-lang
description: Write, format, check, query, rewrite and build graft-lang programs. Use it for no-trap codebase rewriting with checked cubical boundary laws (apply as hcomp), SQLite content-addressed definitions, or one source targeting Wasm, JS ES module, JSON transaction, SP1 RISC-V zkVM ELF and EVM anchor bytecode. Do not use it for general scripting, unbounded loops, floating point, raw IO or user interfaces.
---

# graft-lang

graft-lang is a cubical type theory domain-specific language for codebase
rewriting with a stored embedding model (`embed`) and a checked fast apply
model (`apply` as `hcomp`). Any program that can cause a runtime error or trap
does not typecheck (rule R1). A codebase is a single SQLite file of checked,
content-addressed definitions.

## Routing rule

Use graft-lang when the task needs one or more of these:

- codebase rewriting that cannot trap or crash at run time
- checked cubical `Path` laws (L1 embedding path preservation, L2 `apply`
  boundary equations, L3 `mu` morphism, L4 `compPath`, L5 equivalences)
- a SQLite content-addressed codebase database (`add`, `rename`, `export`,
  `query`, atomic `rewrite`, deterministic `apply-txn`)
- one source compiled to WebAssembly (`--wasm`), a no-`throw` JS ES module
  (`--esm`), a `graft-lang/txn/v1` JSON transaction (`--txn`), a SP1 v6.3.1
  RISC-V zkVM ELF64 (`--riscv`), or chain-agnostic EVM anchor bytecode (`--evm`)

Use a different language for quick scripts (Python), general systems code or
raw IO (Rust or C), floating-point computation (Python or Rust), unbounded
loops, or user interfaces. `README.md` has the full decision table.

## The loop

Build the compiler once with `make build`. Then follow this loop for each edit:

1. Format the file to canonical form with `build/langc fmt PROG` and write the
   output back to `PROG`. `build/langc fmt --check PROG` exits 0 only when the
   file is canonical (note that `fmt` strips `--` comments).
2. Type-check with `build/langc check --json PROG`. Read the single JSON line
   on stdout (`docs/CHECK-JSON.md` specifies `graft-check-v1`).
3. If `ok` is `false`, inspect `diagnostics[0]` (`code`, `def`, `line`, `col`,
   `message`, `hint`), apply the repair named by `hint`, and return to step 1.
   For example, an axiom is refused with exit code 1:

```text
$ build/langc check --json test/check/s6-axiom-equiv.lang
{"schema":"graft-check-v1","ok":false,"counts":{"parsed":1,"typed":0,"laws":0},"diagnostics":[{"code":"REFUSE_AXIOM","def":"postulatedEquiv","line":2,"col":1,"message":"an axiom has no proof (rule R2)","hint":"Replace the axiom with a proved def using an explicit term."}]}
```

4. If `ok` is `true`, evaluate terms with `build/langc eval PROG NAME`, commit
   and query the codebase database (`add`, `query`, `rewrite`, `apply-txn`), or
   compile targets with `build/langc build PROG ... -o OUT`.

## Verbs

- `build/langc [--kit] check [--json] PROG`: checks `PROG` (`ok` in plain mode,
  or one `graft-check-v1` JSON line on stdout with `--json`).
- `build/langc [--kit] fmt [--check] PROG`: prints the canonical AST form, or
  verifies canonical form with `--check` (exit 0 or 1 `FMT_DIFF`).
- `build/langc [--kit] eval [--db DB ...] PROG NAME [ARGS...]`: normalizes and
  prints `NAME`, optionally reading stored vectors from `DB`.
- `build/langc [--kit] ir PROG` and `build/langc [--kit] abi PROG`: prints the
  lowered first-order IR or exported target ABI names.
- `build/langc [--kit] build PROG [--wasm | --esm | --riscv | --evm] -o OUT`:
  compiles one source to Wasm (default), JS ES module, SP1 RV64IM ELF64, or
  Constantinople EVM anchor creation hex.
- `build/langc [--kit] add DB FILE [...]`: checks and commits definitions to
  the SQLite codebase database atomically.
- `build/langc [--kit] rename DB NS OLD NEW`: repoints one name in metadata.
- `build/langc [--kit] export DB DIR`: exports deterministic `.lang` files.
- `build/langc [--kit] query DB KIND [ARG]`: queries `name`, `hash`, `refs`,
  `dependents`, `history`, `callers`, `type`, or `find-by-signature`.
- `build/langc [--kit] apply --url URL --orig FILE --snippet FILE --phi-off N --phi-len N`:
  runs the host fast-apply shim with boundary verification and splice fallback.
- `build/langc [--kit] rewrite DB FILE --query NAME --k N [...] [--txn OUT]`:
  runs an atomic top-`k` codebase rewrite, or emits a dry-run
  `graft-lang/txn/v1` document when `--txn OUT` is set.
- `build/langc [--kit] apply-txn DB TXN`: verifies and applies a
  `graft-lang/txn/v1` document atomically without calling any model.
- `build/langc [--kit] [--db DB] mcp`: serves 7 read-only JSON-RPC 2.0 MCP
  tools over stdio (`check`, `fmt`, `query`, `callers`, `dependents`, `type`,
  `find_by_signature`).

`SPEC.md` specifies the language and `docs/CHECK-JSON.md` specifies the JSON
checker output.

## Examples

The five graded examples progress from basic guest definitions to cubical
`Path` laws, `apply`/`hcomp` boundary checks, `rewrite` plus SQLite `query`
workflow, and multi-target verification. Every program block matches its file
in `examples/skill/` byte for byte, passes `langc check` in guest mode and
`langc fmt --check`, and every `$ build/langc ...` command block is replayed by
`sh test/gate.sh`.

### G1: basic guest definitions (`Vec`, `Real`, `sim`)

Task: construct small `Size` values and integer fixed-point `Real` weights,
build two axis vectors in the 768-dimension fixed-point space `Vec`, compute
their exact integer dot product (`axisDot`) and an orthogonal dot product
(`axisOrth`), and test non-negativity with `realLe`.

File: `examples/skill/g1.lang`

```lang
def sz1 : Size :=
  szS sz0

def sz2 : Size :=
  szS sz1

def sz3 : Size :=
  szS sz2

def r2 : Real :=
  realFromSize sz2

def r3 : Real :=
  realFromSize sz3

def v0 : Vec :=
  vecAxis sz0 r2

def v1 : Vec :=
  vecAxis sz0 r3

def v2 : Vec :=
  vecAxis sz1 r3

def axisDot : Real :=
  sim v0 v1

def axisOrth : Real :=
  sim v0 v2

def isPos : Sum Unit Unit :=
  realLe realZero axisDot
```

```text
$ build/langc fmt --check examples/skill/g1.lang
$ build/langc check --json examples/skill/g1.lang
{"schema":"graft-check-v1","ok":true,"counts":{"parsed":11,"typed":11,"laws":0},"diagnostics":[]}
$ build/langc eval examples/skill/g1.lang axisDot
realOf 6
$ build/langc eval examples/skill/g1.lang axisOrth
realZero
$ build/langc eval examples/skill/g1.lang isPos
inl unit
```

### G2: cubical `Path` laws (L1 `embed` preservation and `compPath`)

Task: build left-associated and right-associated `Code` trees (`seqLeft` and
`seqRight`), form the refactoring equivalence `assocPath` via `codeAssoc` and
its inverse `assocBack`, prove law L1 (`embed` preserves paths and collapses
`codeAssoc` by `refl`), prove `muEq`, and compose a round-trip path with
`compPath`. The JSON output reports `"laws":9`.

File: `examples/skill/g2.lang`

```lang
def sz1 : Size :=
  szS sz0

def sz2 : Size :=
  szS sz1

def a0 : Code :=
  codeAtom sz0

def a1 : Code :=
  codeAtom sz1

def a2 : Code :=
  codeAtom sz2

def seqLeft : Code :=
  codeNode (codeNode a0 a1) a2

def seqRight : Code :=
  codeNode a0 (codeNode a1 a2)

def assocPath : Path Code seqLeft seqRight :=
  fun (i : I) => codeAssoc a0 a1 a2 i

def assocBack : Path Code seqRight seqLeft :=
  fun (i : I) => assocPath @ ~i

def embedPreserves : (x y : Code) -> Path Code x y -> Path Vec (embed x) (embed y) :=
  fun (x y : Code) (p : Path Code x y) (i : I) => embed (p @ i)

def l1Assoc : Path Vec (embed seqLeft) (embed seqRight) :=
  refl

def l1ViaPath : Path Vec (embed seqLeft) (embed seqRight) :=
  embedPreserves seqLeft seqRight assocPath

def roundTrip : Path Code seqLeft seqLeft :=
  compPath seqLeft seqRight seqLeft assocPath assocBack

def roundAt0 : Path Code (roundTrip @ i0) seqLeft :=
  refl

def roundAt1 : Path Code (roundTrip @ i1) seqLeft :=
  refl

def muEq : Path Meaning (mu seqLeft) (mu seqRight) :=
  refl

def selfGe : Sum Unit Unit :=
  realLe (sim (embed seqLeft) (embed seqRight)) (sim (embed seqRight) (embed seqRight))
```

```text
$ build/langc fmt --check examples/skill/g2.lang
$ build/langc check --json examples/skill/g2.lang
{"schema":"graft-check-v1","ok":true,"counts":{"parsed":17,"typed":17,"laws":9},"diagnostics":[]}
$ build/langc eval examples/skill/g2.lang selfGe
inl unit
```

### G3: `apply` and `hcomp` boundary checks (L2)

Task: replace atom `a1` at AST address `phi` in `orig` with snippet `snip`.
`apply` accepts a re-associated candidate (`goodCand`) that obeys both L2
boundary equations (`codeOn` and `codeOff`), rejects a candidate (`badCand`)
that alters code outside `phi` by falling back to the deterministic splice
(`filledSplice`), and `applyFill` builds the cubical `hcomp` open-box filler
between `filledGood` and `filledSplice`.

File: `examples/skill/g3.lang`

```lang
def sz1 : Size :=
  szS sz0

def sz2 : Size :=
  szS sz1

def sz3 : Size :=
  szS sz2

def sz4 : Size :=
  szS sz3

def a0 : Code :=
  codeAtom sz0

def a1 : Code :=
  codeAtom sz1

def a2 : Code :=
  codeAtom sz2

def a3 : Code :=
  codeAtom sz3

def a4 : Code :=
  codeAtom sz4

def phi : Addr :=
  addrAt sz1

def orig : Code :=
  codeNode a0 (codeNode a1 a2)

def snip : Code :=
  a3

def goodCand : Code :=
  codeNode (codeNode a0 a3) a2

def badCand : Code :=
  codeNode a4 (codeNode a3 a2)

def filledSplice : Code :=
  apply phi orig snip none

def filledGood : Code :=
  apply phi orig snip (some goodCand)

def filledBad : Code :=
  apply phi orig snip (some badCand)

def onGood : Path CodeNorm (codeOn phi snip filledGood) (codeNorm snip) :=
  refl

def offGood : Path CodeNorm (codeOff phi snip filledGood) (codeOff phi codeLeaf orig) :=
  refl

def onBad : Path CodeNorm (codeOn phi snip filledBad) (codeNorm snip) :=
  refl

def offBad : Path CodeNorm (codeOff phi snip filledBad) (codeOff phi codeLeaf orig) :=
  refl

def badIsSplice : Path Code filledBad filledSplice :=
  refl

def goodToSplice : Path Code filledGood filledSplice :=
  fun (i : I) => codeAssoc a0 a3 a2 i

def fillBox : Path Code filledGood filledSplice :=
  applyFill filledGood filledSplice goodToSplice

def fillAt0 : Path Code (fillBox @ i0) filledGood :=
  refl

def fillAt1 : Path Code (fillBox @ i1) filledSplice :=
  refl
```

```text
$ build/langc fmt --check examples/skill/g3.lang
$ build/langc check --json examples/skill/g3.lang
{"schema":"graft-check-v1","ok":true,"counts":{"parsed":26,"typed":26,"laws":9},"diagnostics":[]}
$ build/langc eval examples/skill/g3.lang filledGood
codeNode (codeNode (codeAtom sz0) (codeAtom (szS (szS (szS sz0))))) (codeAtom (szS (szS sz0)))
$ build/langc eval examples/skill/g3.lang filledBad
codeNode (codeAtom sz0) (codeNode (codeAtom (szS (szS (szS sz0)))) (codeAtom (szS (szS sz0))))
```

### G4: `rewrite` and SQLite `query` database workflow (L3)

Task: populate a three-definition `Codebase`, retrieve the top-1 match for
`seqLeft`, rewrite it at `phi`, and prove the L3 type-class morphism law
`muRange . rewrite = rewriteMeaning . muRange`. Then commit the checked file
into a fresh SQLite database (`build/skill-g4.db`) and query names, types,
signatures, and callers by hash.

File: `examples/skill/g4.lang`

```lang
def sz1 : Size :=
  szS sz0

def sz2 : Size :=
  szS sz1

def sz3 : Size :=
  szS sz2

def sz4 : Size :=
  szS sz3

def a0 : Code :=
  codeAtom sz0

def a1 : Code :=
  codeAtom sz1

def a2 : Code :=
  codeAtom sz2

def a3 : Code :=
  codeAtom sz3

def a4 : Code :=
  codeAtom sz4

def seqLeft : Code :=
  codeNode (codeNode a0 a1) a2

def seqRight : Code :=
  codeNode a0 (codeNode a1 a2)

def seqSwap : Code :=
  codeNode a0 (codeNode a2 a1)

def seqAlt : Code :=
  codeNode a3 a4

def phi : Addr :=
  addrAt sz1

def cb : Codebase :=
  cbAdd seqAlt (cbAdd seqSwap (cbAdd seqRight cbEmpty))

def top1 : TopK sz1 :=
  retrieve sz1 seqLeft cb

def top1Count : Size :=
  topKLen sz1 top1

def top1Hit : FreeMon Code :=
  topKItems sz1 top1

def top1IsRight : Path (FreeMon Code) top1Hit (fmCons Code seqRight (fmUnit Code)) :=
  refl

def rwCb : Codebase :=
  rewrite sz1 seqLeft phi (fun (_ : Code) => a3) (fun (_ : Code) => none) cb

def l3Morphism : Path (FreeMon Meaning) (muRange rwCb) (rewriteMeaning sz1 (mu seqLeft) phi (fun (_ : Code) => a3) (fun (_ : Code) => none) (muRange cb)) :=
  refl
```

```text
$ build/langc fmt --check examples/skill/g4.lang
$ build/langc check --json examples/skill/g4.lang
{"schema":"graft-check-v1","ok":true,"counts":{"parsed":21,"typed":21,"laws":2},"diagnostics":[]}
$ build/langc eval examples/skill/g4.lang top1Count
szS sz0
$ build/langc add build/skill-g4.db examples/skill/g4.lang
{"verb":"add","ns":"g4","defs":21,"types":8,"refs":34,"names":21,"repointed":0,"rehashed":0,"rechecked":0,"affected":["sz1","sz2","sz3","sz4","a0","a1","a2","a3","a4","seqLeft","seqRight","seqSwap","seqAlt","phi","cb","top1","top1Count","top1Hit","top1IsRight","rwCb","l3Morphism"]}
$ build/langc query build/skill-g4.db name g4:top1Count
{"namespace":"g4","name":"top1Count","hash":"c321ccbf794185af04a3192ca1d311e0a81b62d946daa5cc474a87577394d0c9","kind":"term"}
$ build/langc query build/skill-g4.db type c321ccbf794185af04a3192ca1d311e0a81b62d946daa5cc474a87577394d0c9
{"hash":"c321ccbf794185af04a3192ca1d311e0a81b62d946daa5cc474a87577394d0c9","type":"425fc2510ac22bcfba1babf17593a89a8997cb127f798b73a2fed6997e1fff9d","type_text":"Size"}
$ build/langc query build/skill-g4.db find-by-signature Codebase
{"namespace":"g4","name":"cb","hash":"d1d45f160ffc869a2ba97989b55615e34e484f28d417f48e26d99e0ef245f9cd"}
{"namespace":"g4","name":"rwCb","hash":"1325e543654d91d583b4196ca50e535fc7ae6be0669a47321130c8804f6396c9"}
$ build/langc query build/skill-g4.db callers d1d45f160ffc869a2ba97989b55615e34e484f28d417f48e26d99e0ef245f9cd
{"namespace":"g4","name":"rwCb","hash":"1325e543654d91d583b4196ca50e535fc7ae6be0669a47321130c8804f6396c9"}
{"namespace":"g4","name":"top1","hash":"adf4b318d5c3a0e60e0e833fe15d107d536e88bd827b0e830a51931c62824730"}
```

### G5: multi-target verification (`--wasm`, `--esm`, `--riscv`, `--evm`)

Task: expose three `OpPos` entry counts from a guest-mode codebase rewrite
(`cbCount`, `topCount`, `rwCount`), prove that rewriting preserves entry count
(`countKept`), verify their ABI names, and build all four compiled targets
(no-trap Wasm, no-`throw` JS ES module, SP1 v6.3.1 RISC-V ELF64, and
Constantinople EVM anchor bytecode) from one source file.

File: `examples/skill/g5.lang`

```lang
def sz1 : Size :=
  szS sz0

def sz2 : Size :=
  szS sz1

def sz3 : Size :=
  szS sz2

def sz4 : Size :=
  szS sz3

def a0 : Code :=
  codeAtom sz0

def a1 : Code :=
  codeAtom sz1

def a2 : Code :=
  codeAtom sz2

def a3 : Code :=
  codeAtom sz3

def a4 : Code :=
  codeAtom sz4

def seqLeft : Code :=
  codeNode (codeNode a0 a1) a2

def seqRight : Code :=
  codeNode a0 (codeNode a1 a2)

def seqSwap : Code :=
  codeNode a0 (codeNode a2 a1)

def seqAlt : Code :=
  codeNode a3 a4

def phi : Addr :=
  addrAt sz1

def cb : Codebase :=
  cbAdd seqAlt (cbAdd seqSwap (cbAdd seqRight cbEmpty))

def rwCb : Codebase :=
  rewrite sz1 seqLeft phi (fun (_ : Code) => a3) (fun (_ : Code) => none) cb

def cbCount : OpPos :=
  len Code (range cb)

def topCount : OpPos :=
  len Code (topKItems sz2 (retrieve sz2 seqLeft cb))

def rwCount : OpPos :=
  len Code (range rwCb)

def countKept : Path OpPos rwCount cbCount :=
  refl
```

```text
$ build/langc fmt --check examples/skill/g5.lang
$ build/langc check --json examples/skill/g5.lang
{"schema":"graft-check-v1","ok":true,"counts":{"parsed":20,"typed":20,"laws":1},"diagnostics":[]}
$ build/langc eval examples/skill/g5.lang cbCount
3
$ build/langc eval examples/skill/g5.lang topCount
2
$ build/langc eval examples/skill/g5.lang rwCount
3
$ build/langc abi examples/skill/g5.lang
cbCount
topCount
rwCount
$ build/langc build examples/skill/g5.lang --wasm -o build/skill-g5.wasm
$ build/langc build examples/skill/g5.lang --esm -o build/skill-g5.mjs
$ build/langc build examples/skill/g5.lang --riscv -o build/skill-g5.elf
$ build/langc build examples/skill/g5.lang --evm -o build/skill-g5.evm.hex
```
