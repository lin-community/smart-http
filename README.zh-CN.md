# smart-http

[English](README.md) | 简体中文

纯 Lin 高性能 HTTP/1.1 服务端，直接构建于 [`smart-socket`](https://github.com/lin-community/smart-socket)（`0.2.6+` 单纤程直写模式、64 分片 `MonitorCounters`、无锁 `WithSessionFactory` 与冻结 `@NoGC ByteTree`）、按需启用的社区 [`tls`](https://github.com/lin-community/tls)（`with-tls`，RFC 8446 TLS 1.3 与双向 mTLS）、按需启用的国密 [`tlcp`](https://github.com/lin-community/tlcp)（`with-tlcp`，GM/T 0024-2014 SM2 双证书 HTTPS）及 [`bytes`](https://github.com/lin-community/bytes) 之上 —— **零重写 TCP/TLS 分帧**。

## 核心特性与四道安全性能硬门禁

- **极简明文默认（`default = []`）+ 按需启用 `with-tls` / `with-tlcp`（`0.2.0`）**：
  - `smart-http 0.2.0` 默认 `[features] default = []`，纯明文 HTTP/1.1 服务端零引入 TLS/TLCP/GM/PQC/ASN.1 加密依赖（实测原生二进制仅 `6.0 MiB`，比 Go `net/http` 的 `7.9 MiB` 小 24%）。
  - 需要 HTTPS 时显式开启 `features = ["with-tls"]`（TLS 1.3、X25519MLKEM768 抗量子混合密钥交换、fail-closed 双向 mTLS 并将客户端证书主体注入 `ctx.PeerSubject()`）或 `features = ["with-tls", "with-tlcp"]`（国密 GM/T 0024-2014 SM2 双证书）。
  - 每连接单纤程直写架构（`ServerOptions.directWrite = true`、`WithSessionFactory`、64 分片 `MonitorCounters`），彻底消除 HTTP/1.1 热路径上的写协程 Channel 切换、全局连接表互斥锁以及逐请求堆分配。
  - Sans-IO 协议核心（`errors.lin`、`ctx.lin`、`parser.lin`、`body.lin`、`router.lin`、`response.lin`、`adapter.lin`）完全独立，支持 `wasm32-wasi`、`x86_64-linux`、`x86_64-windows` 与 native 四目标零警告编译；网络传输层清晰隔离于 `@file:When(BuildTarget.HAS_NET)`。
- **门禁 1 — 严格 RFC 9112 请求走私防御**：
  - 128 位 SIMD（`core.simd.U8x16`）CRLF/NUL 扫描、256 字节 `const` LUT 字符校验与单遍零分配切片索引解析（`1.0 µs`、`145.3 MB/s`、`0 B/op`、`0 allocs/op`）。
  - 拒绝冲突的 `Content-Length` + `Transfer-Encoding`、全部重复或逗号拼接的 `Content-Length`、带符号/非数字/溢出 `Content-Length`、裸 CR/LF、obs-fold 折行、冒号前空白、NUL/控制字符、非法或混淆的 `Transfer-Encoding`、HTTP/1.0 `Transfer-Encoding`、非法版本（`505` / `400`）、非法 URI/方法/Host、非法分块长度/扩展以及禁止出现在 Trailer 中的分帧头（`Content-Length`/`Transfer-Encoding`/`Host`）。
  - 全面强制可配置 `HttpLimits`（`maxUriBytes` → `414`、`maxHeaderLineBytes`/`maxHeaderCount`/`maxHeaderBytes` 含未闭合慢速攻击预检 → `431`、`maxBodyBytes` → `413`）及出站 CRLF 响应拆分防御。
- **门禁 2 — 有界流式大请求体**：
  - 增量 `BodyDecoder` + `StreamBodyHandlerFn` 以有界切片流式消费 `Content-Length` 与 `Transfer-Encoding: chunked` 请求体，绝不将无界负载缓存在内存中。
  - 流式过程中实时强制 `maxBodyBytes`（超限立即返回 `413 Payload Too Large` + `Connection: close`）；针对提前响应留下的未读请求体，有界范围内（`<= maxDrainBytes`）精确排空，超界强制断开，确保管线化长连接永不失步。
- **门禁 3 — 池化 `RequestCtx` 零泄漏隔离**：
  - 每连接复用与池化 `RequestCtx` 在每次复用前强制清空并覆写全部请求/响应槽位，并对已写入的请求体、响应体及敏感认证/Cookie/Header 缓冲区执行显式 `0u8` 清零（`ZeroizeBytes`），同时跳过未触碰空缓冲区的无效 memset，兼顾零泄漏安全与低延迟。
- **门禁 4 — 零延迟刷写、管线化合并批处理、零拷贝 I/O 与冻结 `ByteTree` 路由**：
  - 默认无限长连接（`maxKeepAliveRequests = 0`，可按需配置上限）。
  - 按 HTTP 方法分树的 `RadixRouter`：内置冻结 `@NoGC smart_socket.ByteTree[I64]` 精确静态路由快表（`111.8 ns`、`0 B/op`、`0 allocs/op`），未命中无缝回退压缩基数树支持 `:param` 参数路由、`*wildcard` 通配符路由及带 `Allow` 头的自动 `405 Method Not Allowed`。
  - 当 `!keepAlive || bufferedInput == 0 || outBuf >= flushThreshold` 时立即刷写（`p=1` 零额外延迟，`p=16` 管线化请求合并为单次批量写）。
  - 内置大响应体（`>= 4 KiB`）向量化零拷贝写（`FlushOutVectored` / `TcpStream.WriteAllVectored`）、内核零拷贝 `ctx.SendFile` / `ctx.SendFileRange`（TLS/TLCP/WASI 自动有界分块回退）、`SharedBytes` 静态响应零拷贝快路径、`SwitchableProtocol` 协议热升级（含 RFC 6455 WebSocket 校验与 `ComputeWebSocketAccept`，粘包零丢字节）、原生 `Session.Hijack()`，以及面向 `arbor` 与 `edge` 的 `HttpHandler` / `HttpServerAdapter` Trait。

## 安装

要求 Lin `>=0.22.0`。自 `0.2.0` 起（当前 `0.2.5`）默认 `[features] default = []`（纯明文 HTTP/1.1，零加密包冗余）：

```toml
[dependencies]
# 纯明文 HTTP/1.1（默认 default = []，精简 6.0 MiB 二进制）
smart_http = { pkg = "lin-community/smart-http", version = "^0.2.5" }

# 按需启用 TLS 1.3 / mTLS
smart_http = { pkg = "lin-community/smart-http", version = "^0.2.5", features = ["with-tls"] }

# 按需启用 TLS 1.3 / mTLS + 国密 GM/T 0024-2014 SM2 TLCP
smart_http = { pkg = "lin-community/smart-http", version = "^0.2.5", features = ["with-tls", "with-tlcp"] }
```

## 快速开始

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

### 按需启用 TLS 1.3 / 双向 mTLS（`with-tls`）与国密 TLCP（`with-tlcp`）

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

## 基准测试

### 1. HTTP/1.1 并发阶梯对比 Go `1.27.5`（`net/http`）

Apple M6（12 核，32 GiB，macOS arm64），`Lin 0.22.0-rc.1 --opt speed` 对比 `Go 1.27.5`，回环 `GET /ping`（`p=1` Keep-Alive，`2s` 分批建连预热 + `5s` 正式计时，全档 **0 错误 / 0 重连**；默认明文二进制 **`6.0 MiB`** vs Go **`7.9 MiB`**）。完整复现脚本与原始数据见 [benchmarks/README.md](benchmarks/README.md) 与 [benchmarks/results/concurrency_go1275_vs_smarthttp.md](benchmarks/results/concurrency_go1275_vs_smarthttp.md)。

| 并发 | Go 1.27.5 RPS | `smart-http 0.2.0` 默认 RPS | `smart-http 0.2.0` 256MB (`LIN_MEMLIMIT=256MiB`) RPS | `smart-http` 最优 / Go | p99 (Go vs `smart-http` 最优) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 41,841.9 (RSS 17.5 MiB) | **54,079.7** (RSS 4.8 MiB) | 36,618.7 (RSS 4.6 MiB) | **1.29×** | 59 µs vs **39 µs** |
| 16 | 151,853.6 (RSS 20.6 MiB) | **182,765.8** (RSS 6.4 MiB) | 177,573.2 (RSS 6.7 MiB) | **1.20×** | 240 µs vs **157 µs** (256MB 166 µs) |
| 128 | 153,320.6 (RSS 23.7 MiB) | 164,952.4 (RSS 11.7 MiB) | **190,592.4** (RSS 11.4 MiB) | **1.24×** | 1,590 µs vs **913 µs** (默认 1,017 µs) |
| 512 | 179,523.0 (RSS 34.0 MiB) | **193,339.5** (RSS 27.2 MiB) | 189,494.9 (RSS 27.4 MiB) | **1.08×** | 4,018 µs vs **3,223 µs** (256MB 3,494 µs) |
| 1024 | 176,804.2 (RSS 49.1 MiB) | **187,688.6** (RSS 48.4 MiB) | 178,342.3 (RSS 48.2 MiB) | **1.06×** | 7,442 µs vs **6,367 µs** (256MB 7,965 µs) |

**管线化峰值（`t=4, c=64, p=16`，`0` 错误 / `0` 重连）**：
- `smart-http 0.2.0` 默认：**2,457,873.6 RPS**（`p50 392 µs`、`p99 1,023 µs`、峰值 RSS **9.1 MiB**）—— **6.07× Go `net/http`**（`405,114.6 RPS`、`p50 2,483 µs`、`p99 3,245 µs`、RSS `21.3 MiB`）
- `smart-http 0.2.0` `LIN_MEMLIMIT=256MiB`：**2,408,520.1 RPS**（`p50 395 µs`、`p99 1,090 µs`、峰值 RSS **9.2 MiB**）
- `lin std.http`（`MAX_KA=1e9`）参考：`1,268,387.4 RPS`（`p=16`，RSS `19.9 MiB`）；`180,854.7 RPS`（`c=64, p=1`，RSS `16.0 MiB`）

### 2. Docker Linux `epoll` 并发阶梯对比 Go `1.26.3`（`net/http`）

OrbStack ARM64 Linux（`Linux 7.2.12`，12 核，`15.7 GiB` 内存，`golang:1.26.3-bookworm`，`--ulimit nofile=65536:65536`，`somaxconn=4096`），`Lin 0.22.0-rc.1 --opt speed` 对比 `Go 1.26.3`，回环 `GET /ping`（`p=1` Keep-Alive，`2s` 预热 + `5s` 正式计时，24 组全档 **0 错误 / 0 重连**；Lin 与 Go 均基于 Linux 边缘触发 `epoll`，无 `io_uring`；Linux ELF 二进制体积 **`2.4 MiB`** `smart-http` / **`1.9 MiB`** `std.http` vs **`7.5 MiB`** Go `1.26.3`）。完整报告与图表见 [benchmarks/results/linux_epoll_go1263_vs_lin.md](benchmarks/results/linux_epoll_go1263_vs_lin.md)（`./benchmarks/run_linux_docker_bench.sh`）。

![Linux epoll HTTP/1.1 并发基准](benchmarks/results/linux_epoll_go1263_vs_lin.png)

| 并发 | Go `1.26.3` RPS | `smart-http 0.2.0` 默认 (`epoll`) RPS | `smart-http 0.2.0` 256MB (`epoll`) RPS | `Lin std.http` (`epoll`) RPS | Lin 最优 / Go | p99 (Go vs Lin 最优) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | **128,113.6** (RSS 15.1 MiB) | 116,133.4 (RSS 4.2 MiB) | 121,739.7 (RSS **4.1 MiB**) | 123,147.2 (RSS 8.8 MiB) | 0.96× | **20 µs** vs 27 µs |
| 16 | 126,779.8 (RSS 15.9 MiB) | **522,832.0** (RSS **5.5 MiB**) | 424,961.2 (RSS 5.6 MiB) | 429,548.4 (RSS 15.4 MiB) | **4.12×** | 3,324 µs vs **138 µs** |
| 128 | 130,237.2 (RSS 18.9 MiB) | 584,830.5 (RSS **10.7 MiB**) | **600,482.1** (RSS **10.7 MiB**) | 478,899.2 (RSS 20.5 MiB) | **4.61×** | 8,990 µs vs **782 µs** |
| 512 | 410,712.3 (RSS 36.0 MiB) | 577,465.3 (RSS 27.9 MiB) | **634,460.8** (RSS **27.8 MiB**) | 317,820.7 (RSS 34.6 MiB) | **1.54×** | 10,040 µs vs **2,493 µs** |
| 1024 | 492,521.1 (RSS 56.1 MiB) | **621,567.9** (RSS 50.7 MiB) | 581,208.0 (RSS **50.4 MiB**) | 327,303.8 (RSS 60.4 MiB) | **1.26×** | 17,240 µs vs **4,548 µs** |

**Linux `epoll` 管线化峰值（`t=4, c=64, p=16`，`0` 错误 / `0` 重连）**：
- `smart-http 0.2.0` 默认（`epoll`）：**3,283,235.8 RPS**（`p50 257 µs`、`p99 1,259 µs`、峰值 `VmHWM` **8.3 MiB**）
- `smart-http 0.2.0` `LIN_MEMLIMIT=256MiB`（`epoll`）：**3,266,644.1 RPS**（`p50 277 µs`、`p99 1,304 µs`、峰值 `VmHWM` **8.3 MiB**）
- `Lin std.http`（`MAX_KA=1e9`，`epoll`）：**1,446,793.8 RPS**（`p50 484 µs`、`p99 3,631 µs`、峰值 `VmHWM` `58.9 MiB`）
- `Go 1.26.3 net/http`：`129,879.0 RPS`（`p50 4,715 µs`、`p99 41,940 µs`、峰值 `VmHWM` `17.9 MiB`）

### 3. Sans-IO 核心微基准

实测于 `smart-http 0.2.5`、`lin bench 0.22.0`（`aarch64-macos`，`--opt speed --samples 3 --time 100ms`）：

| 基准项 | 中位数 | 吞吐 | B/op | allocs/op |
|---|---:|---:|---:|---:|
| `BenchParseRequestHead` | **1.2 µs** | **127.4 MB/s** | **0 B** | **0** |
| `BenchRadixRouterStaticLookup` | **104.9 ns** | — | **0 B** | **0** |
| `BenchRadixRouterParamLookup` | **633.0 ns** | — | 30 B | 2 |
| `BenchRequestCtxResetAndZeroize` | **401.6 ns** | — | **0 B** | **0** |
| `BenchPipelined16CoalescedBatch` | **21.8 µs** | **21.7 MB/s** | **0 B** | **0** |

## 许可证

Apache-2.0 — 详见 [LICENSE](LICENSE)。
