#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 3 ]]; then
    echo 'Usage: mozjs-musl-build.sh VERIFIED_PATCHED_SOURCE WORK JOBS' >&2
    exit 2
fi
recipe=$(cd -- "$(dirname -- "$0")" && pwd -P)
source_dir=$(realpath -- "$1")
work=$(realpath -- "$2")
jobs=$3
obj=$work/obj
stage=$work/stage
target=x86_64-linux-musl
compiler_bin=$(dirname -- "${CC:?Missing target CC}")
sysroot=$(realpath -- "${FREEJ_MOZJS_SYSROOT:-$compiler_bin/../../$target}")
source "$recipe/mozjs-inputs.sh"
mozjs_target_zlib "$sysroot"
mkdir -- "$stage"
mkdir -p -- "$obj/tool-wrappers"
for tool in gcc g++; do
    printf '#!/bin/sh\nexec "%s/%s-%s" -static "$@"\n' "$compiler_bin" "$target" "$tool" > "$obj/tool-wrappers/$tool"
    chmod +x "$obj/tool-wrappers/$tool"
done
export CC="$obj/tool-wrappers/gcc" CXX="$obj/tool-wrappers/g++"
export AR="$compiler_bin/$target-ar" RANLIB="$compiler_bin/$target-ranlib"
export LDFLAGS=-static RUSTFLAGS='-C target-feature=+crt-static'
export CARGO_TARGET_X86_64_UNKNOWN_LINUX_MUSL_LINKER=$CC
export CARGO_NET_OFFLINE=true MACH_BUILD_PYTHON_NATIVE_PACKAGE_SOURCE=none
export PKG_CONFIG_PATH='' PKG_CONFIG_SYSROOT_DIR=''
export PKG_CONFIG_LIBDIR="$sysroot/lib/pkgconfig:$stage/lib/pkgconfig"
export CMAKE_TOOLCHAIN_FILE="$work/target-toolchain.cmake"
cat > "$CMAKE_TOOLCHAIN_FILE" <<EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER "$CC")
set(CMAKE_CXX_COMPILER "$CXX")
set(CMAKE_FIND_ROOT_PATH "$sysroot" "$stage")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
EOF
printf 'target-zlib-header=%s\ntarget-zlib-archive=%s\n' "$sysroot/include/zlib.h" "$sysroot/lib/libz.a"
pkg-config --cflags --libs zlib
configure=(--host="$("$HOST_CC" -dumpmachine)" --target="$target"
           --disable-bootstrap --disable-tests --disable-jemalloc
           --disable-debug-symbols --disable-shared-js --with-system-zlib)
if cache=$(command -v ccache); then
    configure+=("--with-ccache=$cache")
fi
cd -- "$obj"
"$source_dir/js/src/configure" "${configure[@]}"
make -j"$jobs"
rust_target=$(python3 -c 'import json; print(json.load(open("config.status.json"))["substs"]["RUST_TARGET"])')
[[ $rust_target == x86_64-unknown-linux-musl ]]
engine=mozjs-engine.a
archive=libmozjs-161.a
[[ ! -e $engine && ! -e $archive ]]
{
    printf 'create %s\naddlib js/src/build/libjs_static.a\n' "$engine"
    while IFS= read -r path || [[ -n $path ]]; do
        case "$path" in
            ../../../mozglue/interposers/*) ;;
            ../../../*.o) printf 'addmod %s\n' "${path#../../../}" ;;
        esac
    done < js/src/shell/js.list
    printf 'addlib %s/release/libjsrust.a\naddlib build/pure_virtual/libpure_virtual.a\nsave\nend\n' "$rust_target"
} > "$work/archive.mri"
"$AR" -M < "$work/archive.mri"
"$compiler_bin/$target-objcopy" --weaken-symbol=abort \
    --localize-symbol=getenv --localize-symbol=secure_getenv --localize-symbol=__secure_getenv \
    --localize-symbol=putenv --localize-symbol=setenv --localize-symbol=unsetenv --localize-symbol=clearenv \
    "$engine" "$archive"
install -Dm644 "$archive" "$stage/lib/$archive"
install -d "$stage/include/mozjs-161"
cp -aL dist/include/. "$stage/include/mozjs-161/"
install -Dm644 "$source_dir/sourcestamp.txt" "$stage/share/mozjs-161/sourcestamp.txt"
install -Dm644 "$source_dir/LICENSE" "$stage/share/licenses/mozjs/LICENSE"
install -Dm644 config.status.json "$stage/share/mozjs-161/config.status.json"
python3 "$recipe/mozjs-stage-provenance.py" "$source_dir" "$work" "$sysroot" "$compiler_bin"
