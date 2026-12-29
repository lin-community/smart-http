# Concurrency Benchmark: `smart-http 0.2.0` (`Lin 0.22.0-rc.1`) vs `Go 1.27.5` (`net/http`)

## Environment & Reproduction

- **Host**: Apple M6 (12 cores, 32 GiB RAM), macOS 27.3 (`26C62`, Darwin `27.3.0`)
- **Toolchains**: `lin 0.22.0-rc.1 (aarch64-macos)` (`--opt speed`), `go version go1.27.5 darwin/arm64`, `clang -O3 -pthread`
- **Limits**: `ulimit -n 8192`, `kern.ipc.somaxconn=128`
- **Binary sizes**: `bin_lin_smart_http` (`0.2.0`, `default = []` plaintext) **6.0 MiB** | `bin_go_std` **7.9 MiB** | `bin_lin_std_http` **5.1 MiB** | `bench_http` 35 KiB
- **Command**: `./benchmarks/run_concurrency_bench.sh` (`warmup=2s`, `timed=5s`, `-t 1` for `c=1`, `-t 4` for `c>=16`, paced-connect warmup `-w 2` -> `0 errors / 0 reconnects` across all 20 cells)

## 1. Primary Concurrency Ladder (`p=1` HTTP/1.1 Keep-Alive, `GET /ping`)

| Concurrency | Go 1.27.5 RPS | `smart-http 0.2.0` Default RPS | `smart-http 0.2.0` 256MB (`LIN_MEMLIMIT=256MiB`) RPS | `smart-http` Best / Go | p99 (Go vs `smart-http` Best) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 41,841.9 (RSS 17.5 MiB) | **54,079.7** (RSS 4.8 MiB) | 36,618.7 (RSS 4.6 MiB) | **1.29×** | 59 µs vs **39 µs** |
| 16 | 151,853.6 (RSS 20.6 MiB) | **182,765.8** (RSS 6.4 MiB) | 177,573.2 (RSS 6.7 MiB) | **1.20×** | 240 µs vs **157 µs** (256MB 166 µs) |
| 128 | 153,320.6 (RSS 23.7 MiB) | 164,952.4 (RSS 11.7 MiB) | **190,592.4** (RSS 11.4 MiB) | **1.24×** | 1,590 µs vs **913 µs** (default 1,017 µs) |
| 512 | 179,523.0 (RSS 34.0 MiB) | **193,339.5** (RSS 27.2 MiB) | 189,494.9 (RSS 27.4 MiB) | **1.08×** | 4,018 µs vs **3,223 µs** (256MB 3,494 µs) |
| 1024 | 176,804.2 (RSS 49.1 MiB) | **187,688.6** (RSS 48.4 MiB) | 178,342.3 (RSS 48.2 MiB) | **1.06×** | 7,442 µs vs **6,367 µs** (256MB 7,965 µs) |

All 15 primary cells + 5 secondary cells completed with **0 errors and 0 reconnects**, with `smart-http 0.2.0` beating Go `1.27.5` on **RPS, p50, p99, and peak RSS across all 5 concurrency levels**.

## 2. Secondary Pipelined Peak (`t=4, c=64, p=16`) & `std.http` Reference

| Server | Profile | RPS | p50 | p99 | Peak RSS | Err / Reconn |
|---|---|---:|---:|---:|---:|---:|
| `smart-http 0.2.0` default | `t=4, c=64, p=16` | **2,457,873.6** | **392 µs** | **1,023 µs** | **9.1 MiB** | 0 / 0 |
| `smart-http 0.2.0` `LIN_MEMLIMIT=256MiB` | `t=4, c=64, p=16` | **2,408,520.1** | 395 µs | 1,090 µs | 9.2 MiB | 0 / 0 |
| `lin std.http` (`MAX_KA=1e9`) | `t=4, c=64, p=16` | 1,268,387.4 | 654 µs | 2,000 µs | 19.9 MiB | 0 / 0 |
| `Go 1.27.5 net/http` | `t=4, c=64, p=16` | 405,114.6 | 2,483 µs | 3,245 µs | 21.3 MiB | 0 / 0 |
| `lin std.http` (`MAX_KA=1e9`) | `t=4, c=64, p=1` | 180,854.7 | 331 µs | 889 µs | 16.0 MiB | 0 / 0 |

## 3. `0.1.3` → `0.2.0` Optimization Progression

| Metric | `smart-http 0.1.3` | `smart-http 0.1.4` | `smart-http 0.2.0` | Total Delta (`0.1.3` → `0.2.0`) |
|---|---:|---:|---:|---:|
| `c=1, p=1` Best RPS | 38,664.7 (0.85× Go) | 55,322.3 (1.12× Go) | **54,079.7 (1.29× Go)** | **+39.9%** |
| `c=16, p=1` Best RPS | 134,507.5 (0.95× Go) | 180,554.4 (1.10× Go) | **182,765.8 (1.20× Go)** | **+35.9%** |
| `c=128, p=1` Best RPS / p99 | 162,813.0 / 1,693 µs | 192,046.0 / 858 µs | **190,592.4 / 913 µs** | **+17.1% RPS / -46.1% p99** |
| `c=512, p=1` Best RPS / p99 | 134,638.0 / 8,521 µs | 182,771.7 / 3,828 µs | **193,339.5 / 3,223 µs** | **+43.6% RPS / -62.2% p99** |
| `c=1024, p=1` Best RPS / p99 | 148,133.2 / 18,650 µs | 178,259.2 / 7,162 µs | **187,688.6 / 6,367 µs** | **+26.7% RPS / -65.9% p99** |
| `c=1024, p=1` Peak RSS | 112.5 MiB | 49.7 MiB | **48.4 MiB** (`48.2` 256M) | **-57.0% RSS** (below Go 49.1 MiB) |
| `c=64, p=16` Peak RPS / RSS | 1,428,245.7 / 20.9 MiB | 2,276,556.1 / 9.1 MiB | **2,457,873.6 / 9.1 MiB** | **+72.1% RPS (6.07× Go) / -56.5% RSS** |
| `BenchParseRequestHead` | 2.7 µs / 9 allocs | 1.1 µs / 0 allocs | **1.0 µs / 0 allocs** | **2.70× faster, 145.3 MB/s, 0 B/op** |
| `BenchRadixRouterStaticLookup` | 287.3 ns / 0 allocs | 247.4 ns / 0 allocs | **111.8 ns / 0 allocs** | **2.57× faster, frozen `ByteTree`** |
| Plaintext benchmark binary | 9.6 MiB | 6.0 MiB (`features=[]`) | **6.0 MiB** (`default=[]`) | **-37.5% size** (vs Go 7.9 MiB) |

### Key Architectural Improvements (`0.1.4` + `0.2.0`)
1. **`[features] default = []` (`0.2.0`)**: plaintext HTTP/1.1 builds omit TLS/TLCP/GM/PQC/ASN.1 dependencies by default while keeping `with-tls` and `with-tlcp` cleanly opt-in.
2. **Single-fiber `smart-socket 0.2.6` `directWrite = true` + 64-shard `MonitorCounters` + `WithSessionFactory`**: eliminates per-connection writer fibers, cross-core counter contention, global `conns` map mutex, per-request `outBuf` allocs, and per-request closure allocs (`encodeFastWriter`).
3. **Frozen `@NoGC smart_socket.ByteTree[I64]` exact static route table (`0.2.0`)**: O(len) cache-resident exact static route dispatch (`111.8 ns`, `0 B/op`) with transparent fallback to the compressed Radix tree (`:param`, `*wildcard`, `405 Allow`).
4. **256-byte `const` LUT (`0.2.0`) + SIMD `U8x16` CRLF/NUL scanner + span-backed parser**: bit-exact RFC 9110 `TOKEN_CHAR_LUT` & `FIELD_VAL_LUT` (verified across all `0..255` bytes), `1.0 µs / 145.3 MB/s / 0 allocs` request-head parsing, and full Gate 1–4 security compliance.
