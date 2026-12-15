#!/bin/sh
# build.sh - macOS / Linux version of build.ps1: build for standalone MPCs + desktop, then test.
#   ./scripts/build.sh [--install] [--package]
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDK="${MPC_SDK:-$ROOT/sdk}"
[ -f "$SDK/tools/build.py" ] || { echo "MPC Plugin SDK not found in $SDK: git submodule update --init (or set MPC_SDK)"; exit 1; }
PY=python3; command -v python3 >/dev/null || PY=python

$PY "$SDK/tools/build.py" "$ROOT" --desktop
LIB=$(ls "$ROOT"/build/native/moo-mother-ducker-pro.* | head -1)
"$SDK/.sdk-tools/host_sim" "$LIB" test --seconds 3 --wav "$ROOT/build/test.wav"

c++ -std=c++17 -O2 -I"$SDK/framework" "$ROOT/tests/link_test.cpp" -o "$ROOT/build/link_test" -ldl
"$ROOT/build/link_test" "$LIB"

for a in "$@"; do
  case "$a" in
    --install) $PY "$SDK/tools/mpc_local.py" install "$ROOT" ;;
    --package) $PY "$SDK/tools/package.py" "$ROOT" ;;
  esac
done
