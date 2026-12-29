# HTTP RPS Benchmark Suite

English | [简体中文](#简体中文)

Portable, reproducible HTTP/1.1 loopback benchmark suite comparing `smart-http`, `smart-socket`, `std.net`, `std.http`, Go (`net/http` and raw `net`), and a raw C `kqueue` baseline using a multi-threaded C `kqueue` load generator (`bench_http.c` with `-w` paced-connect warmup for zero-error `c=1024` runs even under macOS `somaxconn=128`).

## Quick Reproduction

```bash
# 1. Concurrency ladder (c = 1, 16, 128, 512, 1024, p=1 Keep-Alive + c=64 p=16 peak)
#    Go 1.27.5 net/http vs smart-http 0.1.4 (default & LIN_MEMLIMIT=256MiB)
./benchmarks/run_concurrency_bench.sh

# 2. Legacy transport/framework matrix (1s warmup + 3x2s per profile)
./benchmarks/run_bench.sh
./benchmarks/run_bench.sh full

# Custom Lin compiler binary or shorter trials
LIN_BIN=/path/to/lin WARMUP_S=1 DURATION_S=2 ./benchmarks/run_concurrency_bench.sh
```

Notes:
- All compiled binaries, logs, and raw CSV outputs go into `benchmarks/.bench-out/` (gitignored).
- All spawned server PIDs and RSS samplers are cleaned up automatically on `EXIT`/`INT`/`TERM`.
- `bench_http.c` and `c_http_server.c` use `kqueue` (macOS / BSD). `bench_http.c` supports `-w <warmup_s>` paced connection waves (`16` sockets/wave per thread) and resets all counters/histograms after warmup so `c=1024` stays at `0 errors / 0 reconnects`.
- `lin_smart_http/lin.toml` points directly to this checkout (`path = "../..", features = []`) so the plaintext HTTP/1.1 benchmark compiles without optional `tls`/`tlcp` crypto crates (`6.0 MiB` vs Go `7.9 MiB`).

## Layout

| Path | Description |
|---|---|
| `bench_http.c` | Multi-threaded C `kqueue` HTTP/1.1 load generator with paced-connect warmup (`-w`) and microsecond latency histogram (`-p 1..64`) |
| `run_concurrency_bench.sh` | Reproducible `c = 1 / 16 / 128 / 512 / 1024` (`p=1`) + `c=64 p=16` concurrency ladder runner |
| `run_bench.sh` | Full transport/stack comparison runner (C / Go / `std.net` / `std.http` / `smart-socket` / `smart-http`) |
| `c_http_server.c` | Raw C `kqueue` HTTP/1.1 keep-alive baseline server |
| `go_http/go_std_http.go` | Go standard library `net/http` baseline server |
| `go_http/go_raw_http.go` | Go raw TCP (`net`) pipelined HTTP/1.1 baseline server |
| `lin_smart_http/` | Lin `smart-http` `SmartHttpServer` + `RadixRouter` server (`/ping`, `features = []`) |
| `lin_std_http/` | Lin `std.http` server (`MAX_KA` configurable) |
| `lin_ss_http/` | Lin `smart-socket` raw HTTP/1.1 batch decoder server (`SharedBytes` zero-copy responses) |
| `lin_net_http/` | Lin `std.net` raw TCP pipelined HTTP/1.1 server |
| `results/concurrency_go1275_vs_smarthttp.md` | Verified `smart-http 0.1.4` vs `Go 1.27.5` concurrency-ladder report (`Lin 0.22.0-rc.1`) |
| `results/http-rps-baseline-m6.csv` | Historical raw transport baseline measurements |
| `results/stage3a-v03-m6.csv` | Historical `smart-http` / `arbor` (`tram`) / `edge` v0.3 measurements |

## Verified Results (`smart-http 0.1.4`, `Lin 0.22.0-rc.1`, Apple M6)

Full report: [`results/concurrency_go1275_vs_smarthttp.md`](results/concurrency_go1275_vs_smarthttp.md).

- **Host**: Apple M6 (12 cores, 32 GiB RAM, macOS 27.3 arm64), loopback `127.0.0.1`, `ulimit -n 8192`, `somaxconn=128`
- **Build**: `lin build --opt speed` (`6.0 MiB` plaintext `lin_smart_http`, `5.1 MiB` `lin_std_http`) vs `go build` (`7.9 MiB` `go_std_http`), `clang -O3 -pthread`
- **Sampling**: `warmup=2s + timed=5s`, `-t 1` for `c=1`, `-t 4` for `c>=16`; peak RSS sampled every `200 ms` via `ps`.

### 1. Primary Concurrency Ladder (`p=1` HTTP/1.1 Keep-Alive, `GET /ping`, `0 err / 0 reconn`)

| Concurrency | Go 1.27.5 RPS | `smart-http 0.1.4` Default RPS | `smart-http 0.1.4` 256MB (`LIN_MEMLIMIT=256MiB`) RPS | `smart-http` Best / Go | p99 (Go vs `smart-http` Best) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 49,471.8 (RSS 17.6 MiB) | 53,288.9 (RSS 4.5 MiB) | **55,322.3** (RSS 4.7 MiB) | **1.12×** | 35 µs vs **34 µs** (default 41 µs) |
| 16 | 164,227.5 (RSS 20.3 MiB) | 172,653.6 (RSS 6.4 MiB) | **180,554.4** (RSS 6.2 MiB) | **1.10×** | 205 µs vs **165 µs** (default 179 µs) |
| 128 | 172,958.5 (RSS 22.6 MiB) | **192,046.0** (RSS 11.5 MiB) | 182,598.0 (RSS 11.4 MiB) | **1.11×** | 1,430 µs vs **858 µs** (256MB 996 µs) |
| 512 | 174,086.3 (RSS 34.8 MiB) | **182,771.7** (RSS 27.6 MiB) | 176,447.0 (RSS 27.5 MiB) | **1.05×** | 4,164 µs vs **3,828 µs** (256MB 4,094 µs) |
| 1024 | 163,825.8 (RSS 49.2 MiB) | 174,697.6 (RSS 50.1 MiB) | **178,259.2** (RSS 49.7 MiB) | **1.09×** | 8,608 µs vs **7,162 µs** (default 7,864 µs) |

### 2. Pipelined Peak (`t=4, c=64, p=16`) & `std.http` Reference (`0 err / 0 reconn`)

| Server | Profile | RPS | p50 | p99 | Peak RSS | Ratio vs Go |
|---|---|---:|---:|---:|---:|---:|
| `smart-http 0.1.4` (default) | `c=64, p=16` | **2,276,556.1** | **412 µs** | 1,297 µs | 9.1 MiB | **5.74×** |
| `smart-http 0.1.4` (`256MiB`) | `c=64, p=16` | **2,195,898.0** | 427 µs | **1,276 µs** | **9.0 MiB** | **5.54×** |
| `lin std.http` (`MAX_KA=1e9`) | `c=64, p=16` | 1,256,329.3 | 653 µs | 2,126 µs | 21.4 MiB | 3.17× |
| `Go 1.27.5 net/http` | `c=64, p=16` | 396,336.8 | 2,525 µs | 3,542 µs | 22.1 MiB | 1.00× |
| `lin std.http` (`MAX_KA=1e9`) | `c=64, p=1` | 181,443.3 | 334 µs | 888 µs | 16.1 MiB | — |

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

### 核心结论摘要（`smart-http 0.1.4`，`Lin 0.22.0-rc.1`，Apple M6）

- **`p=1` 全并发阶梯完胜 Go `1.27.5`**：在 `c = 1 / 16 / 128 / 512 / 1024` 五档并发下，吞吐全部领先（**1.05× ~ 1.12× Go**），`p50` 与 `p99` 尾延迟全档更低（`c=128` p99 `858 µs` vs Go `1,430 µs`；`c=1024` p99 `7,162 µs` vs Go `8,608 µs`），`c=1..512` 内存占用仅为 Go 的 **26% ~ 79%**，`c=1024` 峰值 RSS 从 `0.1.3` 的 `112.5 MiB` 压降至 **`49.7 MiB`**（与 Go `49.2 MiB` 持平），20 组测试全档 **0 错误 / 0 重连**。
- **`p=16` 管线化峰值**：**2,276,556.1 RPS**（**5.74× Go**，峰值 RSS 仅 **9.1 MiB** vs Go `22.1 MiB`）。
- **二进制体积**：纯明文构建（`features = []`）仅 **`6.0 MiB`**，比 Go `net/http`（`7.9 MiB`）小 24%。

详细数据与 `0.1.3 -> 0.1.4` 优化对比见 [`results/concurrency_go1275_vs_smarthttp.md`](results/concurrency_go1275_vs_smarthttp.md)。
