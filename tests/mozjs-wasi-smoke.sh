#!/usr/bin/env bash
# Exercise the relocated engine and the locked portable frei0r inventory under WASI.
set -euo pipefail

[[ $# == 3 ]] || { echo "Usage: $0 WASI_SDK RELOCATED_SPIDERMONKEY NEW_WORK_DIRECTORY" >&2; exit 2; }
tests=$(cd -- "$(dirname -- "$0")" && pwd -P)
repo=$(dirname -- "$tests")
source "$tests/mozjs-inputs.sh"
sdk=$(realpath -- "$1")
engine=$(realpath -- "$2")
work=$(realpath -m -- "$3")
jobs=${FREEJ_CI_JOBS:-4}

mkdir -- "$work"
mkdir -- "$work"/{inputs,source}
mozjs_inputs "$tests/native-ci.lock" gnu "$work/inputs" "${FREEJ_MOZJS_DOWNLOAD_CACHE:-}"
read -r _ url < <(awk '!/^#/ && NF == 2 { print; exit }' "$tests/native-ci.lock")
tar -xf "$work/inputs/${url##*/}" -C "$work/source" --strip-components=1
bash "$tests/wasi-graphics-build.sh" "$sdk" "$work/graphics"
graphics=$work/graphics/install
export PKG_CONFIG_LIBDIR="$graphics/lib/pkgconfig"

# Headless Cairo supplies image surfaces without the native font backend
# that the upstream FindCairo module treats as mandatory.
mkdir -- "$work/cmake"
cat > "$work/cmake/FindCairo.cmake" <<'CMAKE'
set(Cairo_FOUND TRUE)
set(Cairo_INCLUDE_DIRS "${Cairo_INCLUDE_DIR}")
set(Cairo_LIBRARIES "${Cairo_LIBRARY}")
CMAKE

python3 "$tests/wasi-graphics-patches.py" "$work/source"
cmake -S "$work/source" -B "$work/bundle" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$sdk/share/cmake/wasi-sdk-p1.cmake" \
    -DCMAKE_MODULE_PATH="$work/cmake" \
    -DFREI0R_BUILD_BUNDLE=ON -DFREI0R_BUNDLE_PROFILE=all -DFREI0R_BUNDLE_WASM_BASELINE=ON \
    -DFREI0R_BUNDLE_WASM_SIMD=OFF -DFREI0R_BUNDLE_WASM_PTHREADS=OFF \
    -DWITHOUT_OPENCV=ON -DBUILD_TESTING=ON \
    "-DCairo_INCLUDE_DIR=$graphics/include/cairo" \
    "-DCairo_LIBRARY=$graphics/lib/libcairo.a;$graphics/lib/libpixman-1.a" \
    "-DCMAKE_EXE_LINKER_FLAGS=-L$graphics/lib -lwasi-emulated-getpid -lwasi-emulated-signal -lwasi-emulated-mman" \
    "-DCMAKE_C_STANDARD_LIBRARIES=-lsetjmp" "-DCMAKE_CXX_STANDARD_LIBRARIES=-lsetjmp"
cmake --build "$work/bundle" --parallel "$jobs" --target bundle-registry-wasi bundle-wasi-consumer
ctest --test-dir "$work/bundle" --output-on-failure -R '^bundle-(registry-wasi|wasi-consumer)$'

includes=("$engine"/include/mozjs-*)
libraries=("$engine"/lib/libmozjs-*-wasi.a)
compile=(-std=c++20 -fno-exceptions -DXP_UNIX -isystem "${includes[0]}" -I "$work/source/include")
link=("${libraries[0]}" "$work/bundle/libfrei0r-bundle-static.a"
      "$graphics/lib/libcairo.a" "$graphics/lib/libpixman-1.a" "$graphics/lib/libgavl.a"
      -lwasi-emulated-process-clocks -lwasi-emulated-getpid -lwasi-emulated-signal -lwasi-emulated-mman
      -lsetjmp "-Wl,-z,stack-size=2097152")
runner="$work/source/test/run-wasi-command.mjs"
"$sdk/bin/clang++" "${compile[@]}" "$tests/show-replay/wasi-js-probe.cpp" "${link[@]}" \
    -o "$work/freej-js-frei0r-probe.wasm"
node --no-warnings "$runner" "$work/freej-js-frei0r-probe.wasm"

printf '#define WITH_CAIRO 1\n' > "$work/config.h"
python3 -B - "$tests/show-replay/liquid-emblem-live.js" "$tests/show-replay/liquid-emblem-wasi.js" \
    > "$work/liquid-emblem-source.h" <<'PY'
import json
from pathlib import Path
import sys

source = "\n".join(("const LIQUID_EMBLEM_REPLAY = true;", *(Path(name).read_text() for name in sys.argv[1:])))
print("constexpr char emblem_source[] =", json.dumps(source) + ";")
PY
"$sdk/bin/clang++" "${compile[@]}" -I "$work" -I "$graphics/include/cairo" -I "$repo/src" -I "$repo/src/include" \
    "$tests/show-replay/wasi-vector-probe.cpp" "$repo/src/vector_painter.cpp" "$repo/src/geo_path.cpp" \
    "${link[@]}" -o "$work/freej-vector-replay.wasm"
node --no-warnings "$runner" "$work/freej-vector-replay.wasm"

node --no-warnings --input-type=module - "$engine/bin/js.wasm" <<'JS'
import { readFile } from 'node:fs/promises';
import { WASI } from 'node:wasi';

const module = await WebAssembly.compile(await readFile(process.argv[2]));
const wasi = new WASI({
  version: 'preview1',
  args: ['js.wasm', '-e', 'if ([1, 2, 3].map(x => x * 2).join() !== "2,4,6") quit(1)'],
});
process.exitCode = wasi.start(await WebAssembly.instantiate(module, wasi.getImportObject()));
JS
