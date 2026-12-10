#!/usr/bin/env bash
# Build the CPU-only dependencies used by the target frei0r bundle.
set -euo pipefail

[[ $# == 2 ]] || { echo "Usage: $0 WASI_SDK NEW_WORK_DIRECTORY" >&2; exit 2; }
tests=$(cd -- "$(dirname -- "$0")" && pwd -P)
source "$tests/mozjs-inputs.sh"
sdk=$(realpath -- "$1")
work=$(realpath -m -- "$2")
jobs=${FREEJ_CI_JOBS:-4}

mkdir -- "$work"
mkdir -- "$work"/{inputs,pixman,cairo,gavl,gavl-build}
mozjs_inputs "$tests/wasi-graphics.lock" gnu "$work/inputs" "${FREEJ_MOZJS_DOWNLOAD_CACHE:-}"
for package in pixman cairo gavl; do
    tar -xf "$work"/inputs/"$package"-*.tar.* -C "$work/$package" --strip-components=1
done
prefix=$work/install
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
cat > "$work/graphics.ini" <<MESON
[binaries]
c = '$sdk/bin/clang'
cpp = '$sdk/bin/clang++'
ar = '$sdk/bin/llvm-ar'
strip = '$sdk/bin/llvm-strip'
pkg-config = 'pkg-config'

[host_machine]
system = 'wasi'
cpu_family = 'wasm32'
cpu = 'wasm32'
endian = 'little'

[properties]
needs_exe_wrapper = true
pkg_config_libdir = ['$prefix/lib/pkgconfig']

[built-in options]
c_args = ['-D_WASI_EMULATED_GETPID', '-D_WASI_EMULATED_SIGNAL', '-D_WASI_EMULATED_MMAN']
c_link_args = ['-lwasi-emulated-getpid', '-lwasi-emulated-signal', '-lwasi-emulated-mman']
MESON

meson_target=(--cross-file "$work/graphics.ini" --prefix "$prefix" --libdir lib --default-library static -Dtests=disabled)
meson setup "$work/pixman-build" "$work/pixman" "${meson_target[@]}" -Ddemos=disabled
meson compile -C "$work/pixman-build" -j "$jobs"
meson install -C "$work/pixman-build" --no-rebuild

python3 "$tests/wasi-graphics-patches.py" "$work/cairo" "$work/gavl"
# Cairo's scan converters use setjmp. Use the standardized Wasm exception
# instructions so current WASI runtimes can validate the linked module.
meson setup "$work/cairo-build" "$work/cairo" "${meson_target[@]}" --auto-features disabled \
    "-Dc_args=['-DCAIRO_NO_MUTEX=1','-D_WASI_EMULATED_GETPID','-D_WASI_EMULATED_SIGNAL','-D_WASI_EMULATED_MMAN','-fwasm-exceptions','-mllvm','-wasm-enable-sjlj','-mllvm','-wasm-use-legacy-eh=false']" \
    "-Dc_link_args=['-lwasi-emulated-getpid','-lwasi-emulated-signal','-lwasi-emulated-mman','-fwasm-exceptions']"
meson compile -C "$work/cairo-build" -j "$jobs"
meson install -C "$work/cairo-build" --no-rebuild

# The old release's config.sub predates WASI. Build the library and headers
# directly, since the upstream benchmark tool requires the POSIX system call.
cp -- /usr/share/misc/config.sub "$work/gavl/config.sub"
(
    cd -- "$work/gavl-build"
    CC="$sdk/bin/clang" CXX="$sdk/bin/clang++" AR="$sdk/bin/llvm-ar" \
        RANLIB="$sdk/bin/llvm-ranlib" NM="$sdk/bin/llvm-nm" \
        CFLAGS='-Wno-error=implicit-int -Wno-error=incompatible-function-pointer-types -D_WASI_EMULATED_PROCESS_CLOCKS' \
        "$work/gavl/configure" --host=wasm32-unknown-wasi --prefix="$prefix" \
        --disable-shared --enable-static --disable-cpu-clip --without-doxygen
    make -C gavl -j"$jobs" install
    make -C include install
    install -m 644 gavl.pc "$prefix/lib/pkgconfig/"
)
