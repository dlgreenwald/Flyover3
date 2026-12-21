#!/usr/bin/env bash
# matrix3 full verification: host link tests + both firmware builds.
# Exit 0 = all passed. Requires pio on PATH and network for first toolchain
# download. python3 needs PYTHONHOME/PYTHONPATH unset in some environments.
set -u
cd "$(dirname "$0")"
unset PYTHONHOME PYTHONPATH
fail=0

step() { echo; echo "== $1"; shift; if "$@"; then echo "-- ok"; else echo "-- FAIL: $1"; fail=1; fi; }

step "tb_link host tests" bash -c '
  gcc -std=c11 -Wall -Wextra -Werror -Icommon common/tb_link/link.c \
      common/tb_link/crc32.c common/tb_link/test/test_tb_link.c \
      -o /tmp/tb_link_test && /tmp/tb_link_test'

step "samd51 main build" pio run -d samd51 -e main
step "samd51 passthrough build" pio run -d samd51 -e passthrough
step "esp32 build" pio run -d esp32
step "merged.bin" python3 esp32/scripts/merge_bin.py

echo
if [ "$fail" -eq 0 ]; then echo "matrix3 build: ALL PASSED"; else echo "matrix3 build: FAILURES"; fi
exit "$fail"
