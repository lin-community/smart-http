#!/bin/bash
set -euo pipefail

BENCH_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT_DIR="${BENCH_OUT_DIR:-$BENCH_DIR/.bench-out}"
LOG_DIR="$OUT_DIR/logs"
BENCH_BIN="$OUT_DIR/bench_http"
OUT_CSV="${OUT_CSV:-$OUT_DIR/results.csv}"
PROCS="${LIN_MAXPROCS_BENCH:-8}"
WARMUP_S="${WARMUP_S:-1}"
DURATION_S="${DURATION_S:-2}"
TRIALS="${TRIALS:-3}"
PROFILES="${PROFILES:-t4c64p1:4:64:1,t4c64p16:4:64:16}"
MODE="${1:-quick}"

mkdir -p "$OUT_DIR" "$LOG_DIR"

# Clean up any active server process on exit or interruption.
ACTIVE_PID=""
cleanup() {
  if [ -n "$ACTIVE_PID" ]; then
    kill "$ACTIVE_PID" 2>/dev/null || true
    wait "$ACTIVE_PID" 2>/dev/null || true
    ACTIVE_PID=""
  fi
}
trap cleanup EXIT INT TERM

detect_lin() {
  if [ -n "${LIN_BIN:-}" ]; then
    if [ ! -x "$LIN_BIN" ]; then
      echo "ERROR: LIN_BIN is set but not executable: $LIN_BIN" >&2
      exit 1
    fi
    echo "$LIN_BIN"
    return 0
  fi
  if command -v lin >/dev/null 2>&1; then
    command -v lin
    return 0
  fi
  echo ""
}

detect_cc() {
  if [ -n "${CC:-}" ]; then
    echo "$CC"
  elif command -v clang >/dev/null 2>&1; then
    command -v clang
  elif command -v cc >/dev/null 2>&1; then
    command -v cc
  else
    echo ""
  fi
}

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
    if command -v nc >/dev/null 2>&1; then
      if nc -z 127.0.0.1 "$port" 2>/dev/null; then
        return 0
      fi
    elif (echo >/dev/tcp/127.0.0.1/"$port") >/dev/null 2>&1; then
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
    if command -v nc >/dev/null 2>&1; then
      if ! nc -z 127.0.0.1 "$port" 2>/dev/null; then
        return 0
      fi
    elif ! (echo >/dev/tcp/127.0.0.1/"$port") >/dev/null 2>&1; then
      return 0
    fi
    sleep 0.05
  done
  return 0
}

LIN_CMD="$(detect_lin)"
CC_CMD="$(detect_cc)"
GO_CMD="$(command -v go 2>/dev/null || true)"

build_all() {
  if [ -z "$CC_CMD" ]; then
    echo "ERROR: no C compiler found (install clang or set CC)" >&2
    exit 1
  fi
  echo "[BUILD] bench_http (C kqueue load generator)"
  "$CC_CMD" -O3 -Wall -Wextra -pthread -o "$BENCH_BIN" "$BENCH_DIR/bench_http.c"

  echo "[BUILD] c_raw_kqueue (C raw baseline server)"
  "$CC_CMD" -O3 -Wall -Wextra -pthread -o "$OUT_DIR/bin_c_raw" "$BENCH_DIR/c_http_server.c"

  if [ -n "$GO_CMD" ]; then
    echo "[BUILD] go_std_http & go_raw_net"
    (cd "$BENCH_DIR/go_http" && "$GO_CMD" build -o "$OUT_DIR/bin_go_std" go_std_http.go)
    (cd "$BENCH_DIR/go_http" && "$GO_CMD" build -o "$OUT_DIR/bin_go_raw" go_raw_http.go)
  else
    echo "[SKIP]  go not found on PATH; skipping Go baselines"
  fi

  if [ -n "$LIN_CMD" ]; then
    echo "[BUILD] Lin servers using: $LIN_CMD ($("$LIN_CMD" --version 2>/dev/null || echo unknown))"
    for pkg in lin_net_http lin_std_http lin_ss_http lin_smart_http; do
      echo "  -> $pkg"
      if ! "$LIN_CMD" build --opt speed -o "$OUT_DIR/bin_${pkg}" "$BENCH_DIR/$pkg"; then
        echo "[WARN]  failed to build $pkg (ensure package dependencies are fetched or configured)" >&2
      fi
    done
  else
    echo "[SKIP]  lin not found on PATH (set LIN_BIN=/path/to/lin to build Lin servers)"
  fi
}

run_suite() {
  local label="$1" procs="$2" port="$3" reqpath="$4" profiles="$5"
  shift 5
  if [ "$1" = "--" ]; then shift; fi

  echo "================================================================"
  echo "[START] server=$label procs=$procs port=$port path=$reqpath load1=$(get_load1)"

  "$@" >"$LOG_DIR/${label}_${procs}.log" 2>&1 &
  ACTIVE_PID=$!
  if ! wait_port_open "$port"; then
    cat "$LOG_DIR/${label}_${procs}.log" >&2 || true
    cleanup
    return 1
  fi

  IFS=',' read -r -a prof_arr <<< "$profiles"
  for spec in "${prof_arr[@]}"; do
    IFS=':' read -r pname t c p <<< "$spec"
    echo "  -> profile=$pname (-t $t -c $c -p $p) warmup=${WARMUP_S}s + ${TRIALS}x${DURATION_S}s"
    "$BENCH_BIN" -host 127.0.0.1 -port "$port" -path "$reqpath" -t "$t" -c "$c" -d "$WARMUP_S" -p "$p" >/dev/null 2>&1 || true

    for trial in $(seq 1 "$TRIALS"); do
      local load1 tmpout bpid sleep_s rss_kb cpu_pct line
      load1="$(get_load1)"
      tmpout="$LOG_DIR/tmp_${label}_${pname}_${trial}.out"
      "$BENCH_BIN" -host 127.0.0.1 -port "$port" -path "$reqpath" -t "$t" -c "$c" -d "$DURATION_S" -p "$p" >"$tmpout" 2>&1 &
      bpid=$!
      sleep_s="$(awk -v d="$DURATION_S" 'BEGIN { printf "%.2f", d / 2.0 }')"
      sleep "$sleep_s"
      rss_kb="$(ps -o rss= -p "$ACTIVE_PID" 2>/dev/null | tr -d ' ' || echo 0)"
      cpu_pct="$(ps -o %cpu= -p "$ACTIVE_PID" 2>/dev/null | tr -d ' ' || echo 0)"
      [ -z "$rss_kb" ] && rss_kb=0
      [ -z "$cpu_pct" ] && cpu_pct=0
      wait "$bpid"

      line="$(cat "$tmpout")"
      echo "     trial=$trial rss=${rss_kb}KB cpu=${cpu_pct}% load1=$load1 | $line"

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

      echo "$label,$procs,$pname,$t,$c,$p,$trial,$wall_s,$ok,$err,$err_io,$err_st,$reconn,$rps,$mib_s,$p50,$p95,$p99,$rss_kb,$cpu_pct,$load1" >> "$OUT_CSV"
    done
  done

  cleanup
  wait_port_closed "$port"
  echo "[DONE]  server=$label procs=$procs (port $port closed)"
}

init_csv() {
  echo "server,procs,profile,t,c,p,trial,wall_s,ok,err,err_io,err_status,reconnects,rps,mib_s,p50_us,p95_us,p99_us,rss_kb,cpu_pct,uptime_load1" > "$OUT_CSV"
}

run_selected() {
  local profiles="$1"
  init_csv

  if [ -x "$OUT_DIR/bin_c_raw" ]; then
    run_suite "c_raw_kqueue" "w8" 18080 "/ping" "$profiles" -- "$OUT_DIR/bin_c_raw" -port 18080 -workers 8
  fi
  if [ -x "$OUT_DIR/bin_lin_smart_http" ]; then
    run_suite "lin_smart_http" "mp=$PROCS" 18087 "/ping" "$profiles" -- env LIN_MAXPROCS="$PROCS" PORT=18087 "$OUT_DIR/bin_lin_smart_http"
  fi
  if [ -x "$OUT_DIR/bin_lin_ss_http" ]; then
    run_suite "lin_ss_http" "mp=$PROCS" 18083 "/ping" "$profiles" -- env LIN_MAXPROCS="$PROCS" PORT=18083 "$OUT_DIR/bin_lin_ss_http"
  fi
  if [ -x "$OUT_DIR/bin_lin_net_http" ]; then
    run_suite "lin_net_http" "mp=$PROCS" 18084 "/ping" "$profiles" -- env LIN_MAXPROCS="$PROCS" PORT=18084 "$OUT_DIR/bin_lin_net_http"
  fi
  if [ -x "$OUT_DIR/bin_lin_std_http" ]; then
    run_suite "lin_std_http_ka1b" "mp=$PROCS" 18081 "/ping" "$profiles" -- env LIN_MAXPROCS="$PROCS" PORT=18081 MAX_KA=1000000000 "$OUT_DIR/bin_lin_std_http"
  fi
  if [ -x "$OUT_DIR/bin_go_std" ]; then
    run_suite "go_std_http" "default" 18085 "/ping" "$profiles" -- env PORT=18085 "$OUT_DIR/bin_go_std"
  fi
  if [ -x "$OUT_DIR/bin_go_raw" ]; then
    run_suite "go_raw_net" "default" 18086 "/ping" "$profiles" -- env PORT=18086 "$OUT_DIR/bin_go_raw"
  fi
  echo "=== Results written to $OUT_CSV ==="
}

case "$MODE" in
  build)
    build_all
    ;;
  quick)
    build_all
    run_selected "$PROFILES"
    ;;
  full)
    WARMUP_S=2
    DURATION_S=5
    TRIALS=3
    build_all
    run_selected "t4c64p1:4:64:1,t4c64p16:4:64:16,t6c128p1:6:128:1,t6c128p16:6:128:16"
    ;;
  *)
    echo "Usage: $0 [build|quick|full]" >&2
    exit 2
    ;;
esac
