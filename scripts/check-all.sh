#!/usr/bin/env bash
# Runs every check CI runs, on a Linux machine with a Zephyr workspace.
#
#   ZEPHYR_BASE=~/zephyrproject/zephyr scripts/check-all.sh
#
# Steps: host tests (ASan+UBSan), TSan, scopectl build + simulator smoke
# test, firmware ztests on native_sim, firmware build for the Blue Pill.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${OUT:-$HOME/zephyr-usb-logger-checks}"
mkdir -p "$OUT"

step() { printf '\n==== %s\n' "$*"; }

step "host: unit + integration tests (ASan, UBSan)"
make -s -C "$ROOT/host" test

step "host: threaded tests (TSan)"
make -s -C "$ROOT/host" tsan

step "host: scopectl + simulator smoke test"
make -s -C "$ROOT/host"
"$ROOT/host/build/scopectl" --sim --rate 50000 bench --seconds 2
set +e
"$ROOT/host/build/scopectl" --sim --sim-drop-every 25 bench --seconds 1 >/dev/null
rc=$?
set -e
[ "$rc" -eq 2 ] || { echo "bench did not report injected drops (exit $rc)"; exit 1; }
echo "injected drops detected (exit 2) as expected"

: "${ZEPHYR_BASE:?set ZEPHYR_BASE to your zephyr checkout to run the firmware checks}"

step "firmware: ztest on native_sim"
west twister -T "$ROOT/firmware/tests" -p native_sim/native/64 --inline-logs -O "$OUT/twister"

step "firmware: build for stm32_min_dev (warnings are errors)"
west build -p always -b stm32_min_dev "$ROOT/firmware" -d "$OUT/fw" 2>&1 | tee "$OUT/fw.log" | grep -A3 'Memory region'

step "all checks passed"
