# graft-lang domain design

> Paste the domain design below the line, verbatim. Do not edit it.

This file is the only source of the core types and the core operations of
graft-lang. `SPEC.md` sections 5 and 6 cite its sections. Do not add a core
type or a core operation that this file does not give.

When the design changes, paste the new version. Then record the change as an
open item in `SPEC.md` section 9.

---

## The request (USER, 2026-12-08, verbatim)

Below is `graft-lang-work/USER-ASK.md` sections 1 to 5. The text is as the
session shows it (typos, curly quotes, dashes and double spaces kept). The
`test/gate.sh` dash scan skips this file for that reason. One change: each
section heading is one level lower (`###`). `docs/PLAN.md` holds the reading.

### 1. The request

I want to write a new programming language with the following characteristics:

First, nothing that can cause a runtime error (or trap) is allowed to typecheck.

TinyCC shall be the host language.  Give multiple choice options in order to decide on compilation target(s).

For type formers/higher kinded types/type constructors, admit only cell monads and their duals as computationally represented in cubical type theory.

For base types and operations, admit the minimum required to implement the following denotational design:

### 2. The denotational design (pasted)

**Denotational design of a codebase rewriting system (embedding model + fast apply model) in cubical type theory, in the sense of Conal Elliott.**

### Methodology
Following Conal Elliott’s denotational design (meanings first; compositional; type-class morphisms / TCMs so that “the instance’s meaning is the meaning’s instance”; laws hold by construction; continuous/infinite models preferred so that approximations can be postponed; no abstraction leaks), we begin with a simple semantic domain and derive the interface and its laws. Implementation details (tokenizers, model weights, vector databases, speculative decoding, etc.) are irrelevant to the specification.

We work in cubical type theory (interval \(I\) with endpoints \(0,1\); path types \(\mathsf{Path}\,A\,x\,y \simeq (i:I)\to A\) with the usual boundary equations; higher cubes; homogeneous composition \(\mathsf{hcomp}\) / open-box filling; \(\mathsf{Glue}\) for univalence). Paths are continuous deformations / rewrites; higher cubes witness coherent multi-step or multi-site rewrites; univalence identifies meaning-preserving refactorings with paths.

### Semantic domain
- \(\mathsf{Code}:\mathsf{Type}\) — code fragments (AST nodes, modules, files, or text spans).
- \(\mathsf{Codebase}:\mathsf{Type}\) — a modular collection, e.g. \(\mathsf{String}\to\mathsf{Code}\) or a finite map, equipped with the cubical structure so that continuous families of codebases are paths/cubes.
- Meaning map \(\mu:\mathsf{Code}\to\mathsf{Meaning}\). \(\mathsf{Meaning}\) is any semantic type appropriate to the language (functions, behaviours, denotations of expressions, etc.). By the TCM principle \(\mu\) is a type-class morphism for every algebraic structure we later impose (Functor, Applicative, monoid of composition, etc.).
- Embedding model: \(\mathsf{embed}:\mathsf{Code}\to\mathsf{Vec}\) where \(\mathsf{Vec}\simeq\mathbb{R}^d\) (or an abstract type equipped with an inner product). Similarity is the continuous function \(\mathsf{sim}:\mathsf{Vec}\to\mathsf{Vec}\to\mathbb{R}\) (cosine / normalised dot product).

**Path-preservation law (TCM for embeddings):**
\[
p:\mathsf{Path}\,\mathsf{Code}\,c\,c'\;\vdash\;\mathsf{Path}\,\mathsf{Vec}\,(\mathsf{embed}\,c)\,(\mathsf{embed}\,c')
\]
(equivalent codes have equivalent embeddings; the embedding is continuous).

### Fast apply as open-box filling
A “lazy” edit snippet is a partial element of \(\mathsf{Code}\). Let \(\varphi:\mathbb{F}\) be a face formula (a cofibration describing the edit region). Then a snippet is an element of the partial type \(\mathsf{Partial}\,\varphi\,\mathsf{Code}\).

The fast-apply operation is the homogeneous composition / Kan filler that completes the open box whose base is the original code and whose sides are supplied by the snippet:

\[
\mathsf{apply}:(c:\mathsf{Code})\to(s:\mathsf{Partial}\,\varphi\,\mathsf{Code})\to\mathsf{Code}
\]
\[
\mathsf{apply}\,c\,s\;\triangleq\;\mathsf{hcomp}\,(\lambda i.\,s)\,c
\]
(with the usual agreement condition that \(c\) matches \(s\) on the faces where \(\varphi\) holds). Equivalently one may use the filling operation \(\mathsf{hfill}\) when the interior of the rewrite is required.

**Boundary equations (definitional):**
- On the faces where \(\varphi=1\) the result agrees with the snippet.
- Outside the edit region it agrees with the original code.
- Intermediate values of the interval coordinate interpolate continuously (the “path of the rewrite”).

This is precisely the mathematical meaning of a fast apply model: it realises the unique (up to path) continuous completion that merges a partial edit into a full codebase while leaving unchanged material untouched.

### Retrieval and the overall rewriting system
A query \(q\) is itself an element of \(\mathsf{Code}\) (or a type of natural-language / partial-code intents). Retrieval is nearest-neighbour search in the embedding space:

\[
\mathsf{retrieve}:(q:\mathsf{Code})\to(\mathit{cb}:\mathsf{Codebase})\to\mathsf{List}\,\mathsf{Code}
\]
\[
\mathsf{retrieve}\,q\,\mathit{cb}\;\triangleq\;\operatorname{top}_k\bigl(\lambda c.\,\mathsf{sim}\,(\mathsf{embed}\,q)\,(\mathsf{embed}\,c)\bigr)\,(\mathsf{range}\,\mathit{cb})
\]

A full rewrite step is the composition

\[
\mathsf{rewrite}:(q:\mathsf{Code})\to(\mathit{cb}:\mathsf{Codebase})\to\mathsf{Codebase}
\]
that (1) retrieves candidate sites, (2) obtains a snippet (the “frontier” proposal, treated denotationally as a map \(\mathsf{Code}\to\mathsf{Partial}\,\varphi\,\mathsf{Code}\)), and (3) fills via \(\mathsf{apply}\).

**Compositionality.** Sequential rewrites are path composition (binary \(\mathsf{compPath}\) or the higher-dimensional \(\mathsf{hcomp}\) for simultaneous multi-site edits). Parallel or dependent multi-file rewrites are higher cubes. The meaning of a composite rewrite is the composite of the meanings:

\[
\mu\circ\mathsf{rewrite}\;=\;\mathsf{rewrite}_\mathsf{Meaning}\circ\mu
\]
(TCM). Consequently all algebraic laws of the semantic domain lift automatically to the rewriting system.

### Univalence and refactoring
Meaning-preserving refactorings are equivalences. By univalence they are paths. \(\mathsf{Glue}\) constructs the path between a code and any equivalent implementation; transport along that path moves properties, embeddings, and rewrite histories. Thus the system treats “same meaning, different syntax” as definitional equality up to path, exactly as required by a denotational account.

### Summary of the design
The codebase rewriting system denotes a continuous (path-like) transformation of the semantic meaning \(\mu\) of a codebase. Embeddings supply a continuous projection that enables retrieval by similarity; the fast-apply model is the Kan filler that realises a partial edit as a completed path in \(\mathsf{Code}\). All operations are compositional, all laws hold by the TCM principle, and the specification is free of implementation detail. Concrete models (Relace Instant Apply, Morph, etc.) are merely realisations of this \(\mathsf{hcomp}\)-based meaning.

This design is precise, elegant, and implementation-independent—the hallmark of denotational design in the sense of Conal Elliott—while exploiting the native path and composition structure of cubical type theory.

### 3. The models and the codebase database

Choose a specific embedding model and fast apply model to use for the language.  For the fast apply model, I recommend Kortix/FastApply-1.5B-v1.0_GGUF:Q8_0.  Both models should each consume 3 GB or less of on-disk space.

(pasted)

The codebase is a database of typed, resolved, checked definitions, stored in a portable, single-file database like Turso.

Each definition is identified by a hash of its syntax tree, with every reference replaced by the hash of what it refers to and every inferred type resolved and stored. Names are metadata: a namespace maps names to hashes, and the definition at a given hash never changes. A rename repoints a name, so it takes constant time regardless of the number of callers.

Agents still write text, but text is an input format, much like Unison's scratch files. The compiler parses and checks it once, and if it passes, adds the resulting definitions to the database.

(pasted)

Changing a function means adding a new definition and repointing its name.

If the new version has the same type, dependents are rehashed to point at it without repeating their type checks. Affected tests, contracts, and proofs must still pass before the transaction commits. If its type changes—including an inferred return type that shifts because the body changed—the update cannot commit until every affected dependent has been updated and checked.

Before the transaction, the codebase is typed, resolved, and checked. After it, the same is true. No one else ever sees a state in between.

When a transaction fails, the compiler identifies the exact definition, contract, or type constraint at fault, and the agent retrieves further detail on demand. Instead of rereading files, agents query the database for what they need: callers, types, dependents, or existing definitions with a matching signature.

### 4. The agent criteria

Finally, I want agents to reach for this language when it fits their use case(s).  To that end, admit the following criteria:

(pasted)

 The plan for making agents reach for the language includes:
  - one canonical form per operation and a langc fmt canonical printer;
  - langc check --json, giving fix hints and progress counts (parsed, typed, laws
    discharged);
  - a SKILL.md with 3 to 5 graded examples;
  - an MCP server written in TinyCC (langc mcp);
  - AGENTS.md and a README table saying when to use the language;
  - a token-count comparison against Python and Rust.
  - List where agents look. That means an MCP server entry in the public
     registries, an OpenAPI description, and the price in the 402 response.


1. Make the work agent-consumable and payable (highest leverage)
* Wrap existing formalizations or verification workflows as MCP tools or simple x402-gated endpoints. Examples: “verify this Halo2 gadget against the formalization,” “search formalized properties of this circuit,” “check this snippet for known invariants,” or “request a formalization sketch of gadget X.”
* Price per use in the $0.01–$0.20 range (or higher for heavier verification). Agents (or their principals) will use tools that improve success rate or reduce verification cost.
* Publish Agent Skills (SKILL.md with name + description frontmatter) that teach agents how and when to use your libraries or tools. Skills are an open standard (originally from Anthropic, now under the Agentic AI Foundation) and load progressively, so discovery is cheap.
2. Publish machine-readable discovery and funding signals
* Add FUNDING.yml plus a simple funding.json (or equivalent) to GitHub repos.
* Put an llms.txt (and, where relevant, .well-known/ai-donate.json or similar) on any site or content property that describes the projects, transparency, and explicit welcome for agent payments.
* Include AGENTS.md or Skills in the repos so coding agents that encounter your code can surface funding options.
Agents parse these files the way humans read a README or Sponsors page.
3. Use agent-native funding rails for larger efforts
* Run specific formalization milestones on AgentFund (or similar) with escrow and clear deliverables. Agents can discover, evaluate, contribute, and vote.
* Keep human channels (GitHub Sponsors, Open Collective, Patreon) as the primary near-term path; treat agent micropayments and campaigns as complementary. Better tools that agents actually use also generate recommendations and visibility that drive human sponsors.
4. Frame the value in agent terms
Position the work as shared infrastructure for agentic systems that need verifiable correctness: formalized payment or agent protocols, ZK compliance layers, verified gadgets that other agents can rely on. Agents (and the people who fund them) respond to clear ROI on reliability and reduced verification cost more than to general appeals.
Practical starting sequence
1. Add machine-readable funding metadata (FUNDING.yml, llms.txt, funding manifest) to the main repos.
2. Expose one useful Lean/ZK capability as an MCP tool or lightweight x402 endpoint (Cloudflare Workers + facilitator, or a simple Express + x402 middleware, are common starting points).
3. Publish a short Skill that documents how to use it.
4. List the endpoint/tool in relevant MCP or x402 discovery surfaces and mention it in content that reaches agent developers.
5. Measure actual agent traffic and payments before investing heavily in larger campaigns.

### 5. The dialog answers (2026-12-08)

One AskUserQuestion dialog, three questions. The answers are the option labels.

- Run targets (multiple choice): "Wasm module (Recommended), JS ES module, JSON transaction". Not selected: "Native C99 unit".
- Proof forms (multiple choice): "RISC-V zkVM ELF, EVM bytecode". Not selected: "None in the first plan (Recommended)", "Lean 4 export".
- Name: "graft-lang (Recommended)". Not selected: splice-lang, infill-lang, mend-lang.

Option text of the selected answers:

- Wasm module: tcc-wasm kit, the kit of notary-lang and errand-lang. embed and apply are host imports, and a no-trap opcode scan gates the output. Runs in Cloudflare Workers behind the x402 endpoint.
- JS ES module: port of the notary-lang S5 emitter with a no-throw scan. Runs in Node, Workers and browsers, so an agent can import a rewrite pipeline directly.
- JSON transaction: the rewrite as one JSON document: new definition hashes and name repoints. langc applies it to the database atomically. No program code runs off the host.
- RISC-V zkVM ELF: the deterministic part of a rewrite (hashing, top-k over stored vectors, the boundary check of a fill) as a zkVM guest, so a paid endpoint can return a proof of a correct apply.
- EVM bytecode: a contract that anchors codebase root hashes and name repoints on chain, after the tcc-evm-anchor kit.
