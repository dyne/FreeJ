#!/usr/bin/env bash
# Build the pinned SpiderMonkey engine with Mozilla's standalone WASI settings.
set -euo pipefail

[[ $# == 1 ]] || { echo "Usage: $0 NEW_WORK_DIRECTORY" >&2; exit 2; }
tests=$(cd -- "$(dirname -- "$0")" && pwd -P)
source "$tests/mozjs-inputs.sh"
work=$(realpath -m -- "$1")
jobs=${FREEJ_CI_JOBS:-4}
[[ $(uname -sm) == 'Linux x86_64' && $jobs =~ ^[1-9][0-9]*$ && $work != *[[:space:]]* ]] || exit 2

mkdir -- "$work"
mkdir -- "$work"/{inputs,toolchain,obj,source}
cache=${FREEJ_MOZJS_DOWNLOAD_CACHE:-}
mozjs_inputs "$tests/mozjs-probe/engine.lock" gnu "$work/inputs" "$cache"
mozjs_inputs "$tests/mozjs-probe/wasi.lock" gnu "$work/inputs" "$cache"

inputs=$work/inputs
toolchain=$work/toolchain
for component in "$inputs"/{rustc,cargo,rust-std}-*-x86_64-unknown-linux-gnu.tar.xz "$inputs"/rust-std-*-wasm32-wasip1.tar.xz; do
    stem=$(basename -- "$component" .tar.xz)
    tar -xf "$component" -C "$toolchain"
    "$toolchain/$stem/install.sh" --prefix="$toolchain/rust" --disable-ldconfig
rm -r -- "${toolchain:?}/${stem:?}"
done
mkdir -- "$toolchain/wasi-sdk"
tar -xf "$inputs/wasi-sdk-34.0-x86_64-linux.tar.gz" -C "$toolchain/wasi-sdk" --strip-components=1
export WASI_SDK="$toolchain/wasi-sdk"
export PATH="$toolchain/rust/bin:$WASI_SDK/bin:$PATH"
export RUSTC="$toolchain/rust/bin/rustc" CARGO="$toolchain/rust/bin/cargo"
export CARGO_HOME="$toolchain/cargo"
cbindgen=("$inputs"/cbindgen-*.crate)
tar -xf "${cbindgen[0]}" -C "$toolchain"
cargo install --locked --path "$toolchain/$(basename -- "${cbindgen[0]}" .crate)" --root "$toolchain/cbindgen"
export CBINDGEN="$toolchain/cbindgen/bin/cbindgen"

firefox=("$inputs"/firefox-*.source.tar.xz)
root=$(basename -- "${firefox[0]}" .source.tar.xz)
tar -xf "${firefox[0]}" --strip-components=1 -C "$work/source" \
    --exclude="$root/testing/web-platform/tests" --exclude="$root/js/src/tests/test262"
mozjs_source_stamp "$tests/mozjs-probe/engine.lock" "$work/source"

export MOZBUILD_STATE_PATH="$toolchain/mozbuild" LC_ALL=C
unset MOZ_AUTOMATION CFLAGS CPPFLAGS CXXFLAGS LDFLAGS RUSTFLAGS
export CC="$WASI_SDK/bin/clang" CXX="$WASI_SDK/bin/clang++" AR="$WASI_SDK/bin/llvm-ar"
export HOST_CC=/usr/bin/clang HOST_CXX=/usr/bin/clang++
export CARGO_TARGET_WASM32_WASIP1_LINKER="$CC"
configure=()
if compiler_cache=$(command -v ccache); then configure+=("--with-ccache=$compiler_cache"); fi

cd -- "$work/obj"
"$work/source/js/src/configure" --enable-project=js --target=wasm32-unknown-wasi \
    --disable-bootstrap --disable-stdcxx-compat --without-system-zlib --without-intl-api \
    --disable-jemalloc --disable-jit --disable-shared-js --disable-shared-memory --disable-tests \
    --disable-clang-plugin --disable-debug-symbols --enable-optimize \
    --with-sysroot="$WASI_SDK/share/wasi-sysroot" "${configure[@]}"
make -j"$jobs"
