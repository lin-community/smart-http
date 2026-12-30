#!/usr/bin/env bash
set -euo pipefail

# Reproducible Linux epoll benchmark runner via Docker (OrbStack / Docker Desktop / Linux).
# Compares Go 1.26.3 net/http vs Lin 0.22.0-rc.1 (smart-http 0.2.0 default, 256MB, std.http)
# across c = 1, 16, 128, 512, 1024 (p=1 Keep-Alive) + c=64 p=16 pipelined peak.

BENCH_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$BENCH_DIR/.." && pwd)"
OUT_DIR="${BENCH_OUT_DIR:-$BENCH_DIR/.bench-out}"
OUT_CSV="${OUT_CSV:-$OUT_DIR/linux_epoll_raw.csv}"
IMAGE_TAG="${IMAGE_TAG:-smart-http-linux-bench:0.22.0-rc.1}"

WARMUP_S="${WARMUP_S:-2}"
DURATION_S="${DURATION_S:-5}"
CONCURRENCIES="${CONCURRENCIES:-1 16 128 512 1024}"
MEMLIMIT_VAL="${MEMLIMIT_VAL:-256MiB}"

mkdir -p "$OUT_DIR"

echo "[DOCKER] Building $IMAGE_TAG from benchmarks/Dockerfile.linux-bench ..."
docker build -f "$BENCH_DIR/Dockerfile.linux-bench" -t "$IMAGE_TAG" "$BENCH_DIR"

echo "[DOCKER] Running Linux epoll benchmark suite inside container (--ulimit nofile=65536:65536) ..."
docker run --rm \
  --ulimit nofile=65536:65536 \
  -v "$REPO_ROOT:/src:ro" \
  -v "$OUT_DIR:/out" \
  -e WARMUP_S="$WARMUP_S" \
  -e DURATION_S="$DURATION_S" \
  -e CONCURRENCIES="$CONCURRENCIES" \
  -e MEMLIMIT_VAL="$MEMLIMIT_VAL" \
  "$IMAGE_TAG" \
  bash -euo pipefail -c '
    rm -rf /work/repo /work/bin /work/logs
    mkdir -p /work/repo /work/bin /work/logs
    # Copy repository sources without host .lin or .bench-out artifacts
    tar -C /src --exclude=.git --exclude=.lin --exclude=benchmarks/.bench-out -cf - . | tar -C /work/repo -xf -

    OUT_CSV="/out/linux_epoll_raw.csv"
    BENCH_BIN="/work/bin/bench_http"
    LOG_DIR="/work/logs"
    BENCH_DIR="/work/repo/benchmarks"

    echo "[ENV] kernel=$(uname -srm) ncpu=$(nproc) mem_gib=$(awk "/MemTotal/{printf \"%.1f\", \$2/1048576}" /proc/meminfo)"
    echo "[ENV] somaxconn=$(cat /proc/sys/net/core/somaxconn 2>/dev/null || echo unknown) ulimit_n=$(ulimit -n)"
    echo "[ENV] go=$(go version)"
    echo "[ENV] lin=$(lin --version)"

    echo "[BUILD] bench_http (C epoll load generator)"
    gcc -O3 -Wall -Wextra -pthread -o "$BENCH_BIN" "$BENCH_DIR/bench_http.c"

    echo "[BUILD] go_std_http"
    (cd "$BENCH_DIR/go_http" && go build -o /work/bin/bin_go_std go_std_http.go)

    echo "[BUILD] lin_smart_http (--opt speed)"
    (cd "$BENCH_DIR/lin_smart_http" && lin fetch . && lin build --opt speed -o /work/bin/bin_lin_smart_http .)

    echo "[BUILD] lin_std_http (--opt speed)"
    (cd "$BENCH_DIR/lin_std_http" && lin build --opt speed -o /work/bin/bin_lin_std_http .)

    echo "[SIZES]"
    ls -lh "$BENCH_BIN" /work/bin/bin_go_std /work/bin/bin_lin_smart_http /work/bin/bin_lin_std_http
    stat -c "%n %s" "$BENCH_BIN" /work/bin/bin_go_std /work/bin/bin_lin_smart_http /work/bin/bin_lin_std_http

    ACTIVE_PID=""
    RSS_PID=""
    cleanup() {
      if [ -n "$RSS_PID" ]; then kill "$RSS_PID" 2>/dev/null || true; wait "$RSS_PID" 2>/dev/null || true; RSS_PID=""; fi
      if [ -n "$ACTIVE_PID" ]; then kill "$ACTIVE_PID" 2>/dev/null || true; wait "$ACTIVE_PID" 2>/dev/null || true; ACTIVE_PID=""; fi
    }
    trap cleanup EXIT INT TERM

    wait_port_open() {
      local port="$1"
      for _ in $(seq 1 100); do
        if nc -z 127.0.0.1 "$port" 2>/dev/null; then return 0; fi
        sleep 0.05
      done
      echo "ERROR: port $port failed to open" >&2
      return 1
    }

    wait_port_closed() {
      local port="$1"
      for _ in $(seq 1 100); do
        if ! nc -z 127.0.0.1 "$port" 2>/dev/null; then return 0; fi
        sleep 0.05
      done
      return 0
    }

    threads_for_c() {
      if [ "$1" -le 1 ]; then echo 1; else echo 4; fi
    }

    read_vmhwm_kb() {
      local pid="$1"
      local hwm=""
      if [ -r "/proc/${pid}/status" ]; then
        hwm="$(awk "/^VmHWM:/ {print \$2}" "/proc/${pid}/status" 2>/dev/null || true)"
      fi
      if [[ "$hwm" =~ ^[0-9]+$ ]] && [ "$hwm" -gt 0 ]; then
        echo "$hwm"
        return 0
      fi
      ps -o rss= -p "$pid" 2>/dev/null | tr -d " " || echo 0
    }

    run_one() {
      local label="$1" port="$2" t="$3" c="$4" p="$5" warmup="$6" dur="$7"
      shift 7
      if [ "$1" = "--" ]; then shift; fi

      local logf="$LOG_DIR/${label}_c${c}_p${p}.log"
      local outf="$LOG_DIR/${label}_c${c}_p${p}.out"
      local rssf="$LOG_DIR/${label}_c${c}_p${p}.rss"
      rm -f "$rssf" "$outf"

      local load1
      load1="$(awk "{print \$1}" /proc/loadavg)"

      "$@" >"$logf" 2>&1 &
      ACTIVE_PID=$!
      if ! wait_port_open "$port"; then
        cat "$logf" >&2 || true
        cleanup
        return 1
      fi
      sleep 0.15

      (
        local max_kb=0
        while kill -0 "$ACTIVE_PID" 2>/dev/null; do
          local cur
          cur="$(read_vmhwm_kb "$ACTIVE_PID")"
          if [[ "$cur" =~ ^[0-9]+$ ]] && [ "$cur" -gt "$max_kb" ]; then
            max_kb="$cur"
          fi
          sleep 0.2
        done
        echo "$max_kb" > "$rssf"
      ) &
      RSS_PID=$!

      "$BENCH_BIN" -host 127.0.0.1 -port "$port" -path /ping -t "$t" -c "$c" -w "$warmup" -d "$dur" -p "$p" >"$outf" 2>&1
      local line
      line="$(cat "$outf")"

      local final_kb
      final_kb="$(read_vmhwm_kb "$ACTIVE_PID")"
      cleanup
      wait_port_closed "$port"

      local peak_kb=0
      if [ -f "$rssf" ]; then peak_kb="$(tr -d " " < "$rssf")"; fi
      if [[ "$final_kb" =~ ^[0-9]+$ ]] && [ "$final_kb" -gt "${peak_kb:-0}" ]; then
        peak_kb="$final_kb"
      fi
      local peak_mib
      peak_mib="$(awk -v k="$peak_kb" "BEGIN { printf \"%.1f\", k / 1024.0 }")"

      local wall_s ok err err_io err_st reconn rps mib_s p50 p95 p99
      wall_s="$(echo "$line" | sed -n "s/.*wall_s=\([^ ]*\).*/\1/p")"
      ok="$(echo "$line" | sed -n "s/.*ok=\([^ ]*\).*/\1/p")"
      err="$(echo "$line" | sed -n "s/.*err=\([^ ]*\).*/\1/p")"
      err_io="$(echo "$line" | sed -n "s/.*err_io=\([^ ]*\).*/\1/p")"
      err_st="$(echo "$line" | sed -n "s/.*err_status=\([^ ]*\).*/\1/p")"
      reconn="$(echo "$line" | sed -n "s/.*reconnects=\([^ ]*\).*/\1/p")"
      rps="$(echo "$line" | sed -n "s/.*rps=\([^ ]*\).*/\1/p")"
      mib_s="$(echo "$line" | sed -n "s/.*mib_s=\([^ ]*\).*/\1/p")"
      p50="$(echo "$line" | sed -n "s/.*p50_us=\([^ ]*\).*/\1/p")"
      p95="$(echo "$line" | sed -n "s/.*p95_us=\([^ ]*\).*/\1/p")"
      p99="$(echo "$line" | sed -n "s/.*p99_us=\([^ ]*\).*/\1/p")"

      printf "  %-24s t=%d c=%4d p=%2d | rps=%10s p50=%5sus p99=%6sus peak_rss=%6sMiB err=%s reconn=%s load1=%s\n" \
        "$label" "$t" "$c" "$p" "$rps" "$p50" "$p99" "$peak_mib" "$err" "$reconn" "$load1"

      echo "$label,$t,$c,$p,$warmup,$dur,$wall_s,$ok,$err,$err_io,$err_st,$reconn,$rps,$mib_s,$p50,$p95,$p99,$peak_kb,$peak_mib,$load1" >> "$OUT_CSV"
      sleep 0.25
    }

    echo "server,t,c,p,warmup_s,duration_s,wall_s,ok,err,err_io,err_status,reconnects,rps,mib_s,p50_us,p95_us,p99_us,peak_rss_kb,peak_rss_mib,load1" > "$OUT_CSV"

    echo ""
    echo "=== Primary Concurrency Ladder (Linux epoll, p=1 Keep-Alive, warmup=${WARMUP_S}s, timed=${DURATION_S}s) ==="
    for c in $CONCURRENCIES; do
      t="$(threads_for_c "$c")"
      echo "--- c=$c (t=$t, p=1) ---"
      run_one "go_std_http" 18085 "$t" "$c" 1 "$WARMUP_S" "$DURATION_S" -- env PORT=18085 /work/bin/bin_go_std
      run_one "smart_http_default" 18087 "$t" "$c" 1 "$WARMUP_S" "$DURATION_S" -- env PORT=18087 /work/bin/bin_lin_smart_http
      run_one "smart_http_256m" 18088 "$t" "$c" 1 "$WARMUP_S" "$DURATION_S" -- env PORT=18088 LIN_MEMLIMIT="$MEMLIMIT_VAL" /work/bin/bin_lin_smart_http
      run_one "lin_std_http_ka1b" 18081 "$t" "$c" 1 "$WARMUP_S" "$DURATION_S" -- env PORT=18081 MAX_KA=1000000000 /work/bin/bin_lin_std_http
    done

    echo ""
    echo "=== Secondary Pipelined Peak Comparison (Linux epoll, t=4, c=64, p=16, warmup=${WARMUP_S}s, timed=${DURATION_S}s) ==="
    run_one "go_std_http" 18085 4 64 16 "$WARMUP_S" "$DURATION_S" -- env PORT=18085 /work/bin/bin_go_std
    run_one "smart_http_default" 18087 4 64 16 "$WARMUP_S" "$DURATION_S" -- env PORT=18087 /work/bin/bin_lin_smart_http
    run_one "smart_http_256m" 18088 4 64 16 "$WARMUP_S" "$DURATION_S" -- env PORT=18088 LIN_MEMLIMIT="$MEMLIMIT_VAL" /work/bin/bin_lin_smart_http
    run_one "lin_std_http_ka1b" 18081 4 64 16 "$WARMUP_S" "$DURATION_S" -- env PORT=18081 MAX_KA=1000000000 /work/bin/bin_lin_std_http

    echo ""
    echo "Raw CSV saved to: $OUT_CSV"
  '
