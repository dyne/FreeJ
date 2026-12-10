#!/usr/bin/env bash
# Link the browser/Node reactor against the same CPU libraries as the WASI replay.
set -euo pipefail

[[ $# == 4 ]] || { echo "Usage: $0 WASI_SDK SPIDERMONKEY WASI_SMOKE_BUILD OUTPUT.wasm" >&2; exit 2; }
repo=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
sdk=$(realpath -- "$1")
engine=$(realpath -- "$2")
work=$(realpath -- "$3")
output=$(realpath -m -- "$4")
headers=("$engine"/include/mozjs-*)
libraries=("$engine"/lib/libmozjs-*-wasi.a)

launchers=()
if cache=$(command -v ccache); then
    launchers+=("-DCMAKE_C_COMPILER_LAUNCHER=$cache" "-DCMAKE_CXX_COMPILER_LAUNCHER=$cache")
fi
cmake -S "$repo/src/wasm" -B "$work/web" -G Ninja \
    "-DCMAKE_TOOLCHAIN_FILE=$sdk/share/cmake/wasi-sdk-p1.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_DOCDIR=licenses \
    "-DSMOKE_BUILD=$work" "-DMOZJS_INCLUDE=${headers[0]}" "-DMOZJS_LIBRARY=${libraries[0]}" \
    "${launchers[@]}"
cmake --build "$work/web" --parallel "${FREEJ_CI_JOBS:-4}"
cp -- "$work/web/freej-web.wasm" "$output"
