# smart-http

English | [简体中文](README.zh-CN.md)

Pure-Lin high-performance HTTP/1.1 server built directly on [`smart-socket`](https://github.com/lin-community/smart-socket) (`0.2.6+` fiber-local direct-write mode, 64-shard `MonitorCounters`, lock-free `WithSessionFactory`, and frozen `@NoGC ByteTree`), with opt-in community [`tls`](https://github.com/lin-community/tls) (`with-tls`, RFC 8446 TLS 1.3 & mTLS), opt-in [`tlcp`](https://github.com/lin-community/tlcp) (`with-tlcp`, GM/T 0024-2014 SM2 dual-certificate HTTPS), and [`bytes`](https://github.com/lin-community/bytes) — with **zero rewritten TCP/TLS framing**.

## Features & Hard Security Gates

- **Lean Plaintext Default (`default = []`) + Opt-In `with-tls` / `with-tlcp` (`0.2.0`)**:
  - `smart-http 0.2.0` ships with `[features] default = []` so plaintext HTTP/1.1 services pull zero TLS/TLCP/GM/PQC/ASN.1 crypto crates (`6.0 MiB` native binary vs `7.9 MiB` Go `net/http`).
  - Enable TLS 1.3 / mTLS (`features = ["with-tls"]`: RFC 8446 TLS 1.3, X25519MLKEM768 hybrid, fail-closed mTLS exposing `ctx.PeerSubject()`) or GM/T 0024-2014 SM2 dual-cert HTTPS (`features = ["with-tls", "with-tlcp"]`) explicitly when needed.
  - Single-fiber per-connection direct-write architecture (`ServerOptions.directWrite = true`, `WithSessionFactory`, 64-shard `MonitorCounters`) eliminating writer-coroutine channel hops, global connection-map mutexes, and per-request heap allocations on the HTTP/1.1 hot path.
  - Clean Sans-IO core (`errors.lin`, `ctx.lin`, `parser.lin`, `body.lin`, `router.lin`, `response.lin`, `adapter.lin`) compiles with zero warnings on `wasm32-wasi`, `x86_64-linux`, `x86_64-windows`, and native targets; networking lives under `@file:When(BuildTarget.HAS_NET)`.
- **Gate 1 — Strict RFC 9112 Request-Smuggling Defense**:
  - 128-bit SIMD (`core.simd.U8x16`) CRLF/NUL scanning, 256-byte `const` LUT token/field-value validation, and single-pass span-backed header parsing (`1.0 µs`, `145.3 MB/s`, `0 B/op`, `0 allocs/op`).
  - Rejects conflicting `Content-Length` + `Transfer-Encoding`, all duplicate or comma-separated `Content-Length` headers, signed/non-digit/overflow `Content-Length`, bare CR/LF, obs-fold, whitespace before `:`, NUL/control characters, invalid/obfuscated/HTTP-1.0 `Transfer-Encoding`, bad HTTP version (`505` / `400`), malformed URI/method/Host, malformed chunk-size/extensions, and forbidden framing trailers (`Content-Length`/`Transfer-Encoding`/`Host`).
  - Enforces configurable `HttpLimits` (`maxUriBytes` → `414`, `maxHeaderLineBytes`/`maxHeaderCount`/`maxHeaderBytes` including pre-delimiter slowloris → `431`, `maxBodyBytes` → `413`) and outbound CRLF response-splitting protection.
- **Gate 2 — Streaming Large Body Bounds**:
  - Incremental `BodyDecoder` + `StreamBodyHandlerFn` stream `Content-Length` and `Transfer-Encoding: chunked` payloads directly in bounded slices without buffering unbounded bodies into RAM.
  - Enforces `maxBodyBytes` mid-stream (`413 Payload Too Large` + `Connection: close`), and safely drains bounded unread bodies (`<= maxDrainBytes`) or forces closure on oversized unread bodies so pipelined keep-alive connections never desync.
- **Gate 3 — Pooled `RequestCtx` Zero-Leak Isolation**:
  - Reusable per-connection & pooled `RequestCtx` guarantees full slot overwrite and explicit `0u8` zeroization (`ZeroizeBytes`) of request body, response body, and sensitive auth/cookie/header buffers before every reuse, while avoiding needless memset on untouched empty buffers.
- **Gate 4 — Zero-Delay Flush, Coalesced Pipelined Batching, Zero-Copy I/O & Frozen `ByteTree` Routing**:
  - Unlimited default keep-alive (`maxKeepAliveRequests = 0`, configurable).
  - Per-method `RadixRouter` combining a frozen `@NoGC smart_socket.ByteTree[I64]` exact static route table (`111.8 ns`, `0 B/op`, `0 allocs/op`) with a full compressed Radix Tree fallback for `:param`, `*wildcard`, and automatic `405 Method Not Allowed` with `Allow` header.
  - Immediate flush when `!keepAlive || bufferedInput == 0 || outBuf >= flushThreshold` (zero extra latency on `p=1`, single coalesced write batch on `p=16`).
  - Zero-copy vectored writes (`FlushOutVectored` / `TcpStream.WriteAllVectored`) for `>= 4 KiB` bodies, kernel zero-copy `ctx.SendFile` / `ctx.SendFileRange` (with bounded chunked TLS/TLCP/WASI fallback), `SharedBytes` static response fast path, seamless `SwitchableProtocol` upgrades (RFC 6455 WebSocket validation + `ComputeWebSocketAccept` with sticky-packet preservation), raw `Session.Hijack()`, and `HttpHandler` / `HttpServerAdapter` traits powering `arbor` and `edge`.

## Installation

Requires Lin `>=0.22.0`. Starting from `0.2.0` (current `0.2.5`), `[features] default = []` (plaintext HTTP/1.1 with zero TLS/TLCP bloat):

```toml
[dependencies]
# Plaintext HTTP/1.1 (default = [], lean 6.0 MiB binary)
smart_http = { pkg = "lin-community/smart-http", version = "^0.2.5" }

# Opt-in TLS 1.3 / mTLS
smart_http = { pkg = "lin-community/smart-http", version = "^0.2.5", features = ["with-tls"] }

# Opt-in TLS 1.3 / mTLS + GM/T 0024-2014 SM2 TLCP
smart_http = { pkg = "lin-community/smart-http", version = "^0.2.5", features = ["with-tls", "with-tlcp"] }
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

### Opt-In TLS 1.3 / mTLS (`features = ["with-tls"]`) & TLCP (`features = ["with-tlcp"]`)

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

Apple M6 (12 cores, 32 GiB, macOS arm64), `Lin 0.22.0-rc.1 --opt speed` vs `Go 1.27.5`, loopback `GET /ping` (`p=1` Keep-Alive, `2s` paced-connect warmup + `5s` timed, **0 errors / 0 reconnects** across every cell; default plaintext binary **`6.0 MiB`** vs Go **`7.9 MiB`**). Full reproduction and raw data in [benchmarks/README.md](benchmarks/README.md) and [benchmarks/results/concurrency_go1275_vs_smarthttp.md](benchmarks/results/concurrency_go1275_vs_smarthttp.md).

| Concurrency | Go 1.27.5 RPS | `smart-http 0.2.0` Default RPS | `smart-http 0.2.0` 256MB (`LIN_MEMLIMIT=256MiB`) RPS | `smart-http` Best / Go | p99 (Go vs `smart-http` Best) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 41,841.9 (RSS 17.5 MiB) | **54,079.7** (RSS 4.8 MiB) | 36,618.7 (RSS 4.6 MiB) | **1.29×** | 59 µs vs **39 µs** |
| 16 | 151,853.6 (RSS 20.6 MiB) | **182,765.8** (RSS 6.4 MiB) | 177,573.2 (RSS 6.7 MiB) | **1.20×** | 240 µs vs **157 µs** (256MB 166 µs) |
| 128 | 153,320.6 (RSS 23.7 MiB) | 164,952.4 (RSS 11.7 MiB) | **190,592.4** (RSS 11.4 MiB) | **1.24×** | 1,590 µs vs **913 µs** (default 1,017 µs) |
| 512 | 179,523.0 (RSS 34.0 MiB) | **193,339.5** (RSS 27.2 MiB) | 189,494.9 (RSS 27.4 MiB) | **1.08×** | 4,018 µs vs **3,223 µs** (256MB 3,494 µs) |
| 1024 | 176,804.2 (RSS 49.1 MiB) | **187,688.6** (RSS 48.4 MiB) | 178,342.3 (RSS 48.2 MiB) | **1.06×** | 7,442 µs vs **6,367 µs** (256MB 7,965 µs) |

**Pipelined Peak (`t=4, c=64, p=16`, `0` errors / `0` reconnects)**:
- `smart-http 0.2.0` default: **2,457,873.6 RPS** (`p50 392 µs`, `p99 1,023 µs`, peak RSS **9.1 MiB**) — **6.07× Go `net/http`** (`405,114.6 RPS`, `p50 2,483 µs`, `p99 3,245 µs`, RSS `21.3 MiB`)
- `smart-http 0.2.0` `LIN_MEMLIMIT=256MiB`: **2,408,520.1 RPS** (`p50 395 µs`, `p99 1,090 µs`, peak RSS **9.2 MiB**)
- `lin std.http` (`MAX_KA=1e9`) reference: `1,268,387.4 RPS` (`p=16`, RSS `19.9 MiB`); `180,854.7 RPS` (`c=64, p=1`, RSS `16.0 MiB`)

### 2. Docker Linux `epoll` Concurrency Ladder vs Go `1.26.3` (`net/http`)

OrbStack ARM64 Linux (`Linux 7.2.12`, 12 vCPU, `15.7 GiB` RAM, `golang:1.26.3-bookworm`, `--ulimit nofile=65536:65536`, `somaxconn=4096`), `Lin 0.22.0-rc.1 --opt speed` vs `Go 1.26.3`, loopback `GET /ping` (`p=1` Keep-Alive, `2s` warmup + `5s` timed, **0 errors / 0 reconnects** across all 24 cells; both Lin and Go use Linux edge-triggered `epoll`, no `io_uring`; Linux ELF binary **`2.4 MiB`** `smart-http` / **`1.9 MiB`** `std.http` vs **`7.5 MiB`** Go `1.26.3`). Full report and chart in [benchmarks/results/linux_epoll_go1263_vs_lin.md](benchmarks/results/linux_epoll_go1263_vs_lin.md) (`./benchmarks/run_linux_docker_bench.sh`).

![Linux epoll HTTP/1.1 Benchmark](benchmarks/results/linux_epoll_go1263_vs_lin.png)

| Concurrency | Go `1.26.3` RPS | `smart-http 0.2.0` Default (`epoll`) RPS | `smart-http 0.2.0` 256MB (`epoll`) RPS | `Lin std.http` (`epoll`) RPS | Lin Best / Go | p99 (Go vs Lin Best) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | **128,113.6** (RSS 15.1 MiB) | 116,133.4 (RSS 4.2 MiB) | 121,739.7 (RSS **4.1 MiB**) | 123,147.2 (RSS 8.8 MiB) | 0.96× | **20 µs** vs 27 µs |
| 16 | 126,779.8 (RSS 15.9 MiB) | **522,832.0** (RSS **5.5 MiB**) | 424,961.2 (RSS 5.6 MiB) | 429,548.4 (RSS 15.4 MiB) | **4.12×** | 3,324 µs vs **138 µs** |
| 128 | 130,237.2 (RSS 18.9 MiB) | 584,830.5 (RSS **10.7 MiB**) | **600,482.1** (RSS **10.7 MiB**) | 478,899.2 (RSS 20.5 MiB) | **4.61×** | 8,990 µs vs **782 µs** |
| 512 | 410,712.3 (RSS 36.0 MiB) | 577,465.3 (RSS 27.9 MiB) | **634,460.8** (RSS **27.8 MiB**) | 317,820.7 (RSS 34.6 MiB) | **1.54×** | 10,040 µs vs **2,493 µs** |
| 1024 | 492,521.1 (RSS 56.1 MiB) | **621,567.9** (RSS 50.7 MiB) | 581,208.0 (RSS **50.4 MiB**) | 327,303.8 (RSS 60.4 MiB) | **1.26×** | 17,240 µs vs **4,548 µs** |

**Linux `epoll` Pipelined Peak (`t=4, c=64, p=16`, `0` errors / `0` reconnects)**:
- `smart-http 0.2.0` default (`epoll`): **3,283,235.8 RPS** (`p50 257 µs`, `p99 1,259 µs`, peak `VmHWM` **8.3 MiB**)
- `smart-http 0.2.0` `LIN_MEMLIMIT=256MiB` (`epoll`): **3,266,644.1 RPS** (`p50 277 µs`, `p99 1,304 µs`, peak `VmHWM` **8.3 MiB**)
- `Lin std.http` (`MAX_KA=1e9`, `epoll`): **1,446,793.8 RPS** (`p50 484 µs`, `p99 3,631 µs`, peak `VmHWM` `58.9 MiB`)
- `Go 1.26.3 net/http`: `129,879.0 RPS` (`p50 4,715 µs`, `p99 41,940 µs`, peak `VmHWM` `17.9 MiB`)

### 3. Sans-IO Core Micro-Benchmarks

Measured on `smart-http 0.2.5` with `lin bench 0.22.0` (`aarch64-macos`, `--opt speed --samples 3 --time 100ms`):

| Benchmark | Median | Throughput | B/op | allocs/op |
|---|---:|---:|---:|---:|
| `BenchParseRequestHead` | **1.2 µs** | **127.4 MB/s** | **0 B** | **0** |
| `BenchRadixRouterStaticLookup` | **104.9 ns** | — | **0 B** | **0** |
| `BenchRadixRouterParamLookup` | **633.0 ns** | — | 30 B | 2 |
| `BenchRequestCtxResetAndZeroize` | **401.6 ns** | — | **0 B** | **0** |
| `BenchPipelined16CoalescedBatch` | **21.8 µs** | **21.7 MB/s** | **0 B** | **0** |

## License

Apache-2.0 — see [LICENSE](LICENSE).
