# smart-http

[English](README.md) | 简体中文

纯 Lin 高性能 HTTP/1.1 服务端，直接构建于 [`smart-socket`](https://github.com/lin-community/smart-socket)（`0.2.5+` 单纤程直写模式与无锁 `WithSessionFactory`）、可选社区 [`tls`](https://github.com/lin-community/tls)（`with-tls`，RFC 8446 TLS 1.3 与双向 mTLS）、可选国密 [`tlcp`](https://github.com/lin-community/tlcp)（`with-tlcp`，GM/T 0024-2014 SM2 双证书 HTTPS）及 [`bytes`](https://github.com/lin-community/bytes) 之上 —— **零重写 TCP/TLS 分帧**。

## 核心特性与四道安全性能硬门禁

- **直接复用 `smart-socket` + 可选 `with-tls` / `with-tlcp` 特性**：
  - 每连接单纤程直写架构（`ServerOptions.directWrite = true`、`WithSessionFactory`），彻底消除 HTTP/1.1 热路径上的写协程 Channel 切换、全局连接表互斥锁以及逐请求堆分配。
  - 通过 `CustomTransport` 无缝挂载社区 `tls`（`>=0.5.2`，特性 `"with-tls"`：TLS 1.3、X25519MLKEM768 抗量子混合密钥交换、fail-closed 双向 mTLS 并将客户端证书主体注入 `ctx.PeerSubject()`）及可选 `tlcp`（`>=0.1.5`，特性 `"with-tlcp"`：国密 SM2 签名+加密双证书）。`0.1.x` 默认开启双特性保持向后兼容；纯明文 HTTP 场景可在依赖边传 `features = []` 裁剪 TLS/TLCP 依赖（实测明文二进制仅 `6.0 MiB`，小于 Go `net/http` 的 `7.9 MiB`）。
  - Sans-IO 协议核心（`errors.lin`、`ctx.lin`、`parser.lin`、`body.lin`、`router.lin`、`response.lin`、`adapter.lin`）完全独立，支持 `wasm32-wasi`、`x86_64-linux`、`x86_64-windows` 与 native 四目标零警告编译；网络传输层清晰隔离于 `@file:When(BuildTarget.HAS_NET)`。
- **门禁 1 — 严格 RFC 9112 请求走私防御**：
  - 128 位 SIMD（`core.simd.U8x16`）CRLF/NUL 扫描与单遍零分配切片索引解析（`0 B/op`、`0 allocs/op`）。
  - 拒绝冲突的 `Content-Length` + `Transfer-Encoding`、全部重复或逗号拼接的 `Content-Length`、带符号/非数字/溢出 `Content-Length`、裸 CR/LF、obs-fold 折行、冒号前空白、NUL/控制字符、非法或混淆的 `Transfer-Encoding`、HTTP/1.0 `Transfer-Encoding`、非法版本（`505` / `400`）、非法 URI/方法/Host、非法分块长度/扩展以及禁止出现在 Trailer 中的分帧头（`Content-Length`/`Transfer-Encoding`/`Host`）。
  - 全面强制可配置 `HttpLimits`（`maxUriBytes` → `414`、`maxHeaderLineBytes`/`maxHeaderCount`/`maxHeaderBytes` 含未闭合慢速攻击预检 → `431`、`maxBodyBytes` → `413`）及出站 CRLF 响应拆分防御。
- **门禁 2 — 有界流式大请求体**：
  - 增量 `BodyDecoder` + `StreamBodyHandlerFn` 以有界切片流式消费 `Content-Length` 与 `Transfer-Encoding: chunked` 请求体，绝不将无界负载缓存在内存中。
  - 流式过程中实时强制 `maxBodyBytes`（超限立即返回 `413 Payload Too Large` + `Connection: close`）；针对提前响应留下的未读请求体，有界范围内（`<= maxDrainBytes`）精确排空，超界强制断开，确保管线化长连接永不失步。
- **门禁 3 — 池化 `RequestCtx` 零泄漏隔离**：
  - 每连接复用与池化 `RequestCtx` 在每次复用前强制清空并覆写全部请求/响应槽位，并对已写入的请求体、响应体及敏感认证/Cookie/Header 缓冲区执行显式 `0u8` 清零（`ZeroizeBytes`），同时跳过未触碰空缓冲区的无效 memset，兼顾零泄漏安全与低延迟。
- **门禁 4 — 零延迟刷写、管线化合并批处理、零拷贝 I/O 与零分配路由**：
  - 默认无限长连接（`maxKeepAliveRequests = 0`，可按需配置上限）。
  - 按 HTTP 方法分树的压缩 `RadixRouter`：支持零分配字节切片静态路由（`0 B/op`、`0 allocs/op`）、`:param` 参数路由、`*wildcard` 通配符路由，以及带 `Allow` 头的自动 `405 Method Not Allowed`。
  - 当 `!keepAlive || bufferedInput == 0 || outBuf >= flushThreshold` 时立即刷写（`p=1` 零额外延迟，`p=16` 管线化请求合并为单次批量写）。
  - 内置大响应体（`>= 4 KiB`）向量化零拷贝写（`FlushOutVectored` / `TcpStream.WriteAllVectored`）、内核零拷贝 `ctx.SendFile` / `ctx.SendFileRange`（TLS/TLCP/WASI 自动有界分块回退）、`SharedBytes` 静态响应零拷贝快路径、`SwitchableProtocol` 协议热升级（含 RFC 6455 WebSocket 校验与 `ComputeWebSocketAccept`，粘包零丢字节）、原生 `Session.Hijack()`，以及面向 `arbor` 与 `edge` 的 `HttpHandler` / `HttpServerAdapter` Trait。

## 安装

要求 Lin `>=0.22.0-rc.1`。在 `lin.toml` 中添加依赖：

```toml
[dependencies]
smart_http = { pkg = "lin-community/smart-http", version = "^0.1.4" }
```

可选特性裁剪（`0.1.x` 默认 `default = ["with-tls", "with-tlcp"]`）：

```toml
# 纯明文 HTTP/1.1（精简二进制，不引入 tls/tlcp/gm/pqc/asn1 依赖）
smart_http = { pkg = "lin-community/smart-http", version = "^0.1.4", features = [] }

# 仅启用 TLS 1.3 / mTLS（不引入国密 TLCP）
smart_http = { pkg = "lin-community/smart-http", version = "^0.1.4", features = ["with-tls"] }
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

### TLS 1.3 / 双向 mTLS 与可选国密 TLCP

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

Apple M6（12 核，32 GiB，macOS arm64），`Lin 0.22.0-rc.1 --opt speed` 对比 `Go 1.27.5`，回环 `GET /ping`（`p=1` Keep-Alive，`2s` 分批建连预热 + `5s` 正式计时，全档 **0 错误 / 0 重连**；明文二进制 `6.0 MiB` vs Go `7.9 MiB`）。完整复现脚本与原始数据见 [benchmarks/README.md](benchmarks/README.md) 与 [benchmarks/results/concurrency_go1275_vs_smarthttp.md](benchmarks/results/concurrency_go1275_vs_smarthttp.md)。

| 并发 | Go 1.27.5 RPS | `smart-http` 默认 RPS | `smart-http` 256MB (`LIN_MEMLIMIT=256MiB`) RPS | `smart-http` 最优 / Go | p99 (Go vs `smart-http` 最优) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 49,471.8 (RSS 17.6 MiB) | 53,288.9 (RSS 4.5 MiB) | **55,322.3** (RSS 4.7 MiB) | **1.12×** | 35 µs vs **34 µs** (默认 41 µs) |
| 16 | 164,227.5 (RSS 20.3 MiB) | 172,653.6 (RSS 6.4 MiB) | **180,554.4** (RSS 6.2 MiB) | **1.10×** | 205 µs vs **165 µs** (默认 179 µs) |
| 128 | 172,958.5 (RSS 22.6 MiB) | **192,046.0** (RSS 11.5 MiB) | 182,598.0 (RSS 11.4 MiB) | **1.11×** | 1,430 µs vs **858 µs** (256MB 996 µs) |
| 512 | 174,086.3 (RSS 34.8 MiB) | **182,771.7** (RSS 27.6 MiB) | 176,447.0 (RSS 27.5 MiB) | **1.05×** | 4,164 µs vs **3,828 µs** (256MB 4,094 µs) |
| 1024 | 163,825.8 (RSS 49.2 MiB) | 174,697.6 (RSS 50.1 MiB) | **178,259.2** (RSS 49.7 MiB) | **1.09×** | 8,608 µs vs **7,162 µs** (默认 7,864 µs) |

**管线化峰值（`t=4, c=64, p=16`，`0` 错误 / `0` 重连）**：
- `smart-http 0.1.4` 默认：**2,276,556.1 RPS**（`p50 412 µs`、`p99 1,297 µs`、峰值 RSS **9.1 MiB**）—— **5.74× Go `net/http`**（`396,336.8 RPS`、`p50 2,525 µs`、`p99 3,542 µs`、RSS `22.1 MiB`）
- `smart-http 0.1.4` `LIN_MEMLIMIT=256MiB`：**2,195,898.0 RPS**（`p50 427 µs`、`p99 1,276 µs`、峰值 RSS **9.0 MiB**）
- `lin std.http`（`MAX_KA=1e9`）参考：`1,256,329.3 RPS`（`p=16`，RSS `21.4 MiB`）；`181,443.3 RPS`（`c=64, p=1`，RSS `16.1 MiB`）

### 2. Sans-IO 核心微基准

实测于 `lin bench 0.22.0-rc.1`（`aarch64-macos`，`--samples 3 --time 150ms`）：

| 基准项 | 中位数 | 吞吐 | B/op | allocs/op |
|---|---:|---:|---:|---:|
| `BenchParseRequestHead` | **1.1 µs** | **130.8 MB/s** | **0 B** | **0** |
| `BenchRadixRouterStaticLookup` | **247.4 ns** | — | **0 B** | **0** |
| `BenchRadixRouterParamLookup` | **566.5 ns** | — | 30 B | 2 |
| `BenchRequestCtxResetAndZeroize` | **349.4 ns** | — | **0 B** | **0** |
| `BenchPipelined16CoalescedBatch` | **23.7 µs** | **20.0 MB/s** | **0 B** | **0** |

## 许可证

Apache-2.0 — 详见 [LICENSE](LICENSE)。
