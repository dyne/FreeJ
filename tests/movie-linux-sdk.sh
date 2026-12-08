#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 2 || ! $1 =~ ^(compatibility|static)$ ]]; then
    echo 'Usage: movie-linux-sdk.sh compatibility|static WORK' >&2
    exit 2
fi
work=$(realpath -m -- "$2")
recipe=$(cd -- "$(dirname -- "$0")" && pwd -P)
mkdir -- "$work"
cd -- "$work"
read -r checksum url < <(tail -n 1 "$recipe/movie-linux-sdk.lock")
archive=${FREEJ_MOVIE_SDK_TARBALL:-"$work/ffmpeg.tar.xz"}
if [[ ! -f $archive ]]; then
    curl --fail --silent --show-error --location --retry 3 --connect-timeout 10 --max-time 120 \
        --output "$archive" "$url"
fi
printf '%s  %s\n' "$checksum" "$archive" | sha256sum --check
mkdir source build
tar -xJf "$archive" --strip-components=1 -C source

compiler=${CC:-cc}
compile_cc=$compiler
compile_cxx=${CXX:-c++}
if cache=$(command -v ccache); then
    [[ $compile_cc == *ccache* ]] || compile_cc="$cache $compile_cc"
    [[ $compile_cxx == *ccache* ]] || compile_cxx="$cache $compile_cxx"
fi

linkage=(--enable-shared --disable-static)
delivery=()
if [[ $1 == static ]]; then
    linkage=(--enable-static --disable-shared)
else
    while read -r codec checksum url; do
        [[ -n $codec && $codec != '#'* ]] || continue
        archive="$work/$codec.tar.gz"
        case "$codec" in
            libvpx) archive=${FREEJ_VPX_SDK_TARBALL:-"$archive"} ;;
            opus) archive=${FREEJ_OPUS_SDK_TARBALL:-"$archive"} ;;
            *) echo "Unexpected WebM SDK input: $codec" >&2; exit 1 ;;
        esac
        if [[ ! -f $archive ]]; then
            curl --fail --silent --show-error --location --retry 3 --connect-timeout 10 --max-time 120 \
                --output "$archive" "$url"
        fi
        printf '%s  %s\n' "$checksum" "$archive" | sha256sum --check
        mkdir -- "$codec-source" "$codec-build"
        tar -xzf "$archive" --strip-components=1 -C "$codec-source"
        (
            cd "$codec-build"
            export CC="$compile_cc" CXX="$compile_cxx"
            if [[ $codec == libvpx ]]; then
                "../$codec-source/configure" --prefix="$work/webm" --target=generic-gnu \
                    --enable-pic --disable-shared --disable-vp8 --disable-vp9-decoder \
                    --disable-examples --disable-tools --disable-unit-tests --disable-docs
            else
                CFLAGS="${CFLAGS:--O2} -fPIC" "../$codec-source/configure" --prefix="$work/webm" \
                    --enable-static --disable-shared --disable-doc --disable-extra-programs
            fi
            make -j"${FREEJ_CI_JOBS:-4}"
            make install
        )
    done < "$recipe/webm-linux-sdk.lock"
    export PKG_CONFIG_PATH="$work/webm/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
    delivery=(--pkg-config-flags=--static --enable-libvpx --enable-libopus
              "--enable-encoder=libvpx_vp9,libopus" --enable-muxer=webm)
fi
cd build
../source/configure --prefix="$work/sdk" --enable-pic "${linkage[@]}" \
    "--cc=$compile_cc" "--ld=$compiler" \
    --disable-autodetect --disable-programs --disable-doc --disable-debug --disable-x86asm \
    --disable-encoders --disable-muxers --disable-avdevice --disable-postproc \
    --enable-avfilter --disable-filters --enable-filter=alimiter,aresample \
    --enable-encoder=ffv1,pcm_f32le --enable-muxer=matroska "${delivery[@]}"
make -j"${FREEJ_CI_JOBS:-4}"
make install
if [[ $1 == compatibility ]]; then
    notices="$work/sdk/share/freej-movie"
    mkdir -p -- "$notices"
    cp -- "$work/source/COPYING.LGPLv2.1" "$notices/FFmpeg-COPYING.LGPLv2.1"
    cp -- "$work/libvpx-source/LICENSE" "$notices/libvpx-LICENSE"
    cp -- "$work/libvpx-source/PATENTS" "$notices/libvpx-PATENTS"
    cp -- "$work/opus-source/COPYING" "$notices/opus-COPYING"
    cp -- "$recipe/movie-linux-sdk.lock" "$recipe/webm-linux-sdk.lock" "$notices/"
fi
