#!/usr/bin/env bash
# Run a gdb trace script against the board for N seconds, then SIGINT gdb so
# the script's post-mortem part runs (halt, dump, delete breakpoints, detach).
#   run_trace.sh <script.gdb> <seconds> [elf]
set -u
script="$1"; secs="$2"
elf="${3:-build/hello_eink/zephyr/zephyr.elf}"
gdb=/root/zephyr-sdk-1.0.1/gnu/xtensa-espressif_esp32s3_zephyr-elf/bin/xtensa-espressif_esp32s3_zephyr-elf-gdb
"$gdb" -q -batch -x "$script" "$elf" &
pid=$!
sleep "$secs"
kill -INT "$pid" 2>/dev/null
wait "$pid"
