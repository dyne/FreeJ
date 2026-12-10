#!/usr/bin/env bash
# Exercise the relocated engine and the locked portable frei0r inventory under WASI.
set -euo pipefail

[[ $# == 3 ]] || { echo "Usage: $0 WASI_SDK RELOCATED_SPIDERMONKEY NEW_WORK_DIRECTORY" >&2; exit 2; }
tests=$(cd -- "$(dirname -- "$0")" && pwd -P)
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
cmake -S "$work/source" -B "$work/bundle" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$sdk/share/cmake/wasi-sdk-p1.cmake" \
    -DFREI0R_BUILD_BUNDLE=ON -DFREI0R_BUNDLE_PROFILE=all -DFREI0R_BUNDLE_WASM_BASELINE=ON \
    -DFREI0R_BUNDLE_WASM_SIMD=OFF -DFREI0R_BUNDLE_WASM_PTHREADS=OFF \
    -DWITHOUT_OPENCV=ON -DWITHOUT_CAIRO=ON -DWITHOUT_GAVL=ON -DBUILD_TESTING=ON
cmake --build "$work/bundle" --parallel "$jobs" --target bundle-registry-wasi bundle-wasi-consumer
ctest --test-dir "$work/bundle" --output-on-failure -R '^bundle-(registry-wasi|wasi-consumer)$'

includes=("$engine"/include/mozjs-*)
libraries=("$engine"/lib/libmozjs-*-wasi.a)
"$sdk/bin/clang++" -std=c++20 -DXP_UNIX -isystem "${includes[0]}" -I "$work/source/include" \
    "$tests/show-replay/wasi-js-probe.cpp" "${libraries[0]}" "$work/bundle/libfrei0r-bundle-static.a" \
    -lwasi-emulated-process-clocks -lwasi-emulated-getpid -Wl,-z,stack-size=2097152 \
    -o "$work/freej-js-frei0r-probe.wasm"
node --no-warnings "$work/source/test/run-wasi-command.mjs" "$work/freej-js-frei0r-probe.wasm"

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
