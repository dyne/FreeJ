#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 4 ]]; then
    echo 'Usage: freej-musl-build.sh NEW_WORK ENGINE_WORK TARGET_CC TARGET_CXX' >&2
    exit 2
fi
repo=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
work=$(realpath -m -- "$1")
engine=$(realpath -- "$2")
compiler_bin=$(dirname -- "$(realpath -- "$3")")
sdk=$(realpath -- "$compiler_bin/../..")
target=$sdk/x86_64-linux-musl
[[ $("$3" -dumpmachine) == x86_64-linux-musl && $("$4" -dumpmachine) == x86_64-linux-musl ]]
mkdir -- "$work"
cmake -S "$repo" -B "$work" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$sdk/gcc-musl/settings.cmake" \
    -DTOOLCHAIN_PREFIX="$sdk/gcc-musl" -DTARGET_PREFIX="$target" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DCMAKE_INSTALL_LIBDIR=lib -DFREEJ_BUILD_VERSION="${FREEJ_BUILD_VERSION:-}" \
    -DFREEJ_NATIVE_PROFILE=static -DFREEJ_MOZJS_STAGE="$engine/stage" \
    -DFREEJ_NATIVE_SDK="$target" -DFREEJ_FREI0R_BUNDLE="$target" \
    -DBUILD_TESTING=OFF
cmake --build "$work" --parallel "${FREEJ_CI_JOBS:-4}" --target freej
