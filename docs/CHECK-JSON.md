# `langc check --json` Specification (`graft-check-v1`)

This document defines the JSON output of `langc [--kit] check --json PROG`.

## Command Form

Run `langc check --json PROG` for guest mode.
Run `langc --kit check --json PROG` for kit mode.
Place `--json` directly after the `check` command word.
The CLI refuses `--json` on any other command with exit code 2.
The CLI refuses duplicate `--json` flags and `check PROG --json` with exit code 2.

## Output Stream and Exit Codes

In `--json` mode, `stdout` receives one single-line UTF-8 JSON object followed by one LF byte (`0x0a`).
In `--json` mode, `langc` does not write the plain-text word `ok` to `stdout`.
`stderr` keeps the same diagnostic output as plain `langc check`.

| Exit code | Meaning | `stdout` | `stderr` |
|---|---|---|---|
| `0` | Program accepted | One `graft-check-v1` line (`"ok":true`) | Empty |
| `1` | Lex, parse, check, or OOM refusal | One `graft-check-v1` line (`"ok":false`) | Standard `langc:` diagnostic line |
| `2` | IO fault (`IO` or `IO_SIZE`) | One `graft-check-v1` line (`"ok":false`, zero counts) | Standard `langc:` diagnostic line |
| `2` | CLI usage fault (`USAGE`) | Empty (no JSON line) | Standard `langc:` diagnostic and usage text |

## Schema `graft-check-v1`

Every JSON line has four top-level fields.

| Field | JSON type | Meaning |
|---|---|---|
| `schema` | string | Fixed version string `"graft-check-v1"` |
| `ok` | boolean | `true` when checking succeeds, `false` otherwise |
| `counts` | object | Declaration and law counts for the program file |
| `diagnostics` | array | Empty on success, or one diagnostic object on refusal or IO fault |

### `counts` Object

All three counts include only declarations from the user program (`ORIGIN_PROGRAM`).
Domain declarations from `domain/domain.lang` do not increment these counts.

| Field | JSON type | Meaning |
|---|---|---|
| `parsed` | unsigned integer | Program declarations parsed from `PROG` |
| `typed` | unsigned integer | Program definitions that completed type checking |
| `laws` | unsigned integer | Typed program definitions whose normalized type has a `Path`, `PathP`, or `Trunc1` codomain after Pi binders |

After a lex refusal, a parse refusal, or an IO fault, `parsed` is `0`, `typed` is `0`, and `laws` is `0`.
The parser commits its declaration list count only when the full file parses without error, so a lex or parse refusal always reports `parsed: 0`.
After a type-check refusal, `parsed` holds the full program declaration count.
After a type-check refusal, `typed` holds the number of earlier program definitions that completed checking before the failing definition.
After a type-check refusal, `laws` holds the number of those earlier typed program definitions whose type is a law type.

### `diagnostics` Element

When `ok` is `true`, `diagnostics` is `[]`.
When `ok` is `false`, `diagnostics` contains one object with six fields.

| Field | JSON type | Meaning |
|---|---|---|
| `code` | string | Compiler diagnostic code (for example `"TYPE_MISMATCH"`, `"REFUSE_TRAP"`, `"REFUSE_CELL"`, `"REFUSE_AXIOM"`) |
| `def` | string | Failing definition name, or `""` when no definition applies |
| `line` | unsigned integer | 1-based source line of the failing token or declaration, or `0` when no source location applies |
| `col` | unsigned integer | 1-based source column of the failing token or declaration, or `0` when no source location applies |
| `message` | string | Human-readable diagnostic message from the compiler |
| `hint` | string | Deterministic one-sentence imperative repair hint |

For lex and parse refusals, `line` and `col` come from the `SOURCE:LINE:COL:` prefix in the compiler message.
For type-check refusals, `line` and `col` come from the parsed declaration in `PROG` matching the failing definition.
For IO and OOM faults without a source location, `line` and `col` are `0`.

All JSON strings are valid UTF-8.
The encoder escapes `"`, `\`, LF, CR, and TAB with standard JSON escapes.
The encoder escapes other bytes below `0x20` as `\u00XX`.
The encoder replaces any byte outside a valid UTF-8 sequence with `U+FFFD`.

## Hint Table Rule

`langc` maps every diagnostic code through a deterministic, strictly sorted static table in `src/check_json.c`.
The table covers every literal diagnostic code emitted by `src/` plus `FMT_DIFF` and `FMT_INTERNAL`.
Every table entry is one imperative sentence that names the repair.
If `check_json_hint` receives an unknown or empty code, it returns this fallback sentence:

```text
Read the message, correct the named definition, then run langc check again.
```

The `hint` field is never `null` and never empty.

## Examples

Accepted program (`langc check --json examples/laws-s6.lang`, exit 0):

```json
{"schema":"graft-check-v1","ok":true,"counts":{"parsed":74,"typed":74,"laws":36},"diagnostics":[]}
```

Type-check refusal (exit 1):

```json
{"schema":"graft-check-v1","ok":false,"counts":{"parsed":2,"typed":1,"laws":1},"diagnostics":[{"code":"REFUSE_AXIOM","def":"badEquiv","line":4,"col":1,"message":"an axiom is refused in graft-lang: prove badEquiv as a def","hint":"Replace the axiom with a proved def using an explicit term."}]}
```

Lex or parse refusal (exit 1, `parsed` is `0`, `def` is `""`):

```json
{"schema":"graft-check-v1","ok":false,"counts":{"parsed":0,"typed":0,"laws":0},"diagnostics":[{"code":"LEX_CHAR","def":"","line":1,"col":16,"message":"bad.lang:1:16: unexpected byte 0x40","hint":"Remove the unexpected character or fix the token syntax at the reported line and column."}]}
```

IO fault (exit 2, zero counts):

```json
{"schema":"graft-check-v1","ok":false,"counts":{"parsed":0,"typed":0,"laws":0},"diagnostics":[{"code":"IO","def":"","line":0,"col":0,"message":"cannot open missing.lang","hint":"Verify that the input and output paths exist and have the required permissions."}]}
```

## Stability Rule

`graft-check-v1` permits additive changes only.
Future releases may add new optional JSON fields or new diagnostic codes under `graft-check-v1`.
Future releases will not remove, rename, or change the JSON types of `schema`, `ok`, `counts.parsed`, `counts.typed`, `counts.laws`, `diagnostics`, `code`, `def`, `line`, `col`, `message`, or `hint`.
Future releases will not change the exit code mapping for `0`, `1`, and `2`.
Any breaking change requires a new `schema` identifier (for example `"graft-check-v2"`).
