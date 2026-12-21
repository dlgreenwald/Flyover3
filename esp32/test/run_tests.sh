#!/bin/sh
# run_tests.sh — host-native tests for the ESP32 pure-logic cores.
# Builds with g++ -std=c++17 (no Arduino/IDF headers involved).
set -e
cd "$(dirname "$0")"

CXX=${CXX:-g++}
CFLAGS="-std=gnu++17 -O1 -Wall -I../src -I../src/core -I../../common -I../../common/tb_link"

build_and_run() {
    name=$1; shift
    # shellcheck disable=SC2086
    $CXX $CFLAGS "test_$name.cpp" "$@" -o "/tmp/tl_test_$name"
    "/tmp/tl_test_$name"
}

CORE=../src/core
build_and_run scanner   $CORE/jsonscan.cpp $CORE/roster.cpp $CORE/pick.cpp \
    $CORE/rarity.cpp $CORE/data/tables.cpp $CORE/layout.cpp $CORE/http.cpp
build_and_run picker    $CORE/jsonscan.cpp $CORE/pick.cpp $CORE/rarity.cpp \
    $CORE/data/tables.cpp $CORE/layout.cpp $CORE/target.cpp $CORE/circling.cpp \
    $CORE/http.cpp
build_and_run quota     $CORE/quota.cpp
build_and_run http      $CORE/http.cpp
build_and_run cfg       $CORE/cfg.cpp ../../common/tb_link/crc32.c
build_and_run compose   $CORE/compose.cpp $CORE/layout.cpp \
    $CORE/jsonscan.cpp $CORE/pick.cpp $CORE/rarity.cpp \
    $CORE/data/tables.cpp $CORE/target.cpp $CORE/http.cpp

echo "all tests passed"
