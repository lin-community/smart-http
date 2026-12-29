# smart-http

[English](README.md) | 简体中文

纯 Lin 高性能 HTTP/1.1 服务端，直接构建于 [`smart-socket`](https://github.com/lin-community/smart-socket)、社区 [`tls`](https://github.com/lin-community/tls)（RFC 8446 TLS 1.3 与双向 mTLS）、可选国密 [`tlcp`](https://github.com/lin-community/tlcp)（GM/T 0024-2014 SM2 双证书 HTTPS）及 [`bytes`](https://github.com/lin-community/bytes) 之上 —— **零重写 TCP/TLS 分帧**。

## 核心特性与四道安全性能硬门禁

- **直接复用 `smart-socket` + `tls` + `tlcp`**：
  - 直接复用 `smart-socket` 的 `QuickServer`、`Protocol`、`SwitchableProtocol`、`SharedBytes` 零拷贝批量写与 `Session.Hijack()`。
  - 通过 `CustomTransport` 无缝挂载社区 `tls` `0.5.0`（TLS 1.3、X25519MLKEM768 抗量子混合密钥交换、fail-closed 双向 mTLS 并将客户端证书主体注入 `ctx.PeerSubject()`）及可选 `tlcp` `0.1.4`（国密 SM2 签名+加密双证书）。
  - Sans-IO 协议核心（`errors.lin`、`ctx.lin`、`parser.lin`、`body.lin`、`router.lin`、`response.lin`、`adapter.lin`）完全独立，支持 `wasm32-wasi`、`x86_64-linux` 与 native 三目标零警告编译；网络传输层清晰隔离于 `@file:When(BuildTarget.HAS_NET)`。
- **门禁 1 — 严格 RFC 9112 请求走私防御**：
  - 拒绝冲突的 `Content-Length` + `Transfer-Encoding`、全部重复或逗号拼接的 `Content-Length`、带符号/非数字/溢出 `Content-Length`、裸 CR/LF、obs-fold 折行、冒号前空白、NUL/控制字符、非法或混淆的 `Transfer-Encoding`、HTTP/1.0 `Transfer-Encoding`、非法版本（`505` / `400`）、非法 URI/方法/Host、非法分块长度/扩展以及禁止出现在 Trailer 中的分帧头（`Content-Length`/`Transfer-Encoding`/`Host`）。
  - 全面强制可配置 `HttpLimits`（`maxUriBytes` → `414`、`maxHeaderLineBytes`/`maxHeaderCount`/`maxHeaderBytes` 含未闭合慢速攻击预检 → `431`、`maxBodyBytes` → `413`）及出站 CRLF 响应拆分防御。
- **门禁 2 — 有界流式大请求体**：
  - 增量 `BodyDecoder` + `StreamBodyHandlerFn` 以有界切片流式消费 `Content-Length` 与 `Transfer-Encoding: chunked` 请求体，绝不将无界负载缓存在内存中。
  - 流式过程中实时强制 `maxBodyBytes`（超限立即返回 `413 Payload Too Large` + `Connection: close`）；针对提前响应留下的未读请求体，有界范围内（`<= maxDrainBytes`）精确排空，超界强制断开，确保管线化长连接永不失步。
- **门禁 3 — 池化 `RequestCtx` 零泄漏隔离**：
  - `RequestCtxPool` 每次归还前强制清空并覆写全部请求/响应槽位，并对请求体、响应体及敏感认证/Cookie/Header 缓冲区执行显式 `0u8` 清零（`ZeroizeBytes`），彻底杜绝跨请求信息泄漏。
- **门禁 4 — 零延迟刷写、管线化合并批处理与零分配路由**：
  - 默认无限长连接（`maxKeepAliveRequests = 0`，可按需配置上限）。
  - 按 HTTP 方法分树的压缩 `RadixRouter`：支持静态路由（`0 B/op`、`0 allocs/op`）、`:param` 参数路由、`*wildcard` 通配符路由，以及带 `Allow` 头的自动 `405 Method Not Allowed`。
  - 当 `!keepAlive || bufferedInput == 0 || outBuf >= flushThreshold` 时立即刷写（`p=1` 零额外延迟，`p=16` 管线化请求合并为单次批量写）。
  - 内置 `SwitchableProtocol` 协议热升级（含 RFC 6455 WebSocket 校验与 `ComputeWebSocketAccept`，粘包零丢字节）、原生 `Session.Hijack()`、`SharedBytes` 静态响应零拷贝快路径，以及面向 `tram` 与 `lin-edge` 的 `HttpHandler` / `HttpServerAdapter` Trait。

## 安装

要求 Lin `>=0.22.0`。在 `lin.toml` 中添加依赖：

```toml
[dependencies]
smart_http = { pkg = "lin-community/smart-http", version = "^0.1.0" }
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

Sans-IO 核心热路径实测（`lin 0.22.0-dev`，Apple Silicon `aarch64-macos`，`--samples 3 --time 150ms`）：

| 基准项 | 中位数 | 吞吐 | B/op | allocs/op |
|---|---:|---:|---:|---:|
| `BenchParseRequestHead` | 3.3 us | 44.2 MB/s | 298 B | 16 |
| `BenchRadixRouterStaticLookup` | 270.2 ns | — | **0 B** | **0** |
| `BenchRadixRouterParamLookup` | 604.4 ns | — | 32 B | 2 |
| `BenchRequestCtxResetAndZeroize` | 339.4 ns | — | **0 B** | **0** |
| `BenchPipelined16CoalescedBatch` | 38.8 us | 12.2 MB/s | 1.3 KB | 84 |

## 许可证

Apache-2.0 — 详见 [LICENSE](LICENSE)。
