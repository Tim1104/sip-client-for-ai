#!/bin/sh
# 全量零依赖单测（无需 CMake / Qt / PJSIP）：clang++ 或 g++ + 系统 sqlite3 即可
# 不包含 Qt 界面源码（*_qt.cpp）与 PJSIP 适配源码（sip/pjsip_*.cpp）
set -eu
cd "$(dirname "$0")/.."
CXX="${CXX:-clang++}"
mkdir -p build
SOURCES=$(find src -name '*.cpp' ! -name '*_qt.cpp' ! -name 'pjsip_*.cpp' | sort)
TEST_SOURCES=$(find tests -name 'test_*.cpp' ! -name 'rules_test.cpp' | sort)
EXTRA_LIBS="-lsqlite3"
if [ "$(uname -s)" = "Darwin" ]; then
    EXTRA_LIBS="$EXTRA_LIBS -framework Security -framework CoreFoundation"
fi
# shellcheck disable=SC2086
"$CXX" -std=c++17 -Wall -Wextra -Werror -Isrc -Itests \
  $TEST_SOURCES $SOURCES $EXTRA_LIBS \
  -o build/calldesk_tests
./build/calldesk_tests
