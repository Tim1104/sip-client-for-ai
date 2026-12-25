#!/bin/sh
# 零依赖单测（无需 CMake / Qt / PJSIP）：clang++ 或 g++ 即可
set -eu
cd "$(dirname "$0")/.."
CXX="${CXX:-clang++}"
mkdir -p build
"$CXX" -std=c++17 -Wall -Wextra -Werror -Isrc \
  tests/rules_test.cpp \
  src/core/rules/config_rules.cpp \
  src/core/rules/transfer_rules.cpp \
  -o build/rules_test
./build/rules_test
