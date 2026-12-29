# smart-http

English | [简体中文](README.zh-CN.md)

Pure-Lin high-performance HTTP/1.1 server built directly on [`smart-socket`](https://github.com/lin-community/smart-socket), community [`tls`](https://github.com/lin-community/tls) (RFC 8446 TLS 1.3 & mTLS), optional [`tlcp`](https://github.com/lin-community/tlcp) (GM/T 0024-2014 SM2 dual-certificate HTTPS), and [`bytes`](https://github.com/lin-community/bytes) — with **zero rewritten TCP/TLS framing**.

## Features & Hard Security Gates

- **Direct `smart-socket` + `tls` + `tlcp` Integration**:
  - Built directly on `smart-socket`'s `QuickServer`, `Protocol`, `SwitchableProtocol`, `SharedBytes` zero-copy write batching, and `Session.Hijack()`.
  - Pluggable `CustomTransport` adapters for community `tls` `0.5.0` (TLS 1.3, X25519MLKEM768 hybrid, fail-closed mTLS exposing `ctx.PeerSubject()`) and optional `tlcp` `0.1.4` (SM2 dual-cert signing + encryption).
  - Clean Sans-IO core (`errors.lin`, `ctx.lin`, `parser.lin`, `body.lin`, `router.lin`, `response.lin`, `adapter.lin`) compiles cleanly on `wasm32-wasi`, `x86_64-linux`, and native targets; networking lives under `@file:When(BuildTarget.HAS_NET)`.
- **Gate 1 — Strict RFC 9112 Request-Smuggling Defense**:
  - Rejects conflicting `Content-Length` + `Transfer-Encoding`, all duplicate or comma-separated `Content-Length` headers, signed/non-digit/overflow `Content-Length`, bare CR/LF, obs-fold, whitespace before `:`, NUL/control characters, invalid/obfuscated/HTTP-1.0 `Transfer-Encoding`, bad HTTP version (`505` / `400`), malformed URI/method/Host, malformed chunk-size/extensions, and forbidden framing trailers (`Content-Length`/`Transfer-Encoding`/`Host`).
  - Enforces configurable `HttpLimits` (`maxUriBytes` → `414`, `maxHeaderLineBytes`/`maxHeaderCount`/`maxHeaderBytes` including pre-delimiter slowloris → `431`, `maxBodyBytes` → `413`) and outbound CRLF response-splitting protection.
- **Gate 2 — Streaming Large Body Bounds**:
  - Incremental `BodyDecoder` + `StreamBodyHandlerFn` stream `Content-Length` and `Transfer-Encoding: chunked` payloads directly in bounded slices without buffering unbounded bodies into RAM.
  - Enforces `maxBodyBytes` mid-stream (`413 Payload Too Large` + `Connection: close`), and safely drains bounded unread bodies (`<= maxDrainBytes`) or forces closure on oversized unread bodies so pipelined keep-alive connections never desync.
- **Gate 3 — Pooled `RequestCtx` Zero-Leak Isolation**:
  - Reusable `RequestCtxPool` guarantees full slot overwrite and explicit `0u8` zeroization (`ZeroizeBytes`) of request body, response body, and sensitive auth/cookie/header shadow buffers before every reuse.
- **Gate 4 — Zero-Delay Flush, Coalesced Pipelined Batching & Zero-Alloc Routing**:
  - Unlimited default keep-alive (`maxKeepAliveRequests = 0`, configurable).
  - Compressed per-method `RadixRouter` supporting static segments (`0 B/op`, `0 allocs/op`), `:param`, `*wildcard`, and automatic `405 Method Not Allowed` with `Allow` header.
  - Immediate flush when `!keepAlive || bufferedInput == 0 || outBuf >= flushThreshold` (zero extra latency on `p=1`, single coalesced write batch on `p=16`).
  - Seamless `SwitchableProtocol` hot upgrades (including RFC 6455 WebSocket validation + `ComputeWebSocketAccept` with sticky-packet preservation), raw `Session.Hijack()`, `SharedBytes` static response fast path, and `HttpHandler` / `HttpServerAdapter` traits ready for `tram` and `lin-edge`.

## Installation

Requires Lin `>=0.22.0`. Add `smart-http` to `lin.toml`:

```toml
[dependencies]
smart_http = { pkg = "lin-community/smart-http", version = "^0.1.0" }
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

Sans-IO core hot paths (`lin 0.22.0-dev`, Apple Silicon `aarch64-macos`, `--samples 3 --time 150ms`):

| Benchmark | Median | Throughput | B/op | allocs/op |
|---|---:|---:|---:|---:|
| `BenchParseRequestHead` | 3.3 us | 44.2 MB/s | 298 B | 16 |
| `BenchRadixRouterStaticLookup` | 270.2 ns | — | **0 B** | **0** |
| `BenchRadixRouterParamLookup` | 604.4 ns | — | 32 B | 2 |
| `BenchRequestCtxResetAndZeroize` | 339.4 ns | — | **0 B** | **0** |
| `BenchPipelined16CoalescedBatch` | 38.8 us | 12.2 MB/s | 1.3 KB | 84 |

## License

Apache-2.0 — see [LICENSE](LICENSE).
