#!/bin/bash
set -euo pipefail

# Concurrency-ladder HTTP/1.1 keep-alive benchmark:
#   Go net/http vs smart-http (default) vs smart-http (LIN_MEMLIMIT=256MiB)
# Plus a compact secondary p=16 pipelined peak comparison (including std.http).

BENCH_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_DIR="${BENCH_OUT_DIR:-$BENCH_DIR/.bench-out}"
LOG_DIR="$OUT_DIR/concurrency_logs"
BENCH_BIN="$OUT_DIR/bench_http"
OUT_CSV="${OUT_CSV:-$OUT_DIR/concurrency_raw.csv}"

LIN_HOME_DEFAULT="/Users/xcmrfc/GolandProjects/lin-community/lin/.lin/bootstrap/0.22.0-rc.1"
LIN_HOME_USE="${LIN_HOME:-$LIN_HOME_DEFAULT}"
LIN_BIN_USE="${LIN_BIN:-$LIN_HOME_USE/bin/lin}"

WARMUP_S="${WARMUP_S:-2}"
DURATION_S="${DURATION_S:-5}"
CONCURRENCIES="${CONCURRENCIES:-1 16 128 512 1024}"
MEMLIMIT_VAL="${MEMLIMIT_VAL:-256MiB}"

ulimit -n 8192

mkdir -p "$OUT_DIR" "$LOG_DIR"

ACTIVE_PID=""
RSS_PID=""
cleanup() {
  if [ -n "$RSS_PID" ]; then
    kill "$RSS_PID" 2>/dev/null || true
    wait "$RSS_PID" 2>/dev/null || true
    RSS_PID=""
  fi
  if [ -n "$ACTIVE_PID" ]; then
    kill "$ACTIVE_PID" 2>/dev/null || true
    wait "$ACTIVE_PID" 2>/dev/null || true
    ACTIVE_PID=""
  fi
}
trap cleanup EXIT INT TERM

get_load1() {
  if uptime | grep -q 'load averages:'; then
    uptime | awk -F'load averages: ' '{print $2}' | awk '{print $1}'
  elif uptime | grep -q 'load average:'; then
    uptime | awk -F'load average: ' '{print $2}' | awk -F',' '{print $1}' | tr -d ' '
  else
    echo "0.00"
  fi
}

wait_port_open() {
  local port="$1"
  for _ in $(seq 1 100); do
    if nc -z 127.0.0.1 "$port" 2>/dev/null; then
      return 0
    fi
    sleep 0.05
  done
  echo "ERROR: port $port failed to open" >&2
  return 1
}

wait_port_closed() {
  local port="$1"
  for _ in $(seq 1 100); do
    if ! nc -z 127.0.0.1 "$port" 2>/dev/null; then
      return 0
    fi
    sleep 0.05
  done
  return 0
}

threads_for_c() {
  local c="$1"
  if [ "$c" -le 1 ]; then
    echo 1
  else
    echo 4
  fi
}

build_all() {
  echo "[ENV] host=$(sysctl -n machdep.cpu.brand_string) ncpu=$(sysctl -n hw.ncpu) mem_gib=$(sysctl -n hw.memsize | awk '{printf "%.0f", $1/1073741824}')"
  echo "[ENV] os=$(sw_vers -productName) $(sw_vers -productVersion) ($(sw_vers -buildVersion)) kernel=$(uname -r)"
  echo "[ENV] ulimit_n=$(ulimit -n) somaxconn=$(sysctl -n kern.ipc.somaxconn)"
  echo "[ENV] go=$(go version)"
  echo "[ENV] lin=$(LIN_HOME="$LIN_HOME_USE" "$LIN_BIN_USE" --version)"

  echo "[BUILD] bench_http (C kqueue load generator)"
  clang -O3 -Wall -Wextra -pthread -o "$BENCH_BIN" "$BENCH_DIR/bench_http.c"

  echo "[BUILD] go_std_http"
  (cd "$BENCH_DIR/go_http" && go build -o "$OUT_DIR/bin_go_std" go_std_http.go)

  echo "[BUILD] lin_smart_http (--opt speed)"
  LIN_HOME="$LIN_HOME_USE" "$LIN_BIN_USE" build --opt speed -o "$OUT_DIR/bin_lin_smart_http" "$BENCH_DIR/lin_smart_http"

  echo "[BUILD] lin_std_http (--opt speed, secondary reference)"
  LIN_HOME="$LIN_HOME_USE" "$LIN_BIN_USE" build --opt speed -o "$OUT_DIR/bin_lin_std_http" "$BENCH_DIR/lin_std_http"

  echo "[SIZES]"
  ls -lh "$BENCH_BIN" "$OUT_DIR/bin_go_std" "$OUT_DIR/bin_lin_smart_http" "$OUT_DIR/bin_lin_std_http"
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
  load1="$(get_load1)"

  "$@" >"$logf" 2>&1 &
  ACTIVE_PID=$!
  if ! wait_port_open "$port"; then
    cat "$logf" >&2 || true
    cleanup
    return 1
  fi
  sleep 0.15

  # Background RSS peak sampler (KiB from ps every 0.2s)
  (
    local max_kb=0
    while kill -0 "$ACTIVE_PID" 2>/dev/null; do
      local cur
      cur="$(ps -o rss= -p "$ACTIVE_PID" 2>/dev/null | tr -d ' ' || echo 0)"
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

  # Grab one final RSS sample before terminating server
  local final_kb
  final_kb="$(ps -o rss= -p "$ACTIVE_PID" 2>/dev/null | tr -d ' ' || echo 0)"
  cleanup
  wait_port_closed "$port"

  local peak_kb=0
  if [ -f "$rssf" ]; then
    peak_kb="$(cat "$rssf" | tr -d ' ')"
  fi
  if [[ "$final_kb" =~ ^[0-9]+$ ]] && [ "$final_kb" -gt "${peak_kb:-0}" ]; then
    peak_kb="$final_kb"
  fi
  local peak_mib
  peak_mib="$(awk -v k="$peak_kb" 'BEGIN { printf "%.1f", k / 1024.0 }')"

  local wall_s ok err err_io err_st reconn rps mib_s p50 p95 p99
  wall_s="$(echo "$line" | sed -n 's/.*wall_s=\([^ ]*\).*/\1/p')"
  ok="$(echo "$line" | sed -n 's/.*ok=\([^ ]*\).*/\1/p')"
  err="$(echo "$line" | sed -n 's/.*err=\([^ ]*\).*/\1/p')"
  err_io="$(echo "$line" | sed -n 's/.*err_io=\([^ ]*\).*/\1/p')"
  err_st="$(echo "$line" | sed -n 's/.*err_status=\([^ ]*\).*/\1/p')"
  reconn="$(echo "$line" | sed -n 's/.*reconnects=\([^ ]*\).*/\1/p')"
  rps="$(echo "$line" | sed -n 's/.*rps=\([^ ]*\).*/\1/p')"
  mib_s="$(echo "$line" | sed -n 's/.*mib_s=\([^ ]*\).*/\1/p')"
  p50="$(echo "$line" | sed -n 's/.*p50_us=\([^ ]*\).*/\1/p')"
  p95="$(echo "$line" | sed -n 's/.*p95_us=\([^ ]*\).*/\1/p')"
  p99="$(echo "$line" | sed -n 's/.*p99_us=\([^ ]*\).*/\1/p')"

  printf "  %-24s t=%d c=%4d p=%2d | rps=%9s p50=%5sus p99=%6sus peak_rss=%6sMiB err=%s reconn=%s load1=%s\n" \
    "$label" "$t" "$c" "$p" "$rps" "$p50" "$p99" "$peak_mib" "$err" "$reconn" "$load1"

  echo "$label,$t,$c,$p,$warmup,$dur,$wall_s,$ok,$err,$err_io,$err_st,$reconn,$rps,$mib_s,$p50,$p95,$p99,$peak_kb,$peak_mib,$load1" >> "$OUT_CSV"

  if [ "${err:-1}" != "0" ] || [ "${reconn:-1}" != "0" ]; then
    echo "WARN: non-zero errors or reconnects for $label c=$c p=$p (err=$err reconn=$reconn)" >&2
  fi
  sleep 0.3
}

main() {
  build_all
  echo "server,t,c,p,warmup_s,duration_s,wall_s,ok,err,err_io,err_status,reconnects,rps,mib_s,p50_us,p95_us,p99_us,peak_rss_kb,peak_rss_mib,load1" > "$OUT_CSV"

  echo ""
  echo "=== Primary Concurrency Ladder (p=1 HTTP/1.1 Keep-Alive, warmup=${WARMUP_S}s, timed=${DURATION_S}s) ==="
  for c in $CONCURRENCIES; do
    local t
    t="$(threads_for_c "$c")"
    echo "--- c=$c (t=$t, p=1) ---"
    run_one "go_std_http" 18085 "$t" "$c" 1 "$WARMUP_S" "$DURATION_S" -- env PORT=18085 "$OUT_DIR/bin_go_std"
    run_one "smart_http_default" 18087 "$t" "$c" 1 "$WARMUP_S" "$DURATION_S" -- env PORT=18087 "$OUT_DIR/bin_lin_smart_http"
    run_one "smart_http_256m" 18088 "$t" "$c" 1 "$WARMUP_S" "$DURATION_S" -- env PORT=18088 LIN_MEMLIMIT="$MEMLIMIT_VAL" "$OUT_DIR/bin_lin_smart_http"
  done

  echo ""
  echo "=== Secondary Pipelined Peak Comparison (t=4, c=64, p=16, warmup=${WARMUP_S}s, timed=${DURATION_S}s) ==="
  run_one "go_std_http" 18085 4 64 16 "$WARMUP_S" "$DURATION_S" -- env PORT=18085 "$OUT_DIR/bin_go_std"
  run_one "smart_http_default" 18087 4 64 16 "$WARMUP_S" "$DURATION_S" -- env PORT=18087 "$OUT_DIR/bin_lin_smart_http"
  run_one "smart_http_256m" 18088 4 64 16 "$WARMUP_S" "$DURATION_S" -- env PORT=18088 LIN_MEMLIMIT="$MEMLIMIT_VAL" "$OUT_DIR/bin_lin_smart_http"
  run_one "lin_std_http_ka1b" 18081 4 64 16 "$WARMUP_S" "$DURATION_S" -- env PORT=18081 MAX_KA=1000000000 "$OUT_DIR/bin_lin_std_http"

  echo ""
  echo "=== Secondary std.http p=1 Reference (t=4, c=64, p=1) ==="
  run_one "lin_std_http_ka1b" 18081 4 64 1 "$WARMUP_S" "$DURATION_S" -- env PORT=18081 MAX_KA=1000000000 "$OUT_DIR/bin_lin_std_http"

  echo ""
  echo "Raw CSV saved to: $OUT_CSV"
}

main "$@"
