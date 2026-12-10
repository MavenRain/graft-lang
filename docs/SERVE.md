# The HTTP and x402 v2 server: `langc serve`

`langc serve` is a native HTTP/1.1 server built with TinyCC and zero external
libraries. It serves four free embedded discovery files over `GET` and three
paid verification routes over `POST` using x402 v2 (`Q-S12-1` to `Q-S12-4`).

## Command line

```sh
langc [--kit] [--db DB] serve (--stdio | --port N) --config FILE [--log FILE]
```

Prefix flags `--kit` and `--db DB` may appear before `serve` in any order and
may not repeat. Flags after `serve` may appear in any order, may not repeat,
and accept no extra arguments. Exactly one of `--stdio` or `--port N` is
required, and `--config FILE` is required. `N` is a decimal port from `1` to
`65535` with no leading zero.

- `--stdio`: reads one HTTP/1.1 or HTTP/1.0 request from stdin, writes one
  HTTP/1.1 response to stdout, and exits `0`. This mode opens no socket and
  never calls a facilitator, so paid routes never pay and always fail closed
  with `402` (or `503` on `/v1/verify-txn` when `--db` is absent).
- `--port N`: binds `127.0.0.1:N` only (`SO_REUSEADDR`, listen backlog `16`),
  handles one connection at a time, and sends `Connection: close` on every
  response. There is no keep-alive, no TLS, no threads, and no child process.
  `SIGINT` and `SIGTERM` stop the listener with exit status `0`, and `SIGPIPE`
  is ignored. Place a TLS reverse proxy in front for public access.
- `--db DB`: optional SQLite codebase database used by `/v1/verify-txn`.
  Without `--db`, `/v1/verify-txn` answers HTTP `503` before any `402`
  challenge or payment.
- `--config FILE`: loads and validates the JSON configuration before handling
  any request. There is no compiled-in wallet address; `langc serve` refuses
  to start without a valid configuration file.
- `--log FILE`: optional local JSONL request log (see Local count log).

Exit codes match the rest of `langc`: `0` on normal completion (a refused HTTP
request yields a 4xx or 5xx HTTP response and is not a command error), and `2`
with empty stdout on a usage error (`USAGE`), a configuration error (`USAGE`,
`IO`, `IO_SIZE`, or `OOM`), or a file or socket failure (`IO`).

## Routes and placeholder prices

Every response uses `HTTP/1.1` and sends `Content-Type`, `Content-Length`, and
`Connection: close`.

| Method | Path | Payment | Placeholder price | Response `Content-Type` | Purpose |
|---|---|---|---|---|---|
| `GET` | `/llms.txt` | Free | - | `text/plain; charset=utf-8` | Embedded bytes of `llms.txt` |
| `GET` | `/openapi.yaml` | Free | - | `application/yaml` | Embedded bytes of `docs/openapi.yaml` |
| `GET` | `/.well-known/ai-donate.json` | Free | - | `application/json` | Embedded bytes of `.well-known/ai-donate.json` |
| `GET` | `/server.json` | Free | - | `application/json` | Embedded bytes of `server.json` |
| `POST` | `/v1/verify-txn` | x402 v2 | `20000` ($0.02 USDC) | `application/json` | Dry-run verification of a raw `graft-lang/txn/v1` document against `--db` |
| `POST` | `/v1/check-laws` | x402 v2 | `10000` ($0.01 USDC) | `application/json` | Boundary law and type check (`graft-check-v1`) |
| `POST` | `/v1/replay-apply` | x402 v2 | `50000` ($0.05 USDC) | `application/json` | Build SP1 RV64IM ELF64 and re-execute calls in `src/rvexec.c` |

### Paid route contracts

- `POST /v1/verify-txn` (optional `?kit`, `?kit=1`, `?kit=true`, `?kit=0`, or
  `?kit=false`): request body is a raw `graft-lang/txn/v1` JSON document up to
  `4194304` bytes passed verbatim so exact key order is preserved. When `--db`
  is absent, the server answers `503` before any `402` challenge or payment.
  Otherwise, after verification, the server calls `txn_apply_run` with
  `dry_run = 1` (which checks all claims and executes `ROLLBACK` without
  writing a `txlog` row or mutating the database). A database `Busy` fault
  returns `503` without settling; every other counts or fault JSON line settles
  and returns `200` with that single JSON object.
- `POST /v1/check-laws`: request body is `{"source": string, "kit": bool?}`
  with `additionalProperties: false` and `source` at most `1048576` bytes.
  After verification, the server calls `check_json_run`, settles, and returns
  `200` with the `graft-check-v1` JSON object for both accepted (`"ok":true`)
  and refused (`"ok":false`) programs.
- `POST /v1/replay-apply`: request body is
  `{"source": string, "kit": bool?, "calls": [{"entry": string, "args": [decimal u64 strings]?}]}`
  with `additionalProperties: false`, `source` at most `1048576` bytes, `1` to
  `256` calls, and at most `256` decimal u64 string arguments per call. After
  verification, the server runs `front_load`, `check_program`, `lower_program`,
  and `riscv_write` into a C99 `tmpfile()`, validates the ELF64 headers and E-7
  allowlist in `src/rvexec.c`, runs each call, settles, and returns `200` with
  `{"elfSha256": hex64, "words": N, "entries": F, "results": [{"entry": str, "result": str}]}`.
  Compilation, ELF, or emulator faults return `422` without settling; an
  unknown entry name returns `400` without settling.

**Important:** `/v1/replay-apply` is a deterministic re-execution check inside
the in-process SP1 RV64IM ELF64 emulator (`src/rvexec.c`). It is not a
cryptographic zero-knowledge proof and does not verify a SNARK or STARK.

## The x402 v2 payment flow

Paid routes fail closed with HTTP `402` unless payment verification succeeds,
the backend completes with status `200`, and payment settlement succeeds.

### 1. The 402 challenge (`PAYMENT-REQUIRED`)

When a paid route cannot accept the payment, it returns `HTTP/1.1 402 Payment
Required` with `Content-Type: application/json`, the `PAYMENT-REQUIRED` header
holding standard RFC 4648 base64 of the challenge JSON, and the exact same
JSON in the response body:

```json
{
  "x402Version": 2,
  "error": "PAYMENT-SIGNATURE header is required",
  "resource": {
    "url": "/v1/check-laws",
    "description": "Check a graft-lang program and its boundary laws",
    "mimeType": "application/json"
  },
  "accepts": [
    {
      "scheme": "exact",
      "network": "eip155:84532",
      "amount": "10000",
      "asset": "0x036CbD53842c5426634e7929541eC2318f3dCF7e",
      "payTo": "0x000000000000000000000000000000000000dEaD",
      "maxTimeoutSeconds": 60,
      "extra": {
        "name": "USDC",
        "version": "2"
      }
    }
  ]
}
```

The single `accepts` entry uses scheme `"exact"` and `maxTimeoutSeconds` `60`.
`extra` is included only when configured.

### 2. Local pre-checks on `PAYMENT-SIGNATURE` and `X-PAYMENT`

Header names match case-insensitively. A duplicate `PAYMENT-SIGNATURE` header
is refused during header parsing with `400`. An x402 v1 `X-PAYMENT` header is
refused with `402` (`PAYMENT-REQUIRED`) without calling any facilitator. Before
calling any facilitator, `langc serve` checks that `PAYMENT-SIGNATURE`:

1. is present and non-empty;
2. decodes under strict RFC 4648 base64 (rejecting bad bytes, bad length,
   misplaced `=`, and nonzero padding bits);
3. parses as a strict UTF-8 JSON object via `src/jsonin.c` (no duplicate keys,
   no trailing bytes, depth at most `32`);
4. has integer `x402Version` equal to `2`;
5. has object `accepted` matching the route offer exactly (`scheme`, `network`,
   `amount`, `asset`, `payTo`, `maxTimeoutSeconds`, and deep equality of
   `extra` when configured, with no extra keys);
6. has object `payload`.

Any pre-check failure returns `402` with `PAYMENT-REQUIRED` and a fixed error
string without calling the facilitator.

### 3. Facilitator `/verify`, backend run, and `/settle`

After the local pre-checks pass:

1. If `facilitatorUrl` is absent from the configuration, or if the command
   runs in `--stdio` mode, `langc serve` returns `402` without running the
   backend.
2. The request body is parsed as a strict JSON object and validated against the
   route input rules; invalid arguments return `400` (or `413` if `source`
   exceeds `1048576` bytes) without calling the facilitator.
3. `langc serve` sends plain HTTP/1.1 `POST {facilitatorPath}/verify` over TCP
   to `127.0.0.1` through the `NetOps` seam of `src/model/http.c` with body
   `{"x402Version":2,"paymentPayload":<decoded bytes>,"paymentRequirements":<offer bytes>}`.
4. The facilitator reply must return status `200`, fit within `16384` body
   bytes, finish within the `10 s` deadline, and hold a JSON object. Any
   failure returns `402`.
5. `/verify` must return `"isValid": true`. Otherwise `langc serve` returns
   `402` and runs neither the backend nor `/settle`.
6. `langc serve` runs the route backend. A `400`, `422`, `500`, or `503`
   outcome returns that status directly without calling `/settle`.
7. `langc serve` sends `POST {facilitatorPath}/settle` with the exact same
   `paymentPayload` and `paymentRequirements` bytes.
8. A transport, timeout, status, size, or JSON failure on `/settle` returns
   `402` with `PAYMENT-REQUIRED`. The `/settle` JSON object must contain
   boolean `success`, string `transaction`, and string `network`.
9. The exact `/settle` response body bytes are base64-encoded into
   `PAYMENT-RESPONSE`. If `success` is `false`, the server returns `402` with
   `PAYMENT-RESPONSE` and body `{}`. If `success` is `true`, the server returns
   `200` with `PAYMENT-RESPONSE` and the route JSON body.

`langc serve` keeps no local nonce store; replay protection relies on the
facilitator. To reach a remote HTTPS facilitator, run a local TLS forward proxy
on `127.0.0.1` and point `facilitatorUrl` at it.

## Configuration file and placeholders

`--config FILE` reads one JSON object of at most `65536` bytes (`IO_SIZE` if
larger) with `src/jsonin.c`. Only six top-level keys are allowed:

| Key | Required | Rules |
|---|---|---|
| `network` | Yes | CAIP-2 `namespace:reference` (for `eip155`, positive decimal chain id 1 to 18 digits) |
| `asset` | Yes | For `eip155:*`, 42-byte nonzero EVM hex address; otherwise 1 to 128 visible ASCII bytes |
| `payTo` | Yes | Same rules as `asset` |
| `prices` | Yes | JSON object with exact keys `"/v1/verify-txn"`, `"/v1/check-laws"`, and `"/v1/replay-apply"`; each value is a positive decimal atomic-unit string (1 to 78 digits, no leading zero) |
| `facilitatorUrl` | No | Plain-HTTP loopback URL `http://(127.0.0.1\|localhost)[:PORT][/PATH]`, 7 to 256 bytes, port `1` to `65535`; non-loopback hosts and `https://` are refused |
| `extra` | No | JSON object with integer-only numbers and no U+0000 bytes, fitting inside `PAYMENT-SIGNATURE` and JSON depth `32` |

`docs/serve.example.json`, `.well-known/ai-donate.json`, and `funding.json`
ship clearly marked placeholder values (`network` `eip155:84532`, Base Sepolia
USDC `0x036CbD53842c5426634e7929541eC2318f3dCF7e`, placeholder `payTo`
`0x000000000000000000000000000000000000dEaD`, entity `"Example Entity
(placeholder, not a real recipient)"`, contact `https://example.invalid/contact`,
and prices `20000` / `10000` / `50000`). Replace every placeholder before any
live deployment. Do not send funds to the placeholder address.

Under ruling `Q-S12-3 (a)` (continuing `Q-S1-9 (a)`), the repository contains
no `.github/FUNDING.yml` file because the account-wide
`MavenRain/.github/FUNDING.yml` covers human sponsorship, while `funding.json`
carries the real GitHub Sponsors channel alongside the inactive x402
placeholder channel.

## Limits and request rules

Checks run in fixed order: request line (`414`, `400`, `505`, `405`), header
lines (`431`, `400`), path and query (`404`, `400`), method (`405`), body
framing (`400`, `413`, `400`), and then the route handler.

| Limit | Value | Result above limit |
|---|---|---|
| Request line (without `CR LF`) | `2048` bytes | `414 URI Too Long` |
| Header count | `32` lines | `431 Request Header Fields Too Large` |
| Header line (without `CR LF`) | `8192` bytes | `431 Request Header Fields Too Large` |
| Request body | `4 MiB` (`4194304` bytes) | `413 Content Too Large` |
| Program `source` field | `1 MiB` (`1048576` bytes) | `413 Content Too Large` |
| Replay calls per request | `256` calls (`256` args each) | `400 Bad Request` |
| Client read and write deadlines (`--port`) | `5 s` (`5000 ms`) | `408 Request Timeout` / close |
| Listen backlog (`--port`) | `16` | Kernel listen queue |
| Facilitator call deadline | `10 s` (`10000 ms`) | `402 Payment Required` |
| Facilitator reply body cap | `16384` bytes | `402 Payment Required` |
| Config file (`--config`) | `65536` bytes | `IO_SIZE` (exit `2`) |

## Local count log (`--log FILE`)

No log file is opened unless `--log FILE` is given. When given, `FILE` is
opened in append mode (`"a"`) at startup and one JSON line is appended and
flushed after each handled request:

```json
{"route":"/v1/check-laws","status":200,"settled":true}
```

`route` is the canonical matched route path or `"-"` when the request failed
before route matching or timed out (`408`). `settled` is `true` only after
`/settle` returned `success: true`. Nothing leaves the host.

## Build-time asset embedding

At build time, `Makefile` generates `build/assets.c` with TinyCC:

```sh
tcc -run gen/assets.c build/assets.c asset_llms llms.txt asset_openapi docs/openapi.yaml asset_donate .well-known/ai-donate.json asset_server server.json
```

`langc serve` serves those compiled byte arrays directly without reading any
discovery file from disk at run time. `build/disctool` checks manifest
consistency, version `0.12.0` equality across `src/mcp.c`, `server.json`, and
`docs/openapi.yaml`, price agreement across `docs/openapi.yaml`,
`docs/serve.example.json`, and `funding.json`, `llms.txt` link resolution,
absence of `.github/FUNDING.yml`, and served-byte equality via `serve_stdio`.
`build/servetool` tests 402 offers, the paid flow through a fake facilitator
injected via `NetOps`, AF_UNIX `socketpair` transport, timeouts, `--log`, and
malformed request and config refusals.
