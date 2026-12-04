#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 2 ]]; then
    echo 'Usage: mozjs-linux-sdk.sh NEW_WORK GCC12_SDK' >&2
    exit 2
fi

recipe=$(cd -- "$(dirname -- "$0")" && pwd -P)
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
while read -r digest url; do
    [[ -n $digest && $digest != \#* ]] || continue
    name=${url##*/}
    if [[ -n $cache && -f $cache/$name ]]; then
        input=$(realpath -- "$cache/$name")
    else
        input="$work/inputs/$name.download"
        curl --fail --silent --show-error --location --retry 3 --connect-timeout 10 --max-time 1800 \
            --output "$input" "$url"
    fi
    printf '%s  %s\n' "$digest" "$input" | sha256sum --check
    if [[ $input == "$work/inputs/$name.download" ]]; then
        mv -- "$input" "$work/inputs/$name"
    else
        ln -s -- "$input" "$work/inputs/$name"
    fi
done < "$recipe/mozjs-probe/engine.lock"

inputs=$work/inputs
tools=$work/toolchain
for component in rustc cargo rust-std; do
    archive=("$inputs/$component-"*-x86_64-unknown-linux-gnu.tar.xz)
    stem=$(basename -- "${archive[0]}" .tar.xz)
    tar -xf "${archive[0]}" -C "$tools"
    "$tools/$stem/install.sh" --prefix="$tools/rust" --disable-ldconfig
    rm -r -- "${tools:?}/${stem:?}"
done
export PATH="$tools/rust/bin:$PATH"
export CARGO_HOME="$tools/cargo-home"
cbindgen_archive=("$inputs"/cbindgen-*.crate)
tar -xf "${cbindgen_archive[0]}" -C "$tools"
cbindgen_source=$(basename -- "${cbindgen_archive[0]}" .crate)
cargo install --locked --path "$tools/$cbindgen_source" --root "$tools/cbindgen"
export PATH="$tools/cbindgen/bin:$PATH"

# Pair the pinned compiler with Debian 13's C++ runtime as in the standalone
# probe. Keep the symlink repair inside this build's compiler copy.
cp -a -- "$gcc" "$tools/gcc12"
gcc=$tools/gcc12/usr
mkdir -p -- "$gcc/lib/x86_64-linux-gnu"
ln -sfn -- /usr/lib/x86_64-linux-gnu/libstdc++.so.6 "$gcc/lib/x86_64-linux-gnu/libstdc++.so.6"
export CC="$gcc/bin/gcc-12" CXX="$gcc/bin/g++-12"
export MOZBUILD_STATE_PATH="$tools/mozbuild" LC_ALL=C
unset CFLAGS CPPFLAGS CXXFLAGS LDFLAGS RUSTFLAGS

firefox_archive=("$inputs"/firefox-*.source.tar.xz)
firefox=$(basename -- "${firefox_archive[0]}" .source.tar.xz)
tar -xf "${firefox_archive[0]}" -C "$work" \
    --exclude="$firefox/testing/web-platform/tests" --exclude="$firefox/js/src/tests/test262"
patch --batch --forward -d "$work/$firefox" -p1 < "$recipe/mozjs-probe/native-stack-static.patch"

configure=(--disable-bootstrap --disable-tests --disable-jemalloc --disable-debug-symbols)
if compiler_cache=$(command -v ccache); then
    configure+=("--with-ccache=$compiler_cache")
fi
cd -- "$work/obj"
"$work/$firefox/js/src/configure" "${configure[@]}"
make -j"$jobs"
