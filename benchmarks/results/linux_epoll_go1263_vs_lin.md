# Linux `epoll` HTTP/1.1 Benchmark: `Go 1.26.3` (`net/http`) vs `Lin 0.22.0-rc.1` (`smart-http 0.2.0` & `std.http`)

![Linux epoll HTTP/1.1 Concurrency Benchmark](linux_epoll_go1263_vs_lin.png)

## Environment & Reproduction

- **Container / Kernel**: OrbStack ARM64 Linux (`Linux 7.2.12-orbstack-00394-gbecdd6130068 aarch64`, 12 vCPU, `15.7 GiB` RAM, Debian Bookworm via `golang:1.26.3-bookworm`)
- **Toolchains**: `lin 0.22.0-rc.1 (aarch64-linux)` (`--opt speed`), `go version go1.26.3 linux/arm64`, `gcc -O3 -Wall -Wextra -pthread`
- **Limits**: `--ulimit nofile=65536:65536`, `net.core.somaxconn=4096`
- **Binary sizes (Linux ARM64 ELF)**:
  - `bin_lin_smart_http` (`smart-http 0.2.0`, `default = []` plaintext): **`2.4 MiB`** (`2,477,520 B`, **3.15× smaller than Go**)
  - `bin_lin_std_http` (`Lin std.http`): **`1.9 MiB`** (`1,911,592 B`, **4.08× smaller than Go**)
  - `bin_go_std` (`Go 1.26.3 net/http`): **`7.5 MiB`** (`7,803,430 B`)
  - `bench_http` (C `epoll` load generator): `71 KiB` (`72,584 B`)
- **Command**: `./benchmarks/run_linux_docker_bench.sh` (`WARMUP_S=2`, `DURATION_S=5`, `-t 1` for `c=1`, `-t 4` for `c>=16`, paced-connect warmup `-w 2`, kernel peak RSS via `/proc/$pid/status` `VmHWM`)
- **Error / Reconnect Count**: **`0` errors and `0` reconnects** across all **24/24** measured cells (`20` primary `p=1` cells + `4` secondary `p=16` cells).

## 1. Primary Concurrency Ladder (`p=1` HTTP/1.1 Keep-Alive, `GET /ping`)

| Concurrency | Go `1.26.3` RPS | `smart-http 0.2.0` Default (`epoll`) RPS | `smart-http 0.2.0` 256MB (`LIN_MEMLIMIT=256MiB`, `epoll`) RPS | `Lin std.http` (`epoll`, `MAX_KA=1e9`) RPS | Lin Best / Go | p99 (Go vs Lin Best) |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | **128,113.6** (RSS 15.1 MiB) | 116,133.4 (RSS 4.2 MiB) | 121,739.7 (RSS **4.1 MiB**) | 123,147.2 (RSS 8.8 MiB) | 0.96× | **20 µs** vs 27 µs (`256MB`) / 29 µs (`std.http`) |
| 16 | 126,779.8 (RSS 15.9 MiB) | **522,832.0** (RSS **5.5 MiB**) | 424,961.2 (RSS 5.6 MiB) | 429,548.4 (RSS 15.4 MiB) | **4.12×** | 3,324 µs vs **138 µs** (`default`) |
| 128 | 130,237.2 (RSS 18.9 MiB) | 584,830.5 (RSS **10.7 MiB**) | **600,482.1** (RSS **10.7 MiB**) | 478,899.2 (RSS 20.5 MiB) | **4.61×** | 8,990 µs vs **782 µs** (`default`) / 802 µs (`256MB`) |
| 512 | 410,712.3 (RSS 36.0 MiB) | 577,465.3 (RSS 27.9 MiB) | **634,460.8** (RSS **27.8 MiB**) | 317,820.7 (RSS 34.6 MiB) | **1.54×** | 10,040 µs vs **2,493 µs** (`256MB`) |
| 1024 | 492,521.1 (RSS 56.1 MiB) | **621,567.9** (RSS 50.7 MiB) | 581,208.0 (RSS **50.4 MiB**) | 327,303.8 (RSS 60.4 MiB) | **1.26×** | 17,240 µs vs **4,548 µs** (`default`) |

### Peak Kernel RSS (`VmHWM`) at `c=1024` (`p=1`)

- **`smart-http 0.2.0` (`LIN_MEMLIMIT=256MiB`)**: **`50.4 MiB`** (`51,640 KiB`) — **10.2% lower than Go `1.26.3`**
- **`smart-http 0.2.0` (default)**: **`50.7 MiB`** (`51,960 KiB`) — **9.6% lower than Go `1.26.3`**
- **`Go 1.26.3 net/http`**: `56.1 MiB` (`57,412 KiB`)
- **`Lin std.http` (`MAX_KA=1e9`)**: `60.4 MiB` (`61,808 KiB`)

## 2. Secondary Pipelined Peak (`t=4, c=64, p=16`, `GET /ping`)

| Server | Profile | RPS | p50 | p95 | p99 | Peak RSS (`VmHWM`) | Err / Reconn |
|---|---|---:|---:|---:|---:|---:|---:|
| **`smart-http 0.2.0` default (`epoll`)** | `t=4, c=64, p=16` | **3,283,235.8** | **257 µs** | **816 µs** | **1,259 µs** | **8.3 MiB** | 0 / 0 |
| **`smart-http 0.2.0` 256MB (`epoll`)** | `t=4, c=64, p=16` | **3,266,644.1** | 277 µs | **806 µs** | 1,304 µs | **8.3 MiB** | 0 / 0 |
| **`Lin std.http` (`MAX_KA=1e9`, `epoll`)** | `t=4, c=64, p=16` | **1,446,793.8** | 484 µs | 2,247 µs | 3,631 µs | 58.9 MiB | 0 / 0 |
| `Go 1.26.3 net/http` | `t=4, c=64, p=16` | 129,879.0 | 4,715 µs | 27,110 µs | 41,940 µs | 17.9 MiB | 0 / 0 |

## 3. Honest Engineering Notes

1. **Same Kernel I/O Primitive (`epoll`, No `io_uring`)**: `Lin 0.22.0-rc.1` uses Linux edge-triggered **`epoll`** (no `io_uring`) across both `smart-http` (`smart-socket`) and `std.http`, matching Go's `runtime.netpoll` kernel I/O model.
2. **`c=1` Latency vs Multi-Connection Scaling**: At single-connection `c=1` (`p=1`), `Go 1.26.3` slightly edges Lin (`128.1k` vs `123.1k` `std.http` / `121.7k` `smart-http 256MB`, `p99 20 µs` vs `27 µs`) while using **3.7× more RAM** (`15.1 MiB` vs `4.1 MiB`). From `c=16` through `c=1024`, `smart-http 0.2.0` leads Go `1.26.3` across **RPS (`1.26×–4.61×`), p99 latency (`3.8×–24.1×` lower), and kernel `VmHWM` peak RSS** at every concurrency level.
3. **Diagnostic Check on `Go 1.26.3` at `c=16`–`128` (12-Core Linux VM)**: Under default `GOMAXPROCS=12` in the 12-core Linux `7.2.12` container, `Go 1.26.3` exhibits elevated `p99` (`3,324 µs` at `c=16`, `8,990 µs` at `c=128`) due to `runtime.netpoll` / `M`-thread park-wake latency when few goroutines are active; re-checking with level-triggered `epoll` in `bench_http` confirmed identical results (`127.8k RPS`, `p99 3,236 µs`), and pinning `GOMAXPROCS=4` lifted Go at `c=16` to `253.6k RPS` (`p99 783 µs`) — still **2.06× slower** and **5.7× higher p99** than out-of-the-box `smart-http 0.2.0` (`522.8k RPS`, `p99 138 µs`).
4. **Raw CSV Output**: Re-running `./benchmarks/run_linux_docker_bench.sh` writes the full 24-row raw dataset to `benchmarks/.bench-out/linux_epoll_raw.csv`.
