#!/bin/sh
# syntax_check.sh — host-side syntax check of the DEVICE modules using
# the stub Arduino/IDF headers in stubs/ (never compiled into the
# firmware; the real build happens under PlatformIO on hardware).
set -e
cd "$(dirname "$0")"

CXX=${CXX:-g++}
FLAGS="-std=gnu++17 -fsyntax-only -Wall -Wno-unused-function \
-Istubs -I../src -I../src/core -I../../common -I../../common/tb_link"

for f in ../src/main.cpp ../src/status.cpp ../src/snapshot.cpp \
         ../src/log_ring.cpp ../src/nvs_kv.cpp ../src/clock_esp.cpp \
         ../src/socket_esp.cpp ../src/image_info.cpp \
         ../src/link_task.cpp ../src/fetcher.cpp; do
    echo "== $f"
    # shellcheck disable=SC2086
    $CXX $FLAGS "$f"
done
echo "device sources: syntax clean"
