#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")"
mkdir -p build
em++ game.cpp -std=c++17 -O2 --no-entry \
  -sMODULARIZE=1 \
  -sEXPORT_NAME=createGame \
  -sEXPORTED_RUNTIME_METHODS=cwrap \
  -o build/cau.js

echo "Built build/cau.js and build/cau.wasm"
