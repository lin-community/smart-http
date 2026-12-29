# HTTP RPS Benchmark Suite

English | [简体中文](#简体中文)

Portable, reproducible HTTP/1.1 loopback benchmark suite comparing `smart-http`, `smart-socket`, `std.net`, `std.http`, Go (`net/http` and raw `net`), and a raw C `kqueue` baseline using a multi-threaded C `kqueue` load generator (`bench_http.c`).

## Quick Reproduction

```bash
# Build into ./.bench-out/ and run quick trials (1s warmup + 3x2s per profile)
./benchmarks/run_bench.sh

# Build only, or run longer trials (2s warmup + 3x5s, c=64 and c=128)
./benchmarks/run_bench.sh build
./benchmarks/run_bench.sh full

# Specify a custom Lin compiler binary or worker count
LIN_BIN=/path/to/lin LIN_MAXPROCS_BENCH=8 ./benchmarks/run_bench.sh
```

Notes:
- `run_bench.sh` auto-detects `lin` on `PATH` (or `$LIN_BIN`), `clang`/`cc`, and optional `go`.
- All compiled binaries, logs, and CSV outputs go into `benchmarks/.bench-out/` (gitignored).
- All spawned server PIDs are cleaned up automatically on `EXIT`/`INT`/`TERM`.
- `bench_http.c` and `c_http_server.c` use `kqueue` (macOS / BSD).
- `lin_ss_http/lin.toml` resolves `lin-community/smart-socket` from the package registry; `lin_smart_http/lin.toml` points directly to this repository (`path = "../.."`) so it benchmarks the local checkout.

## Layout

| Path | Description |
|---|---|
| `bench_http.c` | Multi-threaded C `kqueue` HTTP/1.1 load generator with microsecond latency histogram (`-p 1..64` pipelining) |
| `c_http_server.c` | Raw C `kqueue` HTTP/1.1 keep-alive baseline server |
| `go_http/go_raw_http.go` | Go raw TCP (`net`) pipelined HTTP/1.1 baseline server |
| `go_http/go_std_http.go` | Go standard library `net/http` baseline server |
| `lin_ss_http/` | Lin `smart-socket` raw HTTP/1.1 batch decoder server (`SharedBytes` zero-copy responses) |
| `lin_net_http/` | Lin `std.net` raw TCP pipelined HTTP/1.1 server |
| `lin_std_http/` | Lin `std.http` server (`MAX_KA` configurable) |
| `lin_smart_http/` | Lin `smart-http` `SmartHttpServer` + `RadixRouter` server (`/ping`) |
| `run_bench.sh` | Portable build + benchmark runner |
| `results/http-rps-baseline-m6.csv` | Raw baseline measurements (C / Go / `std.net` / `std.http` / `smart-socket`) |
| `results/stage3a-v03-m6.csv` | Raw `smart-http`, `tram v0.3`, and `edge v0.3` measurements |

## Methodology

- **Host**: Apple M6 (12 cores, 32 GiB RAM, macOS arm64), loopback `127.0.0.1`
- **Build**: `lin build --opt speed`, `clang -O3 -pthread`
- **Load profiles**: `-t 4 -c 64 -p 1` (single request/response per connection) and `-t 4 -c 64 -p 16` (HTTP/1.1 pipelined depth 16); baseline CSV also includes `-t 6 -c 128`
- **Sampling**: Median of 3 consecutive trials per profile after warmup; RSS (`MiB`) and CPU% sampled via `ps` at the midpoint of each trial.

## Verified Results (Apple M6)

### 1. Full HTTP Frameworks & Stacks (`LIN_MAXPROCS=8`, `-t 4 -c 64`, 1s warmup + 3×2s)

Source: [`results/stage3a-v03-m6.csv`](results/stage3a-v03-m6.csv)

| Server | Path / Wire Size | Profile | Median RPS | p50 | p99 | Median RSS | Errors / Reconn |
|---|---|---|---:|---:|---:|---:|---:|
| `smart-http` (`SmartHttpServer`) | `/ping` (141 B) | `p=1` | **166,188** | 374 µs | 759 µs | 21.0 MiB | 0 / 0 |
| `smart-http` (`SmartHttpServer`) | `/ping` (141 B) | `p=16` | **276,004** | 3,570 µs | 7,180 µs | 25.1 MiB | 0 / 0 |
| `tram v0.3` (`SmartHttpAdapter`) | `/healthz` (511 B) | `p=1` | **159,176** | 384 µs | 1,042 µs | **23.0 MiB** | 0 / 0 |
| `tram v0.3` (`SmartHttpAdapter`) | `/healthz` (511 B) | `p=16` | **264,269** | 3,733 µs | 7,462 µs | 30.5 MiB | 0 / 0 |
| `edge v0.3` (`smart-http`) | `/healthz` (263 B) | `p=1` | **93,093** | 474 µs | 2,851 µs | 52.3 MiB | 0 / 0 |
| `edge v0.3` (`smart-http`) | `/healthz` (263 B) | `p=16` | **105,243** | 9,399 µs | 19,930 µs | 76.5 MiB | 0 / 0 |
| `tram v0.3` (`std.http` adapter) | `/healthz` (486 B) | `p=1` | 3,863 | 809 µs | 1,480 µs | 63.6 MiB | 77 / 73,865 |
| `tram v0.3` (`std.http` adapter) | `/healthz` (486 B) | `p=16` | 1 | 1,781 µs | 2,765 µs | 63.6 MiB | 181 / 11 |

Notes:
- `smart-http`, `tram v0.3` (`SmartHttpAdapter`), and `edge v0.3` all completed with **0 errors and 0 reconnects**.
- `edge v0.3` RSS spanned 42.0–58.1 MiB (`p=1`) and 66.8–83.6 MiB (`p=16`) across the 3 trials.
- The `tram v0.3` `std.http` adapter failed under sustained loopback load because its response path forced connection closure on every request.

### 2. Transport & Runtime Baselines (`-t 4 -c 64`, 2s warmup + 3×5s)

Source: [`results/http-rps-baseline-m6.csv`](results/http-rps-baseline-m6.csv)

| Server | Config | `p=1` Median RPS | `p=1` p50 | `p=16` Median RPS (Peak) | `p=16` p50 | `p=16` RSS | Errors / Reconn |
|---|---|---:|---:|---:|---:|---:|---:|
| `smart-socket` raw HTTP | `LIN_MAXPROCS=4` | **181,188** | 347 µs | **2,695,339** (2,729,018) | 372 µs | 15.2 MiB | 0 / 0 |
| `smart-socket` raw HTTP | `LIN_MAXPROCS=8` | **180,762** | 348 µs | **2,647,853** (2,775,947) | 375 µs | 16.6 MiB | 0 / 0 |
| `std.net` raw HTTP | `LIN_MAXPROCS=8` | 171,742 | 361 µs | 2,603,533 (2,627,732) | 383 µs | 14.8 MiB | 0 / 0 |
| `std.http` (`MAX_KA=1e9`) | `LIN_MAXPROCS=8` | 142,013 | 425 µs | 306,961 (309,846) | 3,006 µs | 28.2 MiB | 0 / 0 |
| `c_raw_kqueue` | `w=8` | 176,604 | 342 µs | 1,941,434 (2,969,020) | 454 µs | 2.3 MiB | 0 / 0 |
| `go_raw_net` | default | 108,675 | 455 µs | 1,682,214 (1,801,231) | 437 µs | 10.0 MiB | 0 / 0 |
| `go_std_http` | default | 151,170 | 379 µs | 284,889 (392,494) | 2,725 µs | 21.4 MiB | 0 / 0 |

---

## 简体中文

可移植、可复现的 HTTP/1.1 回环基准测试套件，使用多线程 C `kqueue` 压测器（`bench_http.c`）横向对比 `smart-http`、`smart-socket`、`std.net`、`std.http`、Go（`net/http` 与裸 `net`）以及 C `kqueue` 裸基线。

### 一键复现

```bash
# 编译到 ./.bench-out/ 并运行快速基准（每档 1s 预热 + 3×2s）
./benchmarks/run_bench.sh

# 仅编译，或运行完整长时基准（2s 预热 + 3×5s，含 c=64 与 c=128）
./benchmarks/run_bench.sh build
./benchmarks/run_bench.sh full

# 指定 Lin 编译器与调度线程数
LIN_BIN=/path/to/lin LIN_MAXPROCS_BENCH=8 ./benchmarks/run_bench.sh
```

说明：
- `run_bench.sh` 自动探测 `PATH` 中的 `lin`（或 `$LIN_BIN`）、`clang`/`cc` 与可选的 `go`。
- 所有编译产物、日志和 CSV 输出均写入 `benchmarks/.bench-out/`（已加入 `.gitignore`）。
- 退出或中断时通过 `trap` 自动清理所有服务端进程。
- `bench_http.c` 与 `c_http_server.c` 依赖 `kqueue`（macOS / BSD）。
- `lin_smart_http/lin.toml` 通过相对路径 `path = "../.."` 直接引用当前仓库的 `smart-http`。

### 已验证结果摘要（Apple M6，`LIN_MAXPROCS=8`，`-t 4 -c 64`）

- **`smart-socket` 裸 HTTP（`p=16`）**：`LIN_MAXPROCS=4` 中位数 **2.70M RPS**；`LIN_MAXPROCS=8` 峰值 **2.78M RPS**（中位数 2.65M RPS，RSS 16.6 MiB，0 错误/0 重连）。
- **`smart-http`（`SmartHttpServer`, `/ping`, 141 B）**：`p=1` **166.2k RPS**（p50 374 µs，RSS 21.0 MiB）；`p=16` **276.0k RPS**（RSS 25.1 MiB，0 错误/0 重连）。
- **`tram v0.3`（`SmartHttpAdapter`, `/healthz`, 511 B）**：`p=1` **159.2k RPS**（p50 384 µs，RSS **23.0 MiB**）；`p=16` **264.3k RPS**（RSS 30.5 MiB，0 错误/0 重连）。
- **`edge v0.3`（`smart-http`, `/healthz`, 263 B）**：`p=1` **93.1k RPS**（RSS 52.3 MiB）；`p=16` **105.2k RPS**（RSS 76.5 MiB，0 错误/0 重连）。

完整原始数据见 [`results/http-rps-baseline-m6.csv`](results/http-rps-baseline-m6.csv) 与 [`results/stage3a-v03-m6.csv`](results/stage3a-v03-m6.csv)。
