# smart-http

English | [简体中文](README.zh-CN.md)

Pure-Lin high-performance HTTP/1.1 server built directly on [`smart-socket`](https://github.com/lin-community/smart-socket) (`0.2.5+` fiber-local direct-write mode & lock-free `WithSessionFactory`), optional community [`tls`](https://github.com/lin-community/tls) (`with-tls`, RFC 8446 TLS 1.3 & mTLS), optional [`tlcp`](https://github.com/lin-community/tlcp) (`with-tlcp`, GM/T 0024-2014 SM2 dual-certificate HTTPS), and [`bytes`](https://github.com/lin-community/bytes) — with **zero rewritten TCP/TLS framing**.

## Features & Hard Security Gates

- **Direct `smart-socket` + Optional `with-tls` / `with-tlcp` Integration**:
  - Single-fiber per-connection direct-write architecture (`ServerOptions.directWrite = true`, `WithSessionFactory`) eliminating writer-coroutine channel hops, global connection-map mutexes, and per-request heap allocations on the HTTP/1.1 hot path.
  - Pluggable `CustomTransport` adapters for community `tls` (`>=0.5.2`, feature `"with-tls"`: TLS 1.3, X25519MLKEM768 hybrid, fail-closed mTLS exposing `ctx.PeerSubject()`) and optional `tlcp` (`>=0.1.5`, feature `"with-tlcp"`: SM2 dual-cert signing + encryption). Both features are enabled by default in `0.1.x` for backwards compatibility; plaintext-only builds can pass `features = []` on the dependency edge to omit TLS/TLCP crates (slim `6.0 MiB` plaintext binary vs `7.9 MiB` Go `net/http`).
  - Clean Sans-IO core (`errors.lin`, `ctx.lin`, `parser.lin`, `body.lin`, `router.lin`, `response.lin`, `adapter.lin`) compiles cleanly on `wasm32-wasi`, `x86_64-linux`, `x86_64-windows`, and native targets; networking lives under `@file:When(BuildTarget.HAS_NET)`.
- **Gate 1 — Strict RFC 9112 Request-Smuggling Defense**:
  - 128-bit SIMD (`core.simd.U8x16`) CRLF/NUL scanning and single-pass span-backed header validation (`0 B/op`, `0 allocs/op`).
  - Rejects conflicting `Content-Length` + `Transfer-Encoding`, all duplicate or comma-separated `Content-Length` headers, signed/non-digit/overflow `Content-Length`, bare CR/LF, obs-fold, whitespace before `:`, NUL/control characters, invalid/obfuscated/HTTP-1.0 `Transfer-Encoding`, bad HTTP version (`505` / `400`), malformed URI/method/Host, malformed chunk-size/extensions, and forbidden framing trailers (`Content-Length`/`Transfer-Encoding`/`Host`).
  - Enforces configurable `HttpLimits` (`maxUriBytes` → `414`, `maxHeaderLineBytes`/`maxHeaderCount`/`maxHeaderBytes` including pre-delimiter slowloris → `431`, `maxBodyBytes` → `413`) and outbound CRLF response-splitting protection.
- **Gate 2 — Streaming Large Body Bounds**:
  - Incremental `BodyDecoder` + `StreamBodyHandlerFn` stream `Content-Length` and `Transfer-Encoding: chunked` payloads directly in bounded slices without buffering unbounded bodies into RAM.
  - Enforces `maxBodyBytes` mid-stream (`413 Payload Too Large` + `Connection: close`), and safely drains bounded unread bodies (`<= maxDrainBytes`) or forces closure on oversized unread bodies so pipelined keep-alive connections never desync.
- **Gate 3 — Pooled `RequestCtx` Zero-Leak Isolation**:
  - Reusable per-connection & pooled `RequestCtx` guarantees full slot overwrite and explicit `0u8` zeroization (`ZeroizeBytes`) of request body, response body, and sensitive auth/cookie/header buffers before every reuse, while avoiding needless memset on untouched empty buffers.
- **Gate 4 — Zero-Delay Flush, Coalesced Pipelined Batching, Zero-Copy I/O & Zero-Alloc Routing**:
  - Unlimited default keep-alive (`maxKeepAliveRequests = 0`, configurable).
  - Compressed per-method `RadixRouter` supporting zero-alloc byte-slice static lookup (`0 B/op`, `0 allocs/op`), `:param`, `*wildcard`, and automatic `405 Method Not Allowed` with `Allow` header.
  - Immediate flush when `!keepAlive || bufferedInput == 0 || outBuf >= flushThreshold` (zero extra latency on `p=1`, single coalesced write batch on `p=16`).
  - Zero-copy vectored writes (`FlushOutVectored` / `TcpStream.WriteAllVectored`) for `>= 4 KiB` bodies, kernel zero-copy `ctx.SendFile` / `ctx.SendFileRange` (with bounded chunked TLS/TLCP/WASI fallback), `SharedBytes` static response fast path, seamless `SwitchableProtocol` upgrades (RFC 6455 WebSocket validation + `ComputeWebSocketAccept` with sticky-packet preservation), raw `Session.Hijack()`, and `HttpHandler` / `HttpServerAdapter` traits powering `arbor` and `edge`.

## Installation

Requires Lin `>=0.22.0-rc.1`. Add `smart-http` to `lin.toml`:

```toml
[dependencies]
smart_http = { pkg = "lin-community/smart-http", version = "^0.1.4" }
```

Optional feature selection (in `0.1.x`, `default = ["with-tls", "with-tlcp"]`):

```toml
# Plaintext HTTP/1.1 only (slim binary, omits tls/tlcp/gm/pqc/asn1 crates)
smart_http = { pkg = "lin-community/smart-http", version = "^0.1.4", features = [] }

# TLS 1.3 / mTLS only (without GM/T 0024 TLCP)
smart_http = { pkg = "lin-community/smart-http", version = "^0.1.4", features = ["with-tls"] }
```

## Quick Start

```lin
import smart_http

pub fun Main() {
	var router = smart_http.RadixRouter.New()
	_ = router.Get("/health", (var ctx) => ctx.Text(200, "ok"))
	_ = router.Get("/users/:id", (var ctx) => {
		ctx.Json(200, "{\"id\":\"" + (ctx.Param("id") ?? "") + "\"}")
	})

	var server = smart_http.SmartHttpServer.FromRouter(smart_http.HttpServerConfig.Default(), router)
	_ = server.Listen("127.0.0.1", 8080u16)
	_ = server.Serve()
}
```

### TLS 1.3 / mTLS & Optional TLCP

```lin
import smart_http
import tls

pub fun ServeHttps(router: smart_http.RadixRouter) {
	var tlsCfg = tls.TlsServerConfig.SelfSignedEd25519("localhost", ["localhost"], ["127.0.0.1"])
	match tlsCfg {
		.Ok(cfg) => {
			var srv = smart_http.SmartHttpServer.FromRouter(smart_http.HttpServerConfig.Default(), router)
				.WithTls(cfg)
			_ = srv.Listen("127.0.0.1", 8443u16)
			_ = srv.Serve()
		}
		.Err(_) => {}
	}
}
```

## Benchmarks

### 1. Live HTTP/1.1 Concurrency Ladder vs Go `1.27.5` (`net/http`)

Apple M6 (12 cores, 32 GiB, macOS arm64), `Lin 0.22.0-rc.1 --opt speed` vs `Go 1.27.5`, loopback `GET /ping` (`p=1` Keep-Alive, `2s` paced-connect warmup + `5s` timed, `0` errors / `0` reconnects across every cell; plaintext binary `6.0 MiB` vs Go `7.9 MiB`). Full reproduction and raw data in [benchmarks/README.md](benchmarks/README.md) and [benchmarks/results/concurrency_go1275_vs_smarthttp.md](benchmarks/results/concurrency_go1275_vs_smarthttp.md).

| Concurrency | Go 1.27.5 RPS | `smart-http` Default RPS | `smart-http` 256MB (`LIN_MEMLIMIT=256MiB`) RPS | `smart-http` Best / Go | p99 (Go vs `smart-http` Best) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 49,471.8 (RSS 17.6 MiB) | 53,288.9 (RSS 4.5 MiB) | **55,322.3** (RSS 4.7 MiB) | **1.12×** | 35 µs vs **34 µs** (default 41 µs) |
| 16 | 164,227.5 (RSS 20.3 MiB) | 172,653.6 (RSS 6.4 MiB) | **180,554.4** (RSS 6.2 MiB) | **1.10×** | 205 µs vs **165 µs** (default 179 µs) |
| 128 | 172,958.5 (RSS 22.6 MiB) | **192,046.0** (RSS 11.5 MiB) | 182,598.0 (RSS 11.4 MiB) | **1.11×** | 1,430 µs vs **858 µs** (256MB 996 µs) |
| 512 | 174,086.3 (RSS 34.8 MiB) | **182,771.7** (RSS 27.6 MiB) | 176,447.0 (RSS 27.5 MiB) | **1.05×** | 4,164 µs vs **3,828 µs** (256MB 4,094 µs) |
| 1024 | 163,825.8 (RSS 49.2 MiB) | 174,697.6 (RSS 50.1 MiB) | **178,259.2** (RSS 49.7 MiB) | **1.09×** | 8,608 µs vs **7,162 µs** (default 7,864 µs) |

**Pipelined Peak (`t=4, c=64, p=16`, `0` errors / `0` reconnects)**:
- `smart-http 0.1.4` default: **2,276,556.1 RPS** (`p50 412 µs`, `p99 1,297 µs`, peak RSS **9.1 MiB**) — **5.74× Go `net/http`** (`396,336.8 RPS`, `p50 2,525 µs`, `p99 3,542 µs`, RSS `22.1 MiB`)
- `smart-http 0.1.4` `LIN_MEMLIMIT=256MiB`: **2,195,898.0 RPS** (`p50 427 µs`, `p99 1,276 µs`, peak RSS **9.0 MiB**)
- `lin std.http` (`MAX_KA=1e9`) reference: `1,256,329.3 RPS` (`p=16`, RSS `21.4 MiB`); `181,443.3 RPS` (`c=64, p=1`, RSS `16.1 MiB`)

### 2. Sans-IO Core Micro-Benchmarks

Measured with `lin bench 0.22.0-rc.1` (`aarch64-macos`, `--samples 3 --time 150ms`):

| Benchmark | Median | Throughput | B/op | allocs/op |
|---|---:|---:|---:|---:|
| `BenchParseRequestHead` | **1.1 µs** | **130.8 MB/s** | **0 B** | **0** |
| `BenchRadixRouterStaticLookup` | **247.4 ns** | — | **0 B** | **0** |
| `BenchRadixRouterParamLookup` | **566.5 ns** | — | 30 B | 2 |
| `BenchRequestCtxResetAndZeroize` | **349.4 ns** | — | **0 B** | **0** |
| `BenchPipelined16CoalescedBatch` | **23.7 µs** | **20.0 MB/s** | **0 B** | **0** |

## License

Apache-2.0 — see [LICENSE](LICENSE).
