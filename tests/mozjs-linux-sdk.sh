#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 2 ]]; then
    echo 'Usage: mozjs-linux-sdk.sh NEW_WORK GCC12_SDK' >&2
    exit 2
fi

recipe=$(cd -- "$(dirname -- "$0")" && pwd -P)
source "$recipe/mozjs-inputs.sh"
profile=${FREEJ_MOZJS_PROFILE:-gnu}
prepare_only=${FREEJ_MOZJS_PREPARE_ONLY:-0}
if [[ $profile != gnu && $profile != musl ]] || [[ $prepare_only != 0 && $prepare_only != 1 ]]; then
    echo 'Invalid MOZJS profile or prepare-only selection.' >&2
    exit 2
fi
target_cc=${CC:-}
target_cxx=${CXX:-}
if [[ $profile == musl ]]; then
    python3 "$recipe/musl_inputs.py"
fi
work=$(realpath -m -- "$1")
gcc=$(realpath -- "$2")
jobs=${FREEJ_CI_JOBS:-4}
if [[ $(uname -sm) != 'Linux x86_64' || ! $jobs =~ ^[1-9][0-9]*$ || $work =~ [[:space:]] ]]; then
    echo 'Use Linux amd64, a work path without spaces and a positive FREEJ_CI_JOBS.' >&2
    exit 2
fi
if [[ ! -x $gcc/usr/bin/gcc-12 || ! -x $gcc/usr/bin/g++-12 ]]; then
    printf 'Missing GCC 12 SDK compiler in %s\n' "$gcc" >&2
    exit 2
fi
for command in curl sha256sum tar xz patch python3 make llvm-objdump m4 pkg-config; do
    command -v "$command" >/dev/null || { printf 'Missing tool: %s\n' "$command" >&2; exit 2; }
done

mkdir -- "$work"
mkdir -- "$work"/{inputs,toolchain,obj}
cache=${FREEJ_MOZJS_DOWNLOAD_CACHE:-}

# Verify cached downloads exactly as freshly downloaded files. The cache is
# read-only to this recipe, and the download must pass before extraction.
mozjs_inputs "$recipe/mozjs-probe/engine.lock" "$profile" "$work/inputs" "$cache"
if [[ $profile == musl ]]; then
    mozjs_inputs "$recipe/mozjs-probe/musl.lock" "$profile" "$work/inputs" "$cache"
fi

inputs=$work/inputs
tools=$work/toolchain
for component in rustc cargo rust-std; do
    archive=("$inputs/$component-"*-x86_64-unknown-linux-gnu.tar.xz)
    stem=$(basename -- "${archive[0]}" .tar.xz)
    tar -xf "${archive[0]}" -C "$tools"
    "$tools/$stem/install.sh" --prefix="$tools/rust" --disable-ldconfig
    rm -r -- "${tools:?}/${stem:?}"
done
if [[ $profile == musl ]]; then
    archive=("$inputs"/rust-std-*-x86_64-unknown-linux-musl.tar.xz)
    stem=$(basename -- "${archive[0]}" .tar.xz)
    tar -xf "${archive[0]}" -C "$tools"
    "$tools/$stem/install.sh" --prefix="$tools/rust" --disable-ldconfig
    rm -r -- "${tools:?}/${stem:?}"
fi
export PATH="$tools/rust/bin:$PATH"
export RUSTC="$tools/rust/bin/rustc" CARGO="$tools/rust/bin/cargo"
export CARGO_HOME="$tools/cargo-home"
cbindgen_archive=("$inputs"/cbindgen-*.crate)
tar -xf "${cbindgen_archive[0]}" -C "$tools"
cbindgen_source=$(basename -- "${cbindgen_archive[0]}" .crate)
cargo install --locked --path "$tools/$cbindgen_source" --root "$tools/cbindgen"
export PATH="$tools/cbindgen/bin:$PATH"
export CBINDGEN="$tools/cbindgen/bin/cbindgen"

# Pair the pinned compiler with Debian 13's C++ runtime as in the standalone
# probe. Keep the symlink repair inside this build's compiler copy.
cp -a -- "$gcc" "$tools/gcc12"
gcc=$tools/gcc12/usr
mkdir -p -- "$gcc/lib/x86_64-linux-gnu"
ln -sfn -- /usr/lib/x86_64-linux-gnu/libstdc++.so.6 "$gcc/lib/x86_64-linux-gnu/libstdc++.so.6"
export CC="$gcc/bin/gcc-12" CXX="$gcc/bin/g++-12"
export HOST_CC=$CC HOST_CXX=$CXX
if [[ $profile == musl ]]; then
    export CC=${target_cc:?Musl requires target CC} CXX=${target_cxx:?Musl requires target CXX}
    [[ $($CC -dumpmachine) == x86_64*-linux-musl* ]]
    [[ $($CXX -dumpmachine) == x86_64*-linux-musl* ]]
    export CARGO_TARGET_X86_64_UNKNOWN_LINUX_MUSL_LINKER=$CC
    target_libdir=$(rustc --print target-libdir --target x86_64-unknown-linux-musl)
    compgen -G "$target_libdir/libstd-*.rlib" >/dev/null
    printf 'target=%s\ntarget-cxx=%s\nrust-target-libdir=%s\n' "$($CC -dumpmachine)" "$($CXX -dumpmachine)" "$target_libdir"
fi
"$HOST_CC" --version
"$HOST_CXX" --version
printf 'int main(void) { return 0; }\n' > "$work/host-check.c"
"$HOST_CC" "$work/host-check.c" -o "$work/host-c-check"
"$work/host-c-check"
"$HOST_CXX" -x c++ "$work/host-check.c" -o "$work/host-cxx-check"
"$work/host-cxx-check"
rustc --version
cargo --version
cbindgen --version
export MOZBUILD_STATE_PATH="$tools/mozbuild" LC_ALL=C
unset CFLAGS CPPFLAGS CXXFLAGS LDFLAGS RUSTFLAGS

firefox_archive=("$inputs"/firefox-*.source.tar.xz)
firefox=$(basename -- "${firefox_archive[0]}" .source.tar.xz)
tar -xf "${firefox_archive[0]}" -C "$work" \
    --exclude="$firefox/testing/web-platform/tests" --exclude="$firefox/js/src/tests/test262"
mozjs_source_stamp "$recipe/mozjs-probe/engine.lock" "$work/$firefox"
if [[ $prepare_only == 1 ]]; then
    printf 'Verified inputs and native/target toolchains; configure not run.\n'
    exit 0
fi
patch --batch --forward -d "$work/$firefox" -p1 < "$recipe/mozjs-probe/native-stack-static.patch"
if [[ $profile == musl ]]; then
    for engine_patch in alpine-standalone-cargo-linker.patch standalone-static-libstdcxx.patch; do
        patch --batch --forward -d "$work/$firefox" -p1 < "$inputs/$engine_patch"
    done
    exec bash "$recipe/mozjs-musl-build.sh" "$work/$firefox" "$work" "$jobs"
fi

configure=(--disable-bootstrap --disable-tests --disable-jemalloc --disable-debug-symbols)
if compiler_cache=$(command -v ccache); then
    configure+=("--with-ccache=$compiler_cache")
fi
cd -- "$work/obj"
"$work/$firefox/js/src/configure" "${configure[@]}"
make -j"$jobs"
