# graft-lang specification

Status: final at slice S13 (milestones M0, M1, M2 and M3 complete; slices S0 to S13).
`graft-lang` is the language name (`design/DESIGN.md` section 5).

## 1. Purpose

graft-lang is a cubical type theory domain-specific language for codebase
rewriting with a stored embedding model (`embed`) and a checked fast apply
model (`apply` as `hcomp`). One program defines typed codebase terms,
queries and rewrite steps over a content-addressed codebase database. The
compiler checks every definition against the cubical type system, enforces
the no-trap rule R1 (S2 removed kit trap paths T-1 to T-10 and gates every
Wasm module with `build/notraptool`), checks cubical boundary and type-class
morphism laws L1 to L5, and refuses user-declared families, axioms and
general recursion.

The host is the `tcc-wasm` kit compiled by TinyCC (`PIN`), paired with the
SQLite `3.54.1` codebase database (`graft.db`, R5, ruling `Q-S1-6 (a)`) and
two local models of at most 3 GB each (R4, ruling `Q-S1-10 (a)`). The
selected run targets (T1) are WebAssembly 1.0 modules with multi-value
results (`--wasm`), JS ES modules (`--esm`) and JSON transactions (`--txn`). The selected proof forms
(T2) are RISC-V zkVM ELF64 (`--riscv` for SP1 v6.3.1, ruling `Q-S1-7 (a)`)
and chain-agnostic EVM anchor bytecode (`--evm`, ruling `Q-S1-8 (a)`).
Native C99 unit and Lean 4 export are not selected (`design/DESIGN.md`
section 5).

Its type formers are F1 to F15 of `formers/FORMERS.md`, read as cell monads
and duals (cocells) in Cubical TT (`docs/PLAN.md` section 4). Its core data
types and core operations are only the types and operations of
`design/DESIGN.md` (the design); `List` and `Nat` come from the type
formers R2, not from the base signature.

## 2. Programs

A program is a sequence of top-level definitions in one source file:

```
def NAME : TYPE := TERM
```

Line comments start with `--`. Lambdas have the form `fun (x : A) => t`.
The kit has no text type. Single-file inputs take one file with no `import`
(`probe/CAPABILITY.md` section 2), so definitions appear in dependency order;
S3 adds the database CLI (`langc add`, `rename`, `export`, `query`).

The compiler enforces these refusal rules from `docs/host/README.md` (lines
68 to 73):

| Rule | Code | The compiler refuses |
|---|---|---|
| R1 | `REFUSE_DATA` | a `family` declaration in a program |
| R2 | `REFUSE_AXIOM` | an `axiom` declaration |
| R3 | `REFUSE_REC` | `def rec`, or a definition that refers to itself or to a later definition |
| R4 | `REFUSE_NAME` | a core name, a domain name, a reserved name or a repeated name as a new definition |

Thus a program cannot add a data type, an unproved fact or general
recursion. Recursion comes only from `fold` and `unfold` (F6, F7). The
lowering also refuses two HOST-LIMIT forms: `REFUSE_RUNTIME_CLOSURE` (a
function value at run time) and `REFUSE_RUNTIME_TREE` (a fold over a
run-time value of a family with two or more recursive fields). In S2,
graft-lang adds `REFUSE_TRAP` (removing kit trap paths T-1 to T-10 under
graft-lang R1) and `REFUSE_CELL` (row CM cell-monad check under R2).

The domain requires no fixed first definition in S1. The retrieval count `k`
of `top_k` is a static bound in the type (ruling `Q-S1-5 (a)`), and the
frontier proposal (`Code -> Partial phi Code`) is an explicit typed input
supplied by the caller (reading M5, ruling `Q-S1-3 (a)`). The compiler
writes every target output; a program cannot perform raw I/O.

## 3. Type formers

The type formers are F1 to F15 of `formers/FORMERS.md`. This language uses
the `tcc-wasm` column of the realization matrix. `formers/tcc-wasm.md`
gives the host form of each former. S2 ported the Cubical TT kernel (`I`,
face terms with `~`, `/\`, `\/`, systems `[k -> t]`, `Path`, `PathP`,
`hcomp`, internal `hfill`, `transp` and `Glue`) and enforces the cell monad
and cocell reading (`docs/PLAN.md` section 4, `Q-S2-4 (a)`).

| ID | Status on tcc-wasm | Effect on this language | Open item |
|---|---|---|---|
| F15 | PARTIAL: only `domain/domain.lang` declares an indexed family; a constructor takes indices first; the index erases on Wasm | `Hits (bound : Nat)` and `TopK : Size -> Type 0` carry static retrieval bounds in the type (`Q-S1-5 (a)`, `Q-S4-1 (a)`) | O18 (ruled) |
| F6 | DONE with HOST-LIMIT: a fold over a run-time value with two or more recursive fields refuses with `REFUSE_RUNTIME_TREE` (`test/ir/tree.lang`); unbounded run-time heap refuses with `REFUSE_LOWER` | `Code` ASTs are branching cells (`codeLeaf`, `codeAtom`, `codeNode`, `codeAssoc`, `codeSquash`); S4 folds `Code` via `codeNorm` into `CodeNorm` with `codeAssoc` = `refl` (`Q-S4-2 (a)`) | O18, O21 (ruled) |
| F9 | DONE with HOST-LIMIT: a function value at run time refuses with `REFUSE_RUNTIME_CLOSURE` | Compiled target entries stay first order; lambdas appear directly as eliminator arguments | none |
| F12, F13 | DONE: `Path` replaces `Eq` (`Q-S2-3 (a)`); `refl`, `sym`, `cong`, `funExt`, `hcomp`, `transp` and `Glue` are builtins; `symm`, `trans`, `transport`, `ua`, `applyFill` and `compPath` are domain defs | Cubical TT kernel and S4 cubical base operations (`apply`, `applyFill`, `compPath`, `compPathAssoc`) are live | O14 (ruled) |
| R2 (CM) | DONE: cell monad check (`REFUSE_CELL`) and guarded `cofamily` cocells enforced (`Q-S2-4 (a)`) | Guest programs use cell monads (`FreeMon`, `Bag`, `Code`); kit `List` is refused in guest mode (`REFUSE_CELL`) | O15 (ruled) |

S2 removes all ten kit trap paths T-1 to T-10 (`docs/PLAN.md` section 2;
`Q-S2-1 (a)`, `Q-S2-2 (a)`, `Q-S2-5 (a)`): `AddFits`/`MulFits`/`fits`
enforce overflow-free `Nat` arithmetic (`REFUSE_TRAP`), the lazy trap flag
lane and `IR_STMT_TRAP` are deleted, heap bounds are static (`memory`
`min = max`), `Flag` ABI decode returns typed `Refused` for values above 1,
`div_u`/`rem_u` stay guarded behind `divisor()`, and `build/notraptool`
gates every built Wasm module.

## 4. Structures

- **Monad** (F5): `pure`, `map` and `bind` on `Option`, `Sum E` and `List`
  (all three provided by the host kit). The design uses `List` for codebase
  ranges and retrieval outputs, and `Option` / `Sum` for total error values
  under R1 (database and transport faults, E-3 and E-4). Since S2 and S4 the
  host provides the HIT cell structure for `Code` (path constructors
  `codeAssoc` and `codeSquash` for registered refactoring equivalences, M1
  and L5; `Q-S1-4 (a)`, `Q-S4-2 (a)`, `Q-S13-1 (a)`, O15, O21, O29; higher
  cubes for multi-site coherent rewrites are deferred post-v1).
- **Algebra** (F6, F7): `fold` on `Nat`, `List` and domain families (`Kind`,
  `Entry`, `Addr`, and closed `Code` at compile time; run-time `Code` trees
  hit `REFUSE_RUNTIME_TREE`, O18). `unfold` into `List` with a `Nat` step
  limit (provided by the host kit). Dual guarded observation (cocells,
  guarded `cofamily` such as `Stream`) is provided since S2 (`Q-S2-4 (a)`,
  O15).
- **Filterable** (F8): `filter` on `Option` and `List` (provided by the
  host kit; used in baseline `termWeight` and retrieval filtering).

## 5. Core types

The table below lists only the types of `design/DESIGN.md` (sections 2, 3
and 5). `List` and `Nat` come from R2. Under ruling `Q-S1-11 (b)`, S1
replaces the kit sample domain in `domain/domain.lang` with five same-shape
stand-in families (`Kind`, `Entry`, `Addr`, `Code`, `Hits (bound)`) so the
seed gate counts hold; S2 gives them cubical types and S4 adds the full
base signature.

| Type | Meaning (design section) | Definition |
|---|---|---|
| `I` | Cubical interval with endpoints `i0` and `i1` (section 2, Methodology) | Ported in S2 (`src/front/check.c`, `src/front/eval.c`; O14 ruled) |
| `F` | Face formula (cofibration `phi` describing an edit region; section 2, Fast apply) | Ruled `Q-S1-2 (a)`: finite set of canonical AST addresses (`Addr` and `AddrRegion = Bag Addr` in `domain/domain.lang`). In S2, cubical faces are `I` terms built with `~`, `/\`, `\/` (no separate `F` surface name) |
| `Partial phi A` | Partial element defined on faces where `phi = 1` (section 2, Fast apply) | In S2, partial elements are systems `[k -> t]` inside `hcomp` and `Glue` (no separate `Partial` surface name; O14 ruled) |
| `Path A x y` | Path type `(i : I) -> A` with endpoint equations (section 2, Methodology) | Ported in S2 (`Path` and `PathP` replace `Eq`, `Q-S2-3 (a)`; `refl`, `sym`, `cong`, `funExt` builtins; `symm`, `trans`, `transport` domain defs) |
| `Code` | Code fragments; quotient cell monad with refactoring paths (section 2, Semantic domain; M1) | Ruled `Q-S1-1 (a)`, `Q-S1-4 (a)` and `Q-S4-2 (a)`: `family Code` in `domain/domain.lang` carries `codeLeaf`, `codeAtom (atomId : Size)`, `codeNode`, refactoring equivalence path `codeAssoc` and set squash `codeSquash`; `codeNorm : Code -> CodeNorm` normalizes up to `codeAssoc` with `codeAssoc` case `refl` |
| `Codebase` | Modular collection of definitions with cubical structure (section 2, Semantic domain; section 3) | Ruled M4, `Q-S1-6 (a)`, `Q-S3-2 (a)` and `Q-S4-1 (a)`: SQLite database `graft.db` (`src/db/schema.h`) on disk and `family Codebase := makeCodebase (cbEntries : FreeMon Code)` (`cbEmpty`, `cbAdd`, `range`) in `domain/domain.lang` |
| `Meaning` | Semantic denotation type for code (section 2, Semantic domain) | Ruled `Q-S1-1 (a)` and `Q-S4-2 (a)`: `family Meaning := makeMeaning (meaningBody : CodeNorm) | meaningSquash ...` in `domain/domain.lang` with set proof `meaningIsSet` and projection `meaningNorm` |
| `Vec` | Embedding vector space with inner product (section 2, Semantic domain) | Ruled M3, `Q-S4-1 (a)` and `Q-S4-2 (a)`: guest builtin `Vec` (`OP_VEC`), 768 signed 16-bit fixed-point components (packed as 192 `u64` words; 1536 bytes in `vectors.vec`), with `vecZero`, `vecFill`, `vecAxis`, `vecAt`, `vecSquash` and `vecIsSet` |
| `Real` | Codomain of `sim` (written as the reals in section 2, Semantic domain) | Ruled M3, `Q-S4-1 (a)` and `Q-S4-2 (a)`: guest builtin `Real` (`OP_REAL`), exact signed 64-bit integer score (magnitude at most `768 * 2^30 < 2^40`, no float), with `realZero`, `realFromSize`, `realNeg`, `realLe`, `realSquash`, `realIsSet` and kit `realOf` |

`Name` is dropped from the guest base types under ruling `Q-S4-1 (a)` because no section 6 operation takes it (names remain SQLite `names` metadata in `src/db/schema.h`).

## 6. Core operations

The table below lists only the operations of `design/DESIGN.md` section 2
(plus cubical composition primitives required by `apply` and laws L1 to
L5). S4 implements the deterministic model-free base signature in guest mode
(`domain/domain.lang`, `src/front/check.c`, `src/front/eval.c`, `src/db/export.c`)
and prunes the unused pontoon checks kept under `Q-S2-6 (a)`; S5 connects the
host models.

| Operation | Type | Meaning (design section) |
|---|---|---|
| `mu` | `Code -> Meaning` | Core denotation fold (`makeMeaning (codeNorm c)`); `codeAssoc` case is `refl` (section 2, Semantic domain; ruled `Q-S1-1 (a)`, `Q-S4-2 (a)`) |
| `embed` | `Code -> Vec` | `embedNorm (codeNorm c)`: reads stored CodeRankEmbed vectors (`vectors(def_hash, model_hash)`) via read-only `Machine.embed_lookup` in store-backed `eval --db`, falling back to the deterministic SHA-256 M1 stub when unbound or absent (`check` keeps lookup NULL; `codeAssoc` case `refl`; section 2, Semantic domain; section 3; ruled M1, `Q-S4-2 (a)`, `Q-S5-1 (a)`) |
| `sim` | `Vec -> Vec -> Real` | Exact 64-bit integer dot product over 768 `int16` components (`\|sim\| <= 768 * 2^30 < 2^40`, no float on any target; section 2, Semantic domain; ruled M3, `Q-S4-1 (a)`) |
| `range` | `Codebase -> FreeMon Code` | Cell-monad collection of definitions in a codebase (`cbEntries`); guest mode refuses kit `List` with `REFUSE_CELL` (section 2, Retrieval; ruled `Q-S4-1 (a)`) |
| `top_k` | `(k : Size) -> (Code -> Real) -> FreeMon Code -> TopK k` | Statically bounded top-`k` selection (`TopK : Size -> Type 0`, `topKItems`, `topKLen`), sorted by descending `Real` score and ascending assoc-normal-form SHA-256 hash tie-break (section 2, Retrieval; ruled `Q-S1-5 (a)`, M3, `Q-S4-1 (a)`, `Q-S4-2 (a)`) |
| `retrieve` | `(k : Size) -> Code -> Codebase -> TopK k` | `top_k k (fun c => sim (embed q) (embed c)) (range cb)` (section 2, Retrieval; ruled `Q-S1-5 (a)`, `Q-S4-1 (a)`) |
| `apply` | `Addr -> Code -> Code -> Option Code -> Code` | Checked candidate filler with deterministic splice fallback and boundary slices `codeOn`/`codeOff` enforcing L2 (on `phi` = snippet, off `phi` = original), paired with cubical `hcomp` box filler `applyFill` (section 2, Fast apply; section 3; ruled M2) |
| `rewrite` | `(k : Size) -> Code -> Addr -> (Code -> Code) -> (Code -> Option Code) -> Codebase -> Codebase` | Pure model-free rewrite step: retrieves top-`k` sites, applies caller proposal and optional candidate via `apply`, and builds the updated `Codebase` (section 2, Retrieval; ruled M4, M5) |
| `meaningCode`, `muRange`, `rewriteMeaning` | `Meaning -> Code`, `Codebase -> FreeMon Meaning`, `(k : Size) -> Meaning -> Addr -> (Code -> Code) -> (Code -> Option Code) -> FreeMon Meaning -> FreeMon Meaning` | Meaning-level section (`CodeNorm` fold via `codeIsSet`), codebase range lift and meaning-side rewrite (`fmMap mu . rewriteEntries . fmMap meaningCode`, using `embedMeaning`; section 2, Compositionality; ruled `Q-S6-1 (a)`, D3) |
| `hcomp`, `hfill`, `compPath`, `compPathAssoc`, `transp`, `Glue` | Cubical TT primitives and domain defs | Open-box filling, internal filler path, path composition (`compPath = trans Code`) and associativity witness (`compPathAssoc` via `codeIsSet`), transport and univalence glueing for refactoring paths (section 2, Methodology, Fast apply, Univalence; S2, S4 and S6) |

Laws discharged by the compiler, `examples/laws-s6.lang`, `build/modeltool` and
the store suite (S6, `Q-S6-1 (a)`, `Q-S6-2 (a)`, `Q-S6-3 (a)`, `docs/PLAN.md`
section 7):

- L1 (path preservation of `embed`): `p : Path Code c c' |- Path Vec (embed c) (embed c')`, discharged by for-all `l1EmbedAssocRefl` and `l1EmbedPreservesPath`, concrete reassociation paths (`l1EmbedLeftRight`, `l1EmbedNested`, `l1EmbedTransport`), and shared stored vector keys on `codeAssoc` (`M1`).
- L2 (boundary equations of `apply`): on `phi = 1` the result equals the snippet `s`; off `phi` the result equals the original `c`, discharged on rewrite-produced entries (splice, accepted candidate and fallback) via `codeOn`/`codeOff` and on host `rewrite` via `apply_check_l2` with deterministic splice fallback (`M2`).
- L3 (type-class morphism): `muRange (rewrite ... cb) = rewriteMeaning ... (muRange cb)`, discharged as closed `refl` terms over `sampleCb` and `sampleCbAssoc` (splice, accepted candidate, fallback and zero-limit).
- L4 (rewrite composition): refactoring step paths compose by `compPath` with `compPathAssoc`, and sequential `langc rewrite` transactions match a single composed `langc rewrite` in final `names` hashes and `txlog.root_hash`.
- L5 (univalence and refactoring): `codeAssoc` is the built-in `Code` refactoring; user definitions whose checked type is `Path Code a b`, `Equiv A B`, or a `ua` / `Glue` path between types are classified as `defs.kind = 'equiv'` and survive `export` then `add`, while unproved equivalences refuse (`PATH_END` or `REFUSE_AXIOM`, `Q-S1-4 (a)`, `Q-S6-2 (a)`).

Exact normal forms use two literal forms in both guest and kit mode.
`realBits N` takes an unsigned 64-bit decimal literal and interprets its
bits as a signed `Real`. `vecBits vHEX` takes exactly 3072 lowercase hex
digits after `v`: 192 packed 64-bit words, each printed most significant
hex digit first. The low 16 bits of each word hold its first component.
These payloads are checked as literal syntax and do not expose guest
`Nat` values. Export uses them for computed scores and nonuniform vectors
in normalized types, so these types round-trip without losing bits.

`rewrite` uses `rewriteEntries` to replace each selected occurrence once
in the original collection order. Unselected entries remain in the
codebase; a zero-limit rewrite returns the original entries.

## 7. Target and instance encoding

An instance is a top-level definition whose type is a data type (F14). In
the S1 kit, `langc build PROG -o OUT` compiles first-order `Nat` and `Flag`
entries to exported functions in one WebAssembly MVP module (`test/gate.sh`
validates 13 modules). Types and universes erase on Wasm. Proof contents
erase completely; in the seed kit their lazy trap flags remain until S2
removes kit trap paths T-1 to T-10 under R1.

In S2, entries with `Flag` inputs return two `i64` values: status, then
value. These modules require the Wasm multi-value extension. Entries with
only `Nat` inputs return one `i64`.

Per `design/DESIGN.md` section 5 and reading M6 (`docs/PLAN.md` section 8),
slices S7 to S9 implement five targets (T1 targets `--wasm`, `--esm` and
`--txn` implemented in S7 under `Q-S7-1` to `Q-S7-4` all (a); T2 proof form
`--riscv` implemented in S8 under `Q-S8-1` to `Q-S8-4` all (a)):

- T1 `--wasm`: `langc [--kit] build PROG [--wasm] -o OUT [--runtime]`
  (default when target flag omitted); WebAssembly 1.0 plus multi-value, with
  no runtime traps; `embed` vectors and `apply` candidates enter as inputs or
  host imports; gated by `wasm-validate` and `build/notraptool`.
- T1 `--esm`: `langc [--kit] build PROG --esm -o OUT` (`src/esm.{c,h}`,
  `Q-S7-1 (a)`, `Q-S7-2 (a)`); standalone JS ES module using 64-bit unsigned
  `BigInt` words with zero `throw` statements, matching Wasm `Flag` ABI
  (`[status, value]` BigInt arrays for entries with a `Flag` parameter, one
  BigInt for other entries, string export names `export { nl_eK as "NAME" }`),
  total `nl_div` (`d === 0n ? x : x / d`) and `nl_mod`
  (`d === 0n ? 0n : x % d`), `nl_load` (`?? 0n`), and bound-checked `nl_store`
  (`0n <= i && i < nl_cap`); gated by `build/esmtool`, `rg` no-`throw` scan
  and `test/run-esm.mjs` on the 3-way differential grid.
- T1 `--txn`: `langc [--kit] rewrite DB FILE --query NAME --k N ... --txn OUT`
  and `langc [--kit] apply-txn DB TXN` (`src/db/txn.{c,h}`, `Q-S7-3 (a)`,
  `Q-S7-4 (a)`, R1 / E-2, M4); dry-run `rewrite` writes one deterministic JSON
  transaction document of schema `graft-lang/txn/v1` (fixed key order:
  `schema`, `checker_hash`, `namespace`, `base_root`, `targets`, `defs`,
  `new_hashes`, `repoints`, `post_root`, `counts`, `laws`) and runs `ROLLBACK`
  leaving `DB` unchanged; `apply-txn` parses with a total integer-only JSON
  reader, checks `schema` and `checker_hash`, model-free re-checks `defs`
  against the `export_text` context, verifies all derived claims before
  `COMMIT`, or rolls back with a typed fault (`"txn"`, `"db"`, `"law"`,
  `"type constraint"` or `"definition"`). `build --txn` is refused with a
  typed `USAGE` fault.
- T2 `--riscv`: `langc [--kit] build PROG --riscv -o OUT` (`src/riscv.{c,h}`,
  `Q-S1-7 (a)`, `Q-S8-1` to `Q-S8-4` all (a)); deterministic static RV64IM
  ELF64 image for SP1 v6.3.1 written via sibling temp file and rename so a
  refused build keeps any existing `OUT`; strict RV64IM opcode allowlist and
  six pinned SP1 syscalls (`0x00` HALT, `0x02` WRITE fd 13, `0x10` COMMIT,
  `0x1A` COMMIT_DEFERRED_PROOFS, `0xF0` HINT_LEN, `0xF1` HINT_READ); `GRAFT`
  `PT_NOTE` entry table (`namesz` 6, type 1); fixed 16-byte `[status u64,
  value u64]` public-value record (0 ok, 1 `Refused` for `Flag` >= 2, 2 bad
  hint) with in-guest SHA-256 commitment epilogue; total division/remainder
  matching Wasm and ESM (`DIV` by 0 returns the dividend, `MOD` by 0 returns 0)
  and static per-entry heap bounds; Nat-word rewrite-core coverage in
  `examples/zkcore.lang` (`hash2`, `hash4`, `topAt`, `splice`, `checkSplice`,
  `checkMid`, `checkOff`) plus refusal `test/ir/zkloop.lang`; gated by
  `build/rvtool`, `build/rvchecktool`, 71 bad rows (`test/rvcheck/expect.txt`
  plus 8 CLI/file rows), 2 ELF byte pins and the 4-way differential grid.
- T2 `--evm`: `langc [--kit] build PROG --evm -o OUT` (`src/evm.{c,h}`,
  `src/base/keccak.{c,h}`, `Q-S1-8 (a)`, `Q-S9-1` to `Q-S9-4` all (a));
  deterministic chain-agnostic Constantinople EVM creation and runtime
  bytecode (493 bytes creation, runtime offset 82, 411 bytes runtime, written
  as lowercase hex plus one trailing newline via sibling temp file
  `.graft-evm.XXXXXX` and rename so refused builds keep any existing `OUT`;
  combining `--evm` with `--wasm`, `--esm`, `--riscv`, `--runtime` or `--txn`
  is refused with `USAGE` exit 2); constructor checks zero callvalue (code 3)
  and `CODESIZE == size + 32` (code 2), storing the 32-byte genesis root in
  slot 0 and deployer `CALLER` in slot 1; slot 2 holds the anchor count and
  the name map stores the latest hash at `keccak256(key . uint256(3))` for
  off-chain `key = SHA-256("graft-lang/name/v1\0" || be64(|ns|) || ns ||
  be64(|name|) || name)`; strict ABI `anchor(bytes32,bytes32,bytes32[3][])`
  (`d6cc9a68`, `1 <= n <= 64`, offset `0x60`, exact size `132 + 96 * n`,
  owner-only root CAS on slot 0, `LOG2 Anchored(bytes32,bytes32,uint256)`
  with `topic1 = post` and data `base || count`, `STOP`) and views `root()`
  (`ebf0c717`), `count()` (`06661abd`), `owner()` (`8da5cb5b`) and
  `nameHash(bytes32)` (`2d3e7ae6`); every refusal reverts with 36 bytes
  `sel(GraftError(uint256)) || uint256(code)` (`697b9a96`, codes 1..5);
  closed Constantinople opcode allowlist (zero `PUSH0`, `INVALID`,
  `SELFDESTRUCT`, `DELEGATECALL`, `CALL*`, `CREATE*`, `TLOAD`, `TSTORE`,
  `MCOPY`), static `PUSH2` jumps to instruction-boundary `JUMPDEST`s,
  EIP-170/3860 size limits; gated by `build/evmtool` (`verify`, `suite`,
  `calldata`, `txn-run`, 42 bad rows, 2 byte pins) and optional Constantinople
  geth `evm` differential (skips cleanly if `evm` absent).

| Type | Encoding |
|---|---|
| `Nat` | Unsigned 64-bit integer (`i64` on Wasm, `BigInt` in ESM, `u64` register/word on RV64IM); S2 removes overflow trap under `Q-S2-1` (O12) |
| `Flag` | 1-bit tag word (`0` = `flagNo`, `1` = `flagYes`); S2 replaces Wasm `flag_guard` trap with total decode (T-5) |
| `Prod`, `Sum`, `Option`, `List`, domain families | Linear-memory heap block with tag word 0 and field words (S2 drops the trap-flag lane, T-2, and proves static heap bounds, T-4) |
| `Vec` | 1536-byte fixed blob of 768 signed 16-bit fixed-point integers (`vectors.vec` in `graft.db`; M3) |
| `Real` | Exact signed 64-bit integer dot product (M3; no float on any target) |
| `Code`, `Codebase` | 32-byte definition hashes and canonical AST blobs in `graft.db` (`defs`, `refs`, `names`, `checks`, `vectors`, `txlog`); `--txn` encodes updates as one JSON object |
| `Eq`, `Path`, `PathP`, `Glue` proofs | Erased completely at run time after S2 deletes proof trap flags (T-2) |
| Anchor state (`--evm`) | Fixed storage slots: slot 0 current 32-byte SHA-256 root, slot 1 owner (`CALLER`), slot 2 anchor count, name map `keccak256(key . uint256(3))` (`Q-S1-8 (a)`, `Q-S9-2 (a)`) |

## 8. Host and target

The host is TinyCC. `PIN` records the pinned toolchain: TinyCC
`0.9.28rc 2026-09-04 mob@0fb54300` (AArch64 Darwin), Node `v23.10.0`,
`wasm-validate 1.0.39` and `wasm-objdump 1.0.39`. The repository was seeded
from `lang-template` commit `5265a2a` (`graft-lang` seed commit `4dba639`).

The codebase database engine (R5, `Q-S1-6 (a)`) is the SQLite amalgamation
`3.54.1` vendored in `vendor/sqlite/` (copied from `notary-lang` commit
`2f8bab8`, verified by SHA-256). TinyCC compiles `vendor/sqlite/sqlite3.c`
in one job (0.123 s, 14.0 MB under `probe/guard.py`, `probe/CAPABILITY.md`)
with `SQLITE_FLAGS` of `Makefile` (listed in `PIN`).
`-DSQLITE_DISABLE_INTRINSIC` is required so TinyCC on AArch64 avoids
`__uint128_t`. In S3, `build/probe/sqlite3.o` links into `build/langc` and
`build/storetool`. `src/db/schema.h` holds the single 6-table schema shared
verbatim by `src/db/db.c` and `probe/sqlite-probe.c` (`Q-S3-2 (a)`): `defs`,
`refs`, `names`, `checks` (with `checker_hash`), `vectors` (1536-byte fixed
blob) and `txlog` (with `root_hash`), plus index `defs_type`. Every open sets
`PRAGMA busy_timeout = 1000`, enables and reads back `PRAGMA foreign_keys =
ON`, verifies `PRAGMA user_version = 1`, and maps SQLite errors into the
typed total fault `DbFault` (`Ok`, `Busy`, `Full`, `Corrupt`) per R1 / E-3.
`make probe-sqlite` stays green and prints `PROBE OK sqlite 3.54.1
user_version 1 tables 6 defs 1 foreign_keys 1`.

S3 hashing, transaction and CLI design readings (`Q-S3-1 (a)`, `Q-S3-2 (a)`):

- Hash function and domain tags (`src/base/sha256.{c,h}`, `src/db/tree.{c,h}`,
  `src/db/store.{c,h}`, `src/db/checkerhashtool.c`): FIPS 180-4 SHA-256
  prefixed by an ASCII tag and one `0x00` byte. Tag `graft-lang/def/v1` hashes
  canonical syntax-tree bytes (`type_hash` over the quoted type tree;
  `def_hash` over the canonical term tree followed by `type_hash`, with
  program references replaced by their 32-byte hashes and binder names, spans
  and comments excluded). Tag `graft-lang/checker/v1` hashes the ordered
  checker source list (`domain/domain.lang`, `src/db/tree.{c,h}` and the
  checker files of `src/front/`, each as path, NUL, 8-byte big-endian length
  and file bytes) into `build/checker_hash.h`. Tag `graft-lang/root/v1` hashes
  every `names` row in `(namespace, name)` order, each as 8-byte big-endian
  length-prefixed namespace, 8-byte big-endian length-prefixed name and the
  32-byte hash; an empty codebase has a defined root hash.
- `txlog` encoding under `Q-S3-2 (a)` (no `verb` or `names` column): `counts`
  stores one JSON object with `"verb"`, `"ns"`, the integer counts and
  `"affected"` (the JSON array of touched names); `repointed` stores a JSON
  array of `{"ns","name","old","new"}` objects (plus `"old_name"` for
  `rename`); `new_hashes` stores a JSON array of lowercase 64-char hex hashes;
  `root_hash` stores the 32-byte codebase root hash after the transaction.
- Positional CLI (`src/main.c`): `langc [--kit] add DB FILE` (namespace = the
  file stem of `FILE`, e.g. `codebase.lang` -> `codebase`), `langc [--kit]
  rename DB NS OLD NEW` (1-row `names` update plus 1-row `txlog` insert;
  definition hashes unchanged), `langc [--kit] export DB DIR` (writes one
  `DIR/<namespace>.lang` per namespace in hash-dependency order; re-adding
  the exported view gives identical definition hashes) and `langc [--kit]
  query DB KIND [ARG]` (`name`, `hash`, `refs`, `callers`, `dependents`,
  `type`, `find-by-signature`, `history`, emitting one JSON object per line).
  Failures run `ROLLBACK` and print one JSON fault line naming `fault`,
  `hash`, `name`, `constraint` and `kind`.
- Update rules (`src/db/store.c`): every `add` records `(hash, checker_hash,
  'typed', 'ok', 0)` in `checks`. A same-type update rehashes transitive
  outside dependents in the same namespace via `tree_map_refs` with no checker
  call (carrying forward only `kind = 'typed'` check rows) only when their
  cached `checks` row matches the active `checker_hash` and their stored type,
  term and term-referenced types stay in the strictly non-dependent
  simply-typed fragment with no mutated defs in lambda annotations. A changed
  `checker_hash`, an updated universe-bearing definition, or any dependent
  outside that simply-typed fragment triggers a full re-check. A type change
  with an outside dependent refuses with `"type constraint"` and runs
  `ROLLBACK` unless the same file updates every affected dependent.

The two host models (R4, each at most 3 GB on disk; card licenses read via
WebFetch on 2026-12-08 under `Q-S1-10 (a)`):

- Embed (M1): `hf.co/brandtcormorant/CodeRankEmbed-Q8_0-GGUF:Q8_0` (146 MB,
  license `mit`, `nomic-bert`, 768 dimensions, local Ollama context 2048 vs
  card context 8192, query prefix `Represent this query for searching
  relevant code`).
- Apply (M2): `hf.co/Kortix/FastApply-1.5B-v1.0_GGUF:Q8_0` (1.6 GB, license
  `apache-2.0`, `qwen2`, 32768 context, `<updated-code>` output tags).
- Transport (M7): local plain-HTTP/1.1 Ollama client (`src/model/http.{c,h}`)
  with an in-process `NetOps` shim table (`sh_getaddrinfo`, `sh_socket`,
  `sh_connect`, `sh_getsockopt`, `sh_poll`, `sh_recv`, `sh_send`, `sh_close`),
  fixed loop bounds, monotonic deadlines, 4 MiB response cap,
  `SO_NOSIGPIPE`/`MSG_NOSIGNAL` and typed `ModelFault` enum (zero `abort`,
  `exit`, `_Exit`, `assert`, `float` or `double` in `src/model/`).
- Prompt templates (ruling `Q-S5-1 (a)`): pinned files
  `models/coderankembed.prompt` (59 bytes) and `models/fastapply.prompt`
  (596 bytes), hashes in `PIN`. `model_hash` uses domain tag
  `graft-lang/model-hash/v1` over model id bytes, one NUL byte and template
  bytes. Embed input is capped at 2046 bytes on a UTF-8 boundary (sound bound
  for the 2048-token local context with 2 special tokens). JSON embedding
  vectors decode in exact integer arithmetic (refusing `NaN`, `Infinity`,
  non-numbers and length != 768), L2-normalize without float and quantize to
  768 signed `int16` lanes packed little-endian into 1536 bytes.
- Store and CLI binding (M1, M2): `langc [--kit] add DB FILE [--embed-url URL]`
  computes all definition vectors before `BEGIN IMMEDIATE` and writes defs and
  `vectors` rows in one transaction, refusing as a whole with `"kind":"model"`
  and writing nothing on any fault. `langc [--kit] eval [--db DB]` attaches a
  read-only `EmbedStoreIndex` to `Machine.embed_lookup` (NULL in `check`),
  preserving L1 (`codeAssoc`) and falling back to the S4 stub on missing rows.
  `langc [--kit] apply --url URL --orig FILE --snippet FILE --phi-off N
  --phi-len N` builds the ChatML prompt from `fastapply.prompt`, parses
  `/api/generate` (including `\u003c`/`\u003e` escapes), extracts
  `<updated-code>...</updated-code>`, verifies both L2 boundary equations
  (off `phi` = original, on `phi` = snippet) and falls back cleanly to the
  deterministic splice (`MODEL` or `SPLICE`) on any fault or violation.
  `langc [--kit] rewrite DB FILE --query NAME --k N [--apply-url URL]
  [--apply-model ID] [--apply-template PATH] [--embed-url URL] [--embed-model ID]
  [--embed-template PATH]` (S6, `Q-S6-4 (a)`, M4, M5, D1, D2) retrieves top-`k`
  targets in M3 order (score descending, definition hash ascending) over stored
  vectors in `NS = file_namespace(FILE)` using the stored vector of `NAME` (no
  network for retrieval), refuses any proposal name outside top-`k` with
  `"kind":"definition"` and `"constraint":"not retrieved"`, applies FastApply
  (or public deterministic `apply_splice` when `--apply-url` is absent) over
  each target body span `phi` with `apply_check_l2` verification, type-checks
  context plus candidates using one read snapshot, optionally embeds all new,
  rehashed and rechecked definitions before `BEGIN IMMEDIATE` (D6), ends the
  read transaction, and re-reads target snapshots inside
  `BEGIN IMMEDIATE` (faulting `"kind":"db"`, `"constraint":"stale target"` on
  concurrent target change), verifies the codebase name-map root (faulting
  `"constraint":"stale codebase"` if context changed), writes `defs`
  (`'term'` or `'equiv'`), `refs`, `names`,
  `checks` (`'typed'` and `'law'` under `CHECKER_HASH`), optional `vectors` and
  one `txlog` row (`"verb":"rewrite"`), or rolls back completely with one JSON
  fault line (`definition`, `law`, `type constraint`, `db`, `model` or `txn`).
  With `--txn OUT` (S7, `Q-S7-3 (a)`), `rewrite` runs the same transaction in
  dry-run mode, writes one deterministic `graft-lang/txn/v1` JSON document
  (refusing 0-repoint rewrites with `"kind":"txn"`, `"constraint":"empty
  transaction"`), and executes `ROLLBACK` leaving `DB` unchanged.
  `langc [--kit] apply-txn DB TXN` (S7, `Q-S7-4 (a)`, `src/db/txn.{c,h}`)
  parses `TXN` with a total integer-only JSON reader (depth cap 32, size cap
  4 MiB, item cap 65536), verifies `schema`, `checker_hash == CHECKER_HASH`,
  `base_root`, model-free `export_text` context plus `defs` type-check, and
  derived `new_hashes`, `repoints`, `post_root` and `counts` inside
  `BEGIN IMMEDIATE` before `COMMIT` (or rolls back with `"txn"`, `"db"` /
  `"stale codebase"`, `"law"`, `"type constraint"` or `"definition"`).
  `make check` uses only deterministic fault-injected shims (`build/modeltool`);
  a live Ollama smoke test is optional and manual.

The agent CLI surface (A1, S10, `Q-S10-1` to `Q-S10-4` all (a), keeping
`CHECKER_FILES` and `CHECKER_HASH` untouched):

- Canonical formatter (`src/fmt.{h,c}`, `Q-S10-1 (a)`): `langc [--kit] fmt
  [--check] PROG` lexes, parses (`ORIGIN_PROGRAM`) and prints canonical surface
  syntax iteratively on left spines with minimal parentheses (precedence levels
  L0 to L5) and merged binder and field runs, stripping `--` comments and
  self-verifying the AST round-trip in isolated scratch arenas (`FMT_INTERNAL`
  on mismatch). Default writes canonical output to stdout; `--check` exits 0 if
  byte-equal or 1 with `FMT_DIFF` without touching disk; `-i` is refused with
  `USAGE` (exit 2). Formatting is idempotent across `domain/domain.lang` and
  all 34 examples and invariant under `langc add` database hashes.
- Structured check output (`src/check_json.{h,c}`, `docs/CHECK-JSON.md`,
  `Q-S10-2 (a)`): `langc [--kit] check --json PROG` prints one single-line
  `graft-check-v1` JSON object to stdout (`schema`, `ok`, `counts` with
  `parsed`, `typed` and `laws` over `ORIGIN_PROGRAM` defs, and `diagnostics`
  with `code`, `def`, `line`, `col`, `message` and `hint`) while keeping
  standard stderr diagnostics. Exit codes: 0 accepted, 1 lex/parse/check/OOM
  refusal (JSON + stderr), 2 IO/IO_SIZE (JSON with zero counts + stderr) or
  `USAGE` (empty stdout + stderr). A strictly sorted 56-row static hint table
  plus non-empty fallback covers every literal diagnostic code in `src/`.
- Read-only MCP server (`src/jsonin.{h,c}`, `src/mcp.{h,c}`, `Q-S10-3 (a)`):
  `langc [--kit] [--db DB] mcp` serves newline-delimited JSON-RPC 2.0 over
  stdio (`SIGPIPE` ignored; default DB `graft.db`, opened `DB_OPEN_READ` per
  call, zero disk writes, zero network or model calls). Strict integer-only
  RFC 8259 parsing enforces 1 MiB line/source cap, depth cap 32, duplicate-key
  and invalid-UTF-8 refusal, 64 MiB per-request arena and 16 MiB query output
  cap. Supports MCP protocol versions `2025-11-25`, `2025-06-18`, `2025-03-26`
  and `2024-11-05` (`serverInfo` `graft-langc`/`s10`), methods `initialize`,
  `notifications/initialized`, `ping`, `tools/list` and `tools/call`, and 7
  read-only tools (`readOnlyHint: true`): `check`, `fmt`, `query` (optional
  `arg` for `history`), `callers`, `dependents`, `type` and
  `find_by_signature`. Zero `abort`, `exit`, `_Exit`, `assert`, `strtod`,
  `strtof`, `getenv`, `raise`, `float` or `double` in `src/fmt.c`,
  `src/check_json.c`, `src/jsonin.c` or `src/mcp.c`.

The facts from `probe/CAPABILITY.md` that set the design:

- `langc` takes one program file only, with no `import` and no `--json` or
  database subcommands (sections 1, 2, 5; O20).
- `natAdd` and `natMul` trap on u64 overflow (`EVAL_OVERFLOW`, Wasm `trap`)
  and Wasm traps on `Flag` values above 1 (sections 1, 4; O12).
- The evaluator stops at 20000000 steps (`EVAL_FUEL`, 673.2 MB) and depth
  2000 (`EVAL_DEPTH` on `d1000`, while Wasm runs `d1000` cleanly; sections
  3, 6; O13).
- The host kit provides `Eq` only and has no cubical `Path` (section 9;
  O14).
- Only `domain/domain.lang` can declare a family (`REFUSE_DATA`),
  constructors take parameter arguments first, and run-time folds over
  two-branch trees refuse with `REFUSE_RUNTIME_TREE` (section 7; O18).
- SQLite `PRAGMA foreign_keys` is per connection and must be enabled on
  every open (SQLite section; O17).

Output checks (`make check` via `test/gate.sh`, `test/review.sh`,
`build/fronttool`, `build/pathtool`, `build/notraptool`, `build/esmtool`,
`build/rvtool`, `build/rvchecktool`, `build/evmtool`, `build/storetool`,
`build/modeltool`, `build/fmttool`, `build/mcptool` and
`build/checkerhashtool`): TinyCC `-Wall -Werror` and Clang `-Wall -Wextra
-Wswitch-enum -Werror` clean across all 14 targets; 34 examples check
(including guest `examples/base-signature.lang`, guest `examples/laws-s6.lang`,
kit `examples/sim-bounds.lang` and kit `examples/zkcore.lang`), 16 parse
refusals, 147 check refusals (including S6 unproved L5 equivalence rows
`s6-unproved-equiv.lang` and `s6-axiom-equiv.lang`), 8 kit-only refusals, 130
evals, 34 IR lowerings, 7 IR refusals (including `test/ir/base-sim.lang` and
`test/ir/zkloop.lang`), 2 golden IR lowerings, 3 notrap module checks, 10
notrap bad rows, 13 ESM bad rows, 12 spine evals, 37 Wasm modules pass
`wasm-validate`, `build/notraptool` and `wasm-objdump -x` (with explicit
`--wasm` byte-identical to `-o`), 37 ESM modules pass `build/esmtool` and `rg`
no-`throw` scans (with Flag ABI shape verified), 37 RISC-V ELF64 modules pass
ELF magic and `build/rvtool --check` allowlist verification, 3842 four-way
differential cases compare `langc eval`, Wasm, ESM and RISC-V with 0
mismatches, 0 traps and 0 throws, 14 `zkcore` rewrite-core checks, 7 `--riscv`
IR refusal checks (no output created), 2 deterministic ELF64 byte pins
(`natops.elf`, `algebra.elf`), 71 RISC-V bad rows (`test/rvcheck/expect.txt`
plus 8 CLI/file rows), 28 in-process + 2 `--cli` `build/rvchecktool` rows, the
SQLite probe passes, 29 store checks pass (15 S3 store checks including host
top-`k` tie-break order, S4 guest/kit `export` -> `add` round-trip, S5
`src/model/` R1 static scan, S5 pinned template hashes, `build/modeltool`
deterministic fault-injection, atomic rewrite and `--txn`/`apply-txn` checks
(0 failed), S5 CLI `eval --db` / `add --embed-url`, S6 `equiv` kind
classification and `export` -> `add` round-trip, S6 CLI `rewrite` commit +
`law` checks + post-rewrite `export` -> `add` hash stability, S6 `rewrite`
refusals and rollbacks including law violation and `block-txlog`, S6 L4
sequential vs composed `rewrite` `txlog` chain, S6 `src/db/` R1 static scan
covering `src/db/txn.c`, S7 `--txn` dry-run emit + `apply-txn` commit matching
direct `rewrite`, S7 replay stale-codebase and 0-repoint refusals, S7
`apply-txn` rollbacks across malformed, truncated, schema, checker hash, empty
repoints, claim mismatch and law violation, and S7/S8/S9 R1 static scans over
`src/wasm.c`, `src/esm.c`, `src/riscv.c`, `src/evm.c` and `src/base/keccak.c`),
8 EVM CLI refusals, 2 EVM byte pins, 54 EVM suite checks, 42 EVM bad rows, 21
EVM `txn/v1` checks, 10 optional Constantinople geth `evm` differential checks,
S10 fail-closed R1 static scans (`src/fmt.c`, `src/check_json.c`,
`src/jsonin.c`, `src/mcp.c`), `build/fmttool unit` and `fixed` across 35 files
(0 skipped, 0 diffs), 16 `fmt` CLI checks (including `add` DB hash invariance),
48 `check --json` checks (including 56 hints / 0 missing), `build/mcptool unit`
and `serve` (45 requests / 23 tool calls / 23 error checks, DB SHA-256
read-only invariance) plus 5 `mcp` CLI refusals, S11 fail-closed R1 static
scans (`test/skilltool.c`, `test/tokcount.c`), `skill` (5 examples, 31 commands
replayed, 4 targets verified, 0 failed), `tokens` (15 files counted, table
reproduced), S12 fail-closed R1 static scans (`src/serve*.c`, `src/base64.c`,
`src/rvexec.c`, `gen/assets.c`, `test/servetool.c`, `test/disctool.c`), S13
shipped-source R1 static scan (`r1 shipped scan: 35 files checked, 1 allowed
comment`, covering all 75 shipped `src/` files), `serve stdio` (22 rows + 11
CLI refusals), `serve pay` (53 rows), `discovery` (5 files, 4 served routes
matched, 0 failed), a dash scan forbids U+2013 and U+2014 outside
`design/DESIGN.md`, and review, domain and path regressions pass. There is no
axiom report because kit rule R2 (`REFUSE_AXIOM`) refuses every axiom in a
program.

## 9. Open items

O1 to O11 are the S1 rulings `Q-S1-1` to `Q-S1-11` (`docs/PLAN.md` sections
1 and 11; verbatim answers in `graft-lang-work/USER-ASK.md` section 6). O12
to O19 are the eight later-slice questions of `docs/PLAN.md` section 11.
O20 records the host CLI gap found by the probe. O21 records `Q-S4-2`; O22
to O29 record the S6 to S13 ruling sets. O1 to O11 were implemented across
S1 to S12. Every O-row is closed (S13).

- O1 (`Q-S1-1`). Scope of `Code`, `Meaning` and `mu`. RULED 2026-12-08
  (USER): (a) `Code` is `graft-lang` definitions only in v1; `Meaning` is
  the typed core denotation; `mu` is the core evaluator.
- O2 (`Q-S1-2`). Representation of face formulas `phi`. RULED 2026-12-08
  (USER): (a) `phi` is a finite set of syntax tree addresses into the
  canonical AST.
- O3 (`Q-S1-3`). Readings M1 to M7 (`embed`, `apply`, fixed-point
  `Vec`/`sim`, `Codebase`/`rewrite`, frontier input, per-target split,
  Ollama HTTP shims). RULED 2026-12-08 (USER): (a) all seven readings
  confirmed.
- O4 (`Q-S1-4`). Evidence for registered refactoring equivalences (law L5).
  RULED 2026-12-08 (USER): (a) built-in verified equivalences, and user
  equivalences proved by a cubical `Path` or `Glue` proof term.
- O5 (`Q-S1-5`). Form of `k` in `top_k`. RULED 2026-12-08 (USER): (a) `k`
  is a static bound in the type.
- O6 (`Q-S1-6`). Codebase database engine (R5). RULED 2026-12-08 (USER):
  (a) SQLite amalgamation `3.54.1` built by TinyCC with
  `-DSQLITE_DISABLE_INTRINSIC`.
- O7 (`Q-S1-7`). RISC-V zkVM ELF target ABI (T2). RULED 2026-12-08 (USER):
  (a) static RV64IM ELF64 for SP1 v6.3.1 with its six pinned syscalls.
- O8 (`Q-S1-8`). EVM bytecode contract shape (T2). RULED 2026-12-08 (USER):
  (a) root-hash and name-repoint anchor contract as chain-agnostic EVM
  bytecode.
- O9 (`Q-S1-9`). Payment and funding placeholders (A1). RULED 2026-12-08
  (USER): (a) placeholder prices ($0.01 to $0.20 per call), native
  `langc serve` built by TinyCC, and account-wide `FUNDING.yml`, until the
  USER gives the values.
- O10 (`Q-S1-10`). Model card fetch permission (R4). RULED 2026-12-08
  (USER): (a) permitted; licenses read via WebFetch on 2026-12-08
  (CodeRankEmbed `mit`, FastApply `apache-2.0`; raw-byte template check in
  O19).
- O11 (`Q-S1-11`). S1 handling of the kit sample domain. RULED 2026-12-08
  (USER): (b) S1 replaces the kit sample domain with a same-shape baseline
  (`Kind`, `Entry`, `Addr`, `Code`, `Hits (bound)`); S2 gives the baseline
  its cubical types.
- O12 (`Q-S2-1`, `Q-S2-5`). Arithmetic with no overflow trap, total ABI
  decode and Wasm div/rem guard (kit trap sites T-1 to T-9). RULED
  2026-12-09 (USER): `Q-S2-1 (a)` (`AddFits`/`MulFits` evidence in the
  type; total `Flag` ABI decode returning `Refused`; static heap bound) and
  `Q-S2-5 (a)` (keep guarded `i64.div_u`/`i64.rem_u` behind `divisor()`,
  checked by `build/notraptool`; refuse unguarded div/rem and signed
  `div_s`/`rem_s`). Implemented in S2.
- O13 (`Q-S2-2`). Evaluator step limit (`EVAL_FUEL`, 20000000 steps) and
  depth limit (`EVAL_DEPTH`, 2000 levels) under R1 (kit trap site T-10).
  RULED 2026-12-09 (USER): (a) structural recursion with a static step
  bound; a limit is a compiler diagnostic, never a program result.
  `CORE_TRAP`, `VAL_TRAP` and `EVAL_OVERFLOW` deleted in S2.
- O14 (`Q-S2-3`). Relation of `Eq` to `Path` after the Cubical TT kernel
  port. RULED 2026-12-09 (USER): (a) `Path` replaces `Eq`; kit names
  (`refl`, `sym`, `symm`, `trans`, `transport`, `cong`) stay as builtins or
  domain defs over `Path`. Implemented in S2.
- O15 (`Q-S2-4`, `Q-S2-6`). Cell monad reading (row CM, `REFUSE_CELL`),
  cocell reading and S2 port scope. RULED 2026-12-09 (USER): `Q-S2-4 (a)`
  (carry over the `notary-lang` and `trustee-lang` reading without change)
  and `Q-S2-6 (a)` (port `notary-lang` S2 source as is so its checks and
  tests stay as regressions; S4 prunes what the base signature replaces).
  Implemented in S2.
- O16 (`Q-S3-1`). Definition hash function and canonical tree input
  encoding (32-byte keys in `probe/sqlite-probe.c`). RULED 2026-12-09
  (USER): (a) SHA-256 over the canonical tree bytes with a domain tag
  (32-byte keys). Implemented in S3.
- O17 (`Q-S3-2`). Schema detail (`WITHOUT ROWID`, `txlog` columns,
  `vectors` key) and per-connection `PRAGMA foreign_keys = ON`.
  Probe-forced (`probe/CAPABILITY.md` SQLite section): SQLite resets
  `foreign_keys` per connection, so every open in S3 must set it alongside
  `PRAGMA busy_timeout = 1000` and `PRAGMA user_version = 1`. RULED
  2026-12-09 (USER): (a) the schema of `probe/sqlite-probe.c` as S1 leaves
  it. Implemented in S3.
- O18 (`Q-S4-1`). Host form and signatures of the other base names (`Real`,
  `Name`, `top_k`, `range`), indexed/parametric families, and run-time form
  of branching `Code` trees. Probe-forced (`probe/CAPABILITY.md` section 7;
  `formers/tcc-wasm.md` F6, F15): only `domain/domain.lang` can declare a
  family (`REFUSE_DATA`), constructors take parameter arguments first, and
  run-time folds over two-branch trees refuse with `REFUSE_RUNTIME_TREE`.
  RULED 2026-12-09 (USER): `Q-S4-1 (a)` (`docs/PLAN.md` section 1): `Real` is the
  exact signed `i64` score, `Vec` is 768 x `int16` fixed point, `sim` is the
  exact `i64` dot product (bound `768 * 2^30`, no float), `Name` stays only
  if an operation uses it, `top_k` has the static `k` in its type, and
  `range : Codebase -> FreeMon Code`. S4 also prunes the unused pontoon
  checks of `Q-S2-6 (a)`. Implemented in S4.
- O19 (`Q-S5-1`). Byte-exact prompt templates and embed context length
  alignment (CodeRankEmbed card 8192 vs local Ollama 2048; S1 fetched the
  cards through a summary model, not raw bytes). RULED 2026-12-09 (USER):
  (a). Pinned template files in `models/`, `model_hash` over model id and
  template bytes, embed input cap 2048 tokens, gate on fault-injected
  shims only (live Ollama smoke test manual). Implemented in S5.
- O20. Single-file CLI input and absent database, target and agent
  subcommands. Probe-forced (`probe/CAPABILITY.md` sections 1, 2 and 5):
  `langc` accepted one file only, rejected `import` and `--json`, and output
  text or Wasm only. Database verbs (`add`, `rename`, `export`, `query`) are
  implemented in S3; S7 implemented T1 targets (`--wasm`, `--esm`, `--txn` and
  `apply-txn`); T2 proof forms were implemented in S8 (`--riscv`) and S9
  (`--evm`), completing M2; S10 implemented the agent CLI verbs (`fmt`,
  `check --json`, `mcp`); S12 implemented `serve`. Closed in S12.
- O21 (`Q-S4-2`). Law L1 on the HIT `Code` for `embed`, `mu` and `top_k`.
  RULED 2026-12-09 (USER): (a) `Vec` and `Real` get total builtin set
  proofs (`vecIsSet`, `realIsSet`: finite data with decidable equality);
  `embed`, `mu` and `top_k` are folds over `Code` into those sets; the M1
  stored-vector key is an assoc-normal-form hash, so the `codeAssoc` case
  is `refl`. Implemented in S4.
- O22 (`Q-S6-1` to `Q-S6-4`). S6 laws L1 to L5 discharge form, L5 `equiv`
  classification, L4 composition scope and atomic `rewrite` CLI. RULED
  2026-12-10 (USER): all (a), with defaults D1 to D3 (`docs/PLAN.md` sections
  1 and 11). Implemented in S6.
- O23 (`Q-S7-1` to `Q-S7-4`). S7 T1 run targets `--wasm`, `--esm` (Flag ABI,
  total DIV/MOD, heap bounds, `build/esmtool`) and `--txn` / `apply-txn`
  (`graft-lang/txn/v1` schema, full model-free re-derive, `"txn"` faults).
  RULED 2026-12-10 (USER): all (a) (`docs/PLAN.md` sections 1, 8 and 11).
  Implemented in S7.
- O24 (`Q-S8-1` to `Q-S8-4`). S8 T2 proof form `--riscv` (`langc build PROG
  --riscv -o OUT`, temp+rename, `GRAFT` `PT_NOTE`, DIV/0 = dividend and MOD/0
  = 0 with Wasm static heap policy, fixed 16-byte `[status, value]` SP1
  v6.3.1 SHA-256 public-value commit epilogue, `examples/zkcore.lang` Nat-word
  rewrite core and `test/ir/zkloop.lang` refusal). RULED 2026-12-10 (USER):
  all (a) (`docs/PLAN.md` sections 1, 8 and 11). Implemented in S8.
- O25 (`Q-S9-1` to `Q-S9-4`). S9 T2 proof form `--evm` (`langc build PROG
  --evm -o OUT`, lowercase hex + newline via temp+rename, 32-byte genesis root
  constructor argument; owner-only root CAS in slot 0, owner slot 1, count
  slot 2, name map `keccak256(key . 3)`, `LOG2 Anchored`; strict ABI `anchor`
  1..64 rows + `root`/`count`/`owner`/`nameHash` and total
  `GraftError(uint256)` revert codes 1..5; Constantinople opcode allowlist
  with no `PUSH0`, static `PUSH2` jumps, `build/evmtool` verifier + in-process
  interpreter + `calldata TXN` + optional geth `evm` differential). RULED
  2026-12-10 (USER): all (a) (`docs/PLAN.md` sections 1, 8 and 11).
  Implemented in S9.
- O26 (`Q-S10-1` to `Q-S10-4`). S10 M3 agent CLI (`langc [--kit] fmt [--check]
  PROG` AST canonical printer with AST round-trip self-check and `add` hash
  invariance; `langc [--kit] check --json PROG` `graft-check-v1` schema with
  `parsed`/`typed`/`laws` counts, `line`/`col` locations, 56-code sorted hint
  table and `docs/CHECK-JSON.md`, keeping `CHECKER_FILES` and `CHECKER_HASH`
  untouched; `langc [--kit] [--db DB] mcp` read-only stdio NDJSON JSON-RPC 2.0
  server with strict integer-only RFC 8259 parser, bounded caps and 7 read-only
  tools; separate `build/fmttool` and `build/mcptool` harnesses and R1 static
  scans over `src/fmt.c`, `src/check_json.c`, `src/jsonin.c` and `src/mcp.c`).
  RULED 2026-12-10 (USER): all (a) (`docs/PLAN.md` sections 1, 9 and 11).
  Implemented in S10.
- O27 (`Q-S11-1` to `Q-S11-4`). S11 M3 agent documentation and offline token
  comparison (`SKILL.md` with YAML front matter and 5 graded guest-mode
  examples `examples/skill/g1.lang` to `g5.lang` verified verbatim by C99
  `test/skilltool.c` (`build/skilltool`), checked with `langc check` and
  `langc fmt --check`, with all 31 `$ build/langc ...` command blocks replayed
  and all 4 G5 build targets verified in `test/gate.sh`; final `AGENTS.md` and
  final `README.md` when-to decision table; C99 `test/tokcount.c`
  (`build/tokcount`) offline lexical and `ceil(bytes / 4)` counter over
  `examples/skill/g1..g5.lang` and static `test/baseline/g1..g5.{py,rs}`,
  reproduced byte for byte against `docs/TOKENS.md` without calling `python3`
  or `rustc` in `test/gate.sh`; `CHECKER_FILES` and `CHECKER_HASH` untouched).
  RULED 2026-12-10 (USER): all (a) (`docs/PLAN.md` sections 1, 9 and 11).
  Implemented in S11.
- O28 (`Q-S12-1` to `Q-S12-4`). S12 M3 discovery and x402 v2 payment manifests
  (`langc [--kit] [--db DB] serve (--stdio | --port N) --config FILE [--log
  FILE]` in `src/serve*.{c,h}`, `src/base64.{c,h}`, `src/assets.h`,
  `gen/assets.c`, and `src/rvexec.{c,h}` moved from `test/rvtool.c`; 4 free
  build-time-embedded GET routes `/llms.txt`, `/openapi.yaml`,
  `/.well-known/ai-donate.json`, `/server.json` and 3 paid POST routes
  `/v1/verify-txn` dry run via `TxnApplyRequest.dry_run` returning 503 before
  402 when `--db` is absent, `/v1/check-laws` via `check_json_run`, and
  `/v1/replay-apply` deterministic SP1 RV64IM ELF64 re-execution check, not a
  cryptographic proof; x402 v2 `PAYMENT-REQUIRED` / `PAYMENT-SIGNATURE` /
  `PAYMENT-RESPONSE`, v1 `X-PAYMENT` refused, loopback facilitator through
  `NetOps` of `src/model/http.c`, `--stdio` never pays; `server.json`,
  `docs/openapi.yaml`, `docs/SERVE.md`, `docs/serve.example.json`, `llms.txt`,
  `.well-known/ai-donate.json`, `funding.json`, no repo `.github/FUNDING.yml`,
  version `0.12.0` across manifests and MCP `serverInfo`; `build/servetool`
  and `build/disctool` with S12 R1 static scans; `CHECKER_FILES` and
  `CHECKER_HASH` untouched). RULED 2026-12-10 (USER): all (a) (`docs/PLAN.md`
  sections 1, 9 and 11). Implemented in S12.
- O29 (`Q-S13-1` to `Q-S13-3`). S13 M3 close and full gate audit (restate
  `docs/PLAN.md` section 4 domain cell reading as built and defer higher cubes
  for multi-site coherent rewrites post-v1; add S13 R1 static scan in
  `test/gate.sh` over all 35 remaining shipped `src/` files with explicit paths
  and a gate-side exact-text allowance for the pinned comment at
  `src/front/eval.c:1614`, so all 75 shipped `src/` files are scanned; change
  S10, S11 and S12 `if rg` scans to require exit status 1; keep the 13
  pre-S11 host-side harness files unscanned and state the exclusions including
  `test/rvchecktool.c:739` `getenv` in `docs/VALIDATION.md`; `CHECKER_FILES`
  and `CHECKER_HASH` untouched). RULED 2026-12-10 (USER): all (a)
  (`docs/PLAN.md` sections 1, 4 and 11). Implemented in S13.

## 10. Milestones

| Milestone | Content |
|---|---|
| M0 | S0 seed; S1 rulings, host probe (`probe/CAPABILITY.md`), SQLite probe, S1 domain baseline, filled `SPEC.md`; S2 Cubical TT kernel port, R1 no-trap checker (removing T-1 to T-10) and cubical domain baseline |
| M1 | S3 SQLite codebase DB (`graft.db`) and atomic transactions; S4 base signature without models; S5 host models (CodeRankEmbed Q8_0, FastApply-1.5B Q8_0, Ollama HTTP shims); S6 `rewrite` transactions and laws L1 to L5 |
| M2 | S7 run targets (`--wasm` no-trap, `--esm` no-`throw`, `--txn` JSON transaction); S8 RISC-V zkVM ELF (`--riscv`, SP1 v6.3.1); S9 EVM anchor bytecode (`--evm`) |
| M3 | S10 agent CLI (`fmt`, `check --json`, `mcp`); S11 docs and token comparison (`SKILL.md`, `AGENTS.md`, `docs/TOKENS.md`); S12 discovery and x402 payment manifests (`langc serve`, `server.json`, `docs/openapi.yaml`, `llms.txt`, `.well-known/ai-donate.json`, `funding.json`); S13 close and full gate audit |

Status (plan closed in S13, 2026-12-10): M0 (S0 `4dba639`, S1 `6613505`, S2
`fb52e86`), M1 (S3 `eabca38`, S4 `93678b2`, S5 `9b76190`, S6 `012fd9c`), M2
(S7 `479819a`, S8 `cba72f3`, S9 `617497b`) and M3 (S10 `8345e39`, S11
`4e0fb59`, S12 `1f6ac98`, S13 close) are complete. S12 adds the native HTTP/1.1 +
x402 v2 server `langc serve` and machine-readable discovery and funding
manifests under rulings `Q-S12-1` to `Q-S12-4` (all (a)), keeping
`CHECKER_FILES` and `CHECKER_HASH` untouched: `src/serve.{c,h}`,
`src/serve_cfg.{c,h}`, `src/serve_net.{c,h}`, `src/base64.{c,h}`,
`src/rvexec.{c,h}`, `src/assets.h`, `gen/assets.c`, `TxnApplyRequest.dry_run`,
`server.json`, `docs/openapi.yaml`, `docs/SERVE.md`, `docs/serve.example.json`,
`llms.txt`, `.well-known/ai-donate.json`, `funding.json` (no repo
`.github/FUNDING.yml`), version `0.12.0` aligned across manifests and MCP
`serverInfo`, and C99 `test/servetool.c` (`build/servetool`) plus
`test/disctool.c` (`build/disctool`), gated across 18 TinyCC + Clang targets,
22 `--stdio` serve rows, 11 serve CLI refusals, 53 `servetool` paid/socketpair/
NetOps rows, 5 discovery files and 4 served routes in `disctool`, and S12 R1
static scans. S13 closes the plan with the full gate audit (`Q-S13-1` to
`Q-S13-3` all (a), all 75 shipped `src/` files R1-scanned, S10/S11/S12 scans
fail-closed, 0 failures, 0 open blockers).
