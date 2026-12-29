# Concurrency Benchmark: `smart-http 0.1.4` (`Lin 0.22.0-rc.1`) vs `Go 1.27.5` (`net/http`)

## Environment & Reproduction

- **Host**: Apple M6 (12 cores, 32 GiB RAM), macOS 27.3 (`26C62`, Darwin `27.3.0`)
- **Toolchains**: `lin 0.22.0-rc.1 (aarch64-macos)` (`--opt speed`), `go version go1.27.5 darwin/arm64`, `clang -O3 -pthread`
- **Limits**: `ulimit -n 8192`, `kern.ipc.somaxconn=128`
- **Binary sizes**: `bin_lin_smart_http` (`features = []`, plaintext) **6.0 MiB** | `bin_go_std` **7.9 MiB** | `bin_lin_std_http` **5.1 MiB** | `bench_http` 35 KiB
- **Command**: `./benchmarks/run_concurrency_bench.sh` (`warmup=2s`, `timed=5s`, `-t 1` for `c=1`, `-t 4` for `c>=16`, paced-connect warmup `-w 2` -> `0 errors / 0 reconnects` across all 20 cells)

## 1. Primary Concurrency Ladder (`p=1` HTTP/1.1 Keep-Alive, `GET /ping`)

| Concurrency | Go 1.27.5 RPS | `smart-http 0.1.4` Default RPS | `smart-http 0.1.4` 256MB (`LIN_MEMLIMIT=256MiB`) RPS | `smart-http` Best / Go | p99 (Go vs `smart-http` Best) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 49,471.8 (RSS 17.6 MiB) | 53,288.9 (RSS 4.5 MiB) | **55,322.3** (RSS 4.7 MiB) | **1.12×** | 35 µs vs **34 µs** (default 41 µs) |
| 16 | 164,227.5 (RSS 20.3 MiB) | 172,653.6 (RSS 6.4 MiB) | **180,554.4** (RSS 6.2 MiB) | **1.10×** | 205 µs vs **165 µs** (default 179 µs) |
| 128 | 172,958.5 (RSS 22.6 MiB) | **192,046.0** (RSS 11.5 MiB) | 182,598.0 (RSS 11.4 MiB) | **1.11×** | 1,430 µs vs **858 µs** (256MB 996 µs) |
| 512 | 174,086.3 (RSS 34.8 MiB) | **182,771.7** (RSS 27.6 MiB) | 176,447.0 (RSS 27.5 MiB) | **1.05×** | 4,164 µs vs **3,828 µs** (256MB 4,094 µs) |
| 1024 | 163,825.8 (RSS 49.2 MiB) | 174,697.6 (RSS 50.1 MiB) | **178,259.2** (RSS 49.7 MiB) | **1.09×** | 8,608 µs vs **7,162 µs** (default 7,864 µs) |

All 15 primary cells + 5 secondary cells completed with **0 errors and 0 reconnects**.

## 2. Secondary Pipelined Peak (`t=4, c=64, p=16`) & `std.http` Reference

| Server | Profile | RPS | p50 | p99 | Peak RSS | Err / Reconn |
|---|---|---:|---:|---:|---:|---:|
| `smart-http 0.1.4` default | `t=4, c=64, p=16` | **2,276,556.1** | **412 µs** | 1,297 µs | 9.1 MiB | 0 / 0 |
| `smart-http 0.1.4` `LIN_MEMLIMIT=256MiB` | `t=4, c=64, p=16` | **2,195,898.0** | 427 µs | **1,276 µs** | **9.0 MiB** | 0 / 0 |
| `lin std.http` (`MAX_KA=1e9`) | `t=4, c=64, p=16` | 1,256,329.3 | 653 µs | 2,126 µs | 21.4 MiB | 0 / 0 |
| `Go 1.27.5 net/http` | `t=4, c=64, p=16` | 396,336.8 | 2,525 µs | 3,542 µs | 22.1 MiB | 0 / 0 |
| `lin std.http` (`MAX_KA=1e9`) | `t=4, c=64, p=1` | 181,443.3 | 334 µs | 888 µs | 16.1 MiB | 0 / 0 |

## 3. `0.1.3` → `0.1.4` Optimization Delta

| Metric | `smart-http 0.1.3` | `smart-http 0.1.4` | Delta |
|---|---:|---:|---:|
| `c=1, p=1` Best RPS | 38,664.7 (0.85× Go) | **55,322.3 (1.12× Go)** | **+43.1%** |
| `c=16, p=1` Best RPS | 134,507.5 (0.95× Go) | **180,554.4 (1.10× Go)** | **+34.2%** |
| `c=128, p=1` Best RPS / p99 | 162,813.0 / 1,693 µs | **192,046.0 / 858 µs** | **+18.0% RPS / -49.3% p99** |
| `c=512, p=1` Best RPS / p99 | 134,638.0 / 8,521 µs | **182,771.7 / 3,828 µs** | **+35.8% RPS / -55.1% p99** |
| `c=1024, p=1` Best RPS / p99 | 148,133.2 / 18,650 µs | **178,259.2 / 7,162 µs** | **+20.3% RPS / -61.6% p99** |
| `c=1024, p=1` Peak RSS | 112.5 MiB | **49.7 MiB** | **-55.8% RSS** |
| `c=64, p=16` Peak RPS / RSS | 1,428,245.7 / 20.9 MiB | **2,276,556.1 / 9.1 MiB** | **+59.4% RPS / -56.5% RSS** |
| `BenchParseRequestHead` | 2.7 µs / 9 allocs | **1.1 µs / 0 allocs** | **2.45× faster, 0 B/op** |
| `BenchPipelined16CoalescedBatch` | 33.0 µs / 26 allocs | **23.7 µs / 0 allocs** | **1.39× faster, 0 B/op** |
| Plaintext benchmark binary | 9.6 MiB | **6.0 MiB** | **-37.5% size** |

### Root Causes Fixed in `0.1.4`
1. **Single-fiber `smart-socket 0.2.5` `directWrite = true` + `WithSessionFactory`**: removed per-connection writer coroutines, channel hops, global `conns` map mutex, and per-request `outBuf` reallocation; pre-allocated `encodeFastWriter` once per connection to eliminate per-request closure allocation.
2. **Compact per-connection memory footprint**: lazy zero-initial-alloc `RequestCtx` lists/buffers, compact `readBufferBytes = 4_096` and `writeQueueCap = 16`, and `outBufInitCap = 512` / `outBufMaxRetain = 16_384`.
3. **Zero-alloc SIMD RFC 9112 parser & fast response encoder**: `core.simd.U8x16` CRLF/NUL scanning, single-pass pinned header validation, span-backed lazy header/query/cookie/target materialization (`PathBytes` -> `RadixRouter.LookupBytes`), pre-encoded `200 OK` fast header prefix, and `.None` framing fast bypass — achieving `0 B/op`, `0 allocs/op` end-to-end while keeping all 4 security gates intact.
4. **Opt-out TLS/TLCP in plaintext benchmark**: `benchmarks/lin_smart_http/lin.toml` uses `features = []` so plaintext builds omit optional TLS/TLCP/GM/PQC crates.
