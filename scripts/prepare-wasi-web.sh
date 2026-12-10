#!/usr/bin/env bash
# Build the browser reactor and assemble the standalone web/Node package.
set -euo pipefail

[[ $# == 2 ]] || { echo "Usage: $0 NEW_WORK_DIRECTORY PACKAGE_DIRECTORY" >&2; exit 2; }
repo=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
work=$(realpath -m -- "$1")
out=$(realpath -m -- "$2")
source "$repo/tests/mozjs-inputs.sh"

mkdir -- "$work"
mkdir -- "$work"/{inputs,sdk,gh-cache}
export XDG_CACHE_HOME="$work/gh-cache"
engine=$work/engine
sdk=$work/sdk
# This build consumes the C/C++ SDK. The Rust target library in the same lock
# belongs to the upstream SpiderMonkey producer.
awk '$2 ~ /\/wasi-sdk-.*\.tar\.gz$/ { print; exit }' "$repo/tests/mozjs-probe/wasi.lock" > "$work/sdk.lock"
mozjs_inputs "$work/sdk.lock" gnu "$work/inputs" "${FREEJ_MOZJS_DOWNLOAD_CACHE:-}"
tar -xf "$work"/inputs/wasi-sdk-*.tar.gz -C "$sdk" --strip-components=1
python3 -B "$repo/tests/mozjs_wasi_sdk.py" fetch "$engine"
bash "$repo/tests/mozjs-wasi-smoke.sh" "$sdk" "$engine" "$work/smoke"
# Initialize the default 3dflippo mask and correct three no-op initializers
# that otherwise report failure to a host that checks their return value.
git -C "$work/smoke/source" apply --no-index --unidiff-zero "$repo/scripts/patches/wasi-web-frei0r.patch"
cmake --build "$work/smoke/bundle" --parallel "${FREEJ_CI_JOBS:-4}" --target bundle-registry-wasi bundle-wasi-consumer
ctest --test-dir "$work/smoke/bundle" --output-on-failure -R '^bundle-(registry-wasi|wasi-consumer)$'
bash "$repo/scripts/build-wasi-web.sh" "$sdk" "$engine" "$work/smoke" "$work/freej-web.wasm"
node --disable-warning=ExperimentalWarning "$repo/website/live/package.mjs" "$work/freej-web.wasm" "$out"

mkdir -- "$out/licenses"
cp -R -- "$engine/share/licenses/mozjs" "$out/licenses/"
cp -- "$work/smoke/source/COPYING" "$out/licenses/frei0r-COPYING"
cp -- "$work/smoke/graphics/cairo/COPYING" "$out/licenses/cairo-COPYING"
cp -- "$work/smoke/graphics/cairo/COPYING-LGPL-2.1" "$out/licenses/"
cp -- "$work/smoke/graphics/cairo/COPYING-MPL-1.1" "$out/licenses/"
cp -- "$work/smoke/graphics/pixman/COPYING" "$out/licenses/pixman-COPYING"
cp -- "$work/smoke/graphics/gavl/COPYING" "$out/licenses/gavl-COPYING"
cp -- "$repo/tests/native-ci.lock" "$repo/tests/wasi-graphics.lock" "$work/sdk.lock" "$out/licenses/"
