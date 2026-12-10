#!/usr/bin/env bash
# Link the browser/Node reactor against the same CPU libraries as the WASI replay.
set -euo pipefail

[[ $# == 4 ]] || { echo "Usage: $0 WASI_SDK SPIDERMONKEY WASI_SMOKE_BUILD OUTPUT.wasm" >&2; exit 2; }
repo=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
sdk=$(realpath -- "$1")
engine=$(realpath -- "$2")
work=$(realpath -- "$3")
output=$(realpath -m -- "$4")
graphics=$work/graphics/install
headers=("$engine"/include/mozjs-*)
libraries=("$engine"/lib/libmozjs-*-wasi.a)
exports=()

for symbol in freej_init freej_source freej_load freej_frame freej_frame_input freej_error freej_inventory; do
    exports+=("-Wl,--export=$symbol")
done

compiler=("$sdk/bin/clang++")
if cache=$(command -v ccache); then compiler=("$cache" "${compiler[@]}"); fi
objects=()
for source in wasm/scene vector_painter geo_path; do
    object="$work/${source##*/}-web.o"
    "${compiler[@]}" -c -std=c++20 -O2 -fno-exceptions -DXP_UNIX \
        -isystem "${headers[0]}" -I "$work/source/include" -I "$work" \
        -I "$graphics/include/cairo" -I "$repo/src" -I "$repo/src/include" \
        "$repo/src/$source.cpp" -o "$object"
    objects+=("$object")
done

"$sdk/bin/clang++" -mexec-model=reactor "${objects[@]}" \
    "${libraries[0]}" "$work/bundle/libfrei0r-bundle-static.a" \
    "$graphics/lib/libcairo.a" "$graphics/lib/libpixman-1.a" "$graphics/lib/libgavl.a" \
    -lwasi-emulated-process-clocks -lwasi-emulated-getpid -lwasi-emulated-signal -lwasi-emulated-mman \
    -lsetjmp -Wl,--strip-debug,-z,stack-size=2097152 "${exports[@]}" -o "$output"
