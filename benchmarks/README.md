# HTTP RPS Benchmark Suite

English | [简体中文](#简体中文)

Portable, reproducible HTTP/1.1 loopback benchmark suite comparing `smart-http`, `smart-socket`, `std.net`, `std.http`, Go (`net/http` and raw `net`), and a raw C `kqueue` baseline using a multi-threaded C `kqueue` load generator (`bench_http.c` with `-w` paced-connect warmup for zero-error `c=1024` runs even under macOS `somaxconn=128`).

## Quick Reproduction

```bash
# 1. Concurrency ladder on macOS kqueue (c = 1, 16, 128, 512, 1024, p=1 + c=64 p=16 peak)
#    Go 1.27.5 net/http vs smart-http 0.2.0 (default = [] plaintext & LIN_MEMLIMIT=256MiB)
./benchmarks/run_concurrency_bench.sh

# 2. Docker Linux epoll concurrency ladder (Go 1.26.3 vs smart-http 0.2.0 & Lin std.http)
./benchmarks/run_linux_docker_bench.sh

# 2. Legacy transport/framework matrix (1s warmup + 3x2s per profile)
./benchmarks/run_bench.sh
./benchmarks/run_bench.sh full

# Custom Lin compiler binary or shorter trials
LIN_BIN=/path/to/lin WARMUP_S=1 DURATION_S=2 ./benchmarks/run_concurrency_bench.sh
```

Notes:
- All compiled binaries, logs, and raw CSV outputs go into `benchmarks/.bench-out/` (gitignored).
- All spawned server PIDs and RSS samplers are cleaned up automatically on `EXIT`/`INT`/`TERM`.
- `bench_http.c` supports both **Linux `epoll`** (`#ifdef __linux__`) and **macOS / BSD `kqueue`** with paced connection waves (`-w <warmup_s>`, `16` sockets/wave per thread) and counter/histogram reset after warmup so `c=1024` stays at `0 errors / 0 reconnects`. `c_http_server.c` uses `kqueue` (macOS / BSD).
- In `smart-http 0.2.0`, `[features] default = []` omits optional `tls`/`tlcp` crypto crates automatically, so `lin_smart_http/lin.toml` simply points to `path = "../.."` (`6.0 MiB` binary vs Go `7.9 MiB`).

## Layout

| Path | Description |
|---|---|
| `bench_http.c` | Multi-threaded portable C `epoll` (Linux) / `kqueue` (macOS/BSD) HTTP/1.1 load generator with paced-connect warmup (`-w`) and microsecond latency histogram (`-p 1..64`) |
| `Dockerfile.linux-bench` | Reproducible `golang:1.26.3-bookworm` + `Lin 0.22.0-rc.1` Linux `epoll` benchmark container |
| `run_linux_docker_bench.sh` | Docker Linux `epoll` concurrency ladder (`c = 1..1024`, `p=1` + `c=64, p=16`) with `/proc/$pid/status` `VmHWM` peak RSS |
| `run_concurrency_bench.sh` | Reproducible macOS `kqueue` `c = 1 / 16 / 128 / 512 / 1024` (`p=1`) + `c=64 p=16` concurrency ladder runner |
| `run_bench.sh` | Full transport/stack comparison runner (C / Go / `std.net` / `std.http` / `smart-socket` / `smart-http`) |
| `c_http_server.c` | Raw C `kqueue` HTTP/1.1 keep-alive baseline server |
| `go_http/go_std_http.go` | Go standard library `net/http` baseline server |
| `go_http/go_raw_http.go` | Go raw TCP (`net`) pipelined HTTP/1.1 baseline server |
| `lin_smart_http/` | Lin `smart-http` `SmartHttpServer` + `RadixRouter` server (`/ping`, default plaintext) |
| `lin_std_http/` | Lin `std.http` server (`MAX_KA` configurable) |
| `lin_ss_http/` | Lin `smart-socket` raw HTTP/1.1 batch decoder server (`SharedBytes` zero-copy responses) |
| `lin_net_http/` | Lin `std.net` raw TCP pipelined HTTP/1.1 server |
| `results/concurrency_go1275_vs_smarthttp.md` | Verified macOS `kqueue` `smart-http 0.2.0` vs `Go 1.27.5` concurrency-ladder report (`Lin 0.22.0-rc.1`) |
| `results/linux_epoll_go1263_vs_lin.md` | Verified Docker Linux `epoll` `Go 1.26.3` vs `smart-http 0.2.0` & `Lin std.http` report + chart (`linux_epoll_go1263_vs_lin.png`) |
| `results/http-rps-baseline-m6.csv` | Historical raw transport baseline measurements |
| `results/stage3a-v03-m6.csv` | Historical `smart-http` / `arbor` (`tram`) / `edge` v0.3 measurements |

## Verified Results (`smart-http 0.2.0`, `Lin 0.22.0-rc.1`, Apple M6)

Full report: [`results/concurrency_go1275_vs_smarthttp.md`](results/concurrency_go1275_vs_smarthttp.md).

- **Host**: Apple M6 (12 cores, 32 GiB RAM, macOS 27.3 arm64), loopback `127.0.0.1`, `ulimit -n 8192`, `somaxconn=128`
- **Build**: `lin build --opt speed` (`6.0 MiB` `lin_smart_http`, `5.1 MiB` `lin_std_http`) vs `go build` (`7.9 MiB` `go_std_http`), `clang -O3 -pthread`
- **Sampling**: `warmup=2s + timed=5s`, `-t 1` for `c=1`, `-t 4` for `c>=16`; peak RSS sampled every `200 ms` via `ps`.

### 1. Primary Concurrency Ladder (`p=1` HTTP/1.1 Keep-Alive, `GET /ping`, `0 err / 0 reconn`)

| Concurrency | Go 1.27.5 RPS | `smart-http 0.2.0` Default RPS | `smart-http 0.2.0` 256MB (`LIN_MEMLIMIT=256MiB`) RPS | `smart-http` Best / Go | p99 (Go vs `smart-http` Best) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 41,841.9 (RSS 17.5 MiB) | **54,079.7** (RSS 4.8 MiB) | 36,618.7 (RSS 4.6 MiB) | **1.29×** | 59 µs vs **39 µs** |
| 16 | 151,853.6 (RSS 20.6 MiB) | **182,765.8** (RSS 6.4 MiB) | 177,573.2 (RSS 6.7 MiB) | **1.20×** | 240 µs vs **157 µs** (256MB 166 µs) |
| 128 | 153,320.6 (RSS 23.7 MiB) | 164,952.4 (RSS 11.7 MiB) | **190,592.4** (RSS 11.4 MiB) | **1.24×** | 1,590 µs vs **913 µs** (default 1,017 µs) |
| 512 | 179,523.0 (RSS 34.0 MiB) | **193,339.5** (RSS 27.2 MiB) | 189,494.9 (RSS 27.4 MiB) | **1.08×** | 4,018 µs vs **3,223 µs** (256MB 3,494 µs) |
| 1024 | 176,804.2 (RSS 49.1 MiB) | **187,688.6** (RSS 48.4 MiB) | 178,342.3 (RSS 48.2 MiB) | **1.06×** | 7,442 µs vs **6,367 µs** (256MB 7,965 µs) |

### 2. Pipelined Peak (`t=4, c=64, p=16`) & `std.http` Reference (`0 err / 0 reconn`)

| Server | Profile | RPS | p50 | p99 | Peak RSS | Ratio vs Go |
|---|---|---:|---:|---:|---:|---:|
| `smart-http 0.2.0` (default) | `c=64, p=16` | **2,457,873.6** | **392 µs** | **1,023 µs** | **9.1 MiB** | **6.07×** |
| `smart-http 0.2.0` (`256MiB`) | `c=64, p=16` | **2,408,520.1** | 395 µs | 1,090 µs | 9.2 MiB | **5.95×** |
| `lin std.http` (`MAX_KA=1e9`) | `c=64, p=16` | 1,268,387.4 | 654 µs | 2,000 µs | 19.9 MiB | 3.13× |
| `Go 1.27.5 net/http` | `c=64, p=16` | 405,114.6 | 2,483 µs | 3,245 µs | 21.3 MiB | 1.00× |
| `lin std.http` (`MAX_KA=1e9`) | `c=64, p=1` | 180,854.7 | 331 µs | 889 µs | 16.0 MiB | — |

---

## 简体中文

可移植、可复现的 HTTP/1.1 回环基准测试套件，使用多线程 C `kqueue` 压测器（`bench_http.c`，内置 `-w` 分批建连预热与计时重置，在 macOS `somaxconn=128` 下也能稳定跑满 `c=1024` 零错误零重连）横向对比 `smart-http`、Go `1.27.5 net/http` 与 `lin std.http`。

### 一键复现

```bash
# 运行完整并发阶梯（c = 1, 16, 128, 512, 1024, p=1 + c=64 p=16 管线峰值）
./benchmarks/run_concurrency_bench.sh

# 运行全传输层基线（C / Go / std.net / std.http / smart-socket / smart-http）
./benchmarks/run_bench.sh
```

### 核心结论摘要（`smart-http 0.2.0`，`Lin 0.22.0-rc.1`，Apple M6）

- **`p=1` 全并发阶梯四项全胜 Go `1.27.5`（吞吐 / p50 / p99 / RSS）**：在 `c = 1 / 16 / 128 / 512 / 1024` 五档并发下，吞吐全部领先（**1.06× ~ 1.29× Go**），`p50` 与 `p99` 全档更低（`c=512` p99 `3,223 µs` vs Go `4,018 µs`；`c=1024` p99 `6,367 µs` vs Go `7,442 µs`），峰值 RSS 在**全部五档**均低于 Go（`c=1` `4.8 MiB` vs `17.5 MiB`，`c=1024` `48.2–48.4 MiB` vs Go `49.1 MiB`），20 组测试全档 **0 错误 / 0 重连**。
- **`p=16` 管线化峰值**：**2,457,873.6 RPS**（**6.07× Go**，峰值 RSS 仅 **9.1 MiB** vs Go `21.3 MiB`）。
- **二进制体积**：`0.2.0` 默认 `default = []` 纯明文构建仅 **`6.0 MiB`**，比 Go `net/http`（`7.9 MiB`）小 24%。

详细数据与 `0.1.3 -> 0.2.0` 优化对比见 [`results/concurrency_go1275_vs_smarthttp.md`](results/concurrency_go1275_vs_smarthttp.md)。
