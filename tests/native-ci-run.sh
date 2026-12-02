#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 3 || ! $1 =~ ^(compatibility|static)$ ]]; then
    echo 'Usage: native-ci-run.sh compatibility|static PREPARED_WORK NEW_EVIDENCE_DIR' >&2
    exit 2
fi
profile=$1
work=$(realpath -- "$2")
evidence=$(realpath -m -- "$3")
repo=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
cd -- "$repo"
mkdir -- "$evidence"

legacy=$work/legacy
multiarch=x86_64-linux-gnu
debian=$legacy/debian/usr
debian_lib=$debian/lib/$multiarch
native=$work/native
archives=$work/archives
effects=$work/effects
build_work=$work/trial
extra_pkg_config_path=${PKG_CONFIG_PATH:-}
ccache_bin=$(command -v ccache)
gcc=$legacy/gcc12/usr/bin/gcc-12
gxx=$legacy/gcc12/usr/bin/g++-12
jobs=${FREEJ_CI_JOBS:-4}
export LC_ALL=C
export CC="$gcc" CXX="$gxx" CFLAGS='-O2 -DNDEBUG' CXXFLAGS='-O2 -DNDEBUG'
export CPPFLAGS="-I$debian/include" LDFLAGS="-L$debian_lib"
export PKG_CONFIG_PATH="$work/sdl/sdk/lib/pkgconfig:$work/movie/sdk/lib/pkgconfig:$work/pipewire/sdk/lib/pkgconfig:$debian_lib/pkgconfig"
export LD_LIBRARY_PATH="$work/sdl/sdk/lib:$work/movie/sdk/lib:$work/pipewire/sdk/lib:$debian_lib"
export FREEJ_CI_JOBS="$jobs" FREEJ_BUILD_WORK="$build_work"
configure=("-DFREEJ_NATIVE_PROFILE=$profile"
           "-DCMAKE_C_COMPILER_LAUNCHER=$ccache_bin"
           "-DCMAKE_CXX_COMPILER_LAUNCHER=$ccache_bin")
if [[ $profile == static ]]; then
    archive_usr=$archives/debian/usr
    CPPFLAGS="$CPPFLAGS -I$archive_usr/include"
    PKG_CONFIG_PATH="$PKG_CONFIG_PATH:$archive_usr/lib/$multiarch/pkgconfig:$archive_usr/share/pkgconfig:$native/packages/usr/lib/$multiarch/pkgconfig"
    for modules in "$archives"/prefixes/*/lib/pkgconfig; do
        PKG_CONFIG_PATH="$PKG_CONFIG_PATH:$modules"
    done
    export PKG_CONFIG_LIBDIR="$work/no-host-pkgconfig"
    mkdir -p -- "$PKG_CONFIG_LIBDIR"
    configure+=("-DFREEJ_NATIVE_SDK=$native" "-DFREEJ_FREI0R_BUNDLE=$effects")
elif [[ -n $extra_pkg_config_path ]]; then
    PKG_CONFIG_PATH="$PKG_CONFIG_PATH:$extra_pkg_config_path"
fi

{
    printf 'profile=%s\n' "$profile"
    printf 'ref=%s\n' "${GITHUB_REF:-local}"
    printf 'checkout_sha=%s\n' "$(git rev-parse HEAD)"
    printf 'event_sha=%s\n' "${GITHUB_SHA:-local}"
    printf 'run_id=%s\nrun_attempt=%s\n' "${GITHUB_RUN_ID:-local}" "${GITHUB_RUN_ATTEMPT:-local}"
    printf 'configured_prefix=%s\n' "$build_work/install"
    printf 'started_at_utc=%s\n' "$(date -u +%FT%TZ)"
    "$gcc" --version
    uname -sm
} | tee "$evidence/identity.txt"

compatibility_show() (
    read -r -a pipewire_flags <<< "$(pkg-config --cflags libpipewire-0.3)"
    read -r -a sdl_flags <<< "$(pkg-config --cflags sdl3)"
    "$ccache_bin" "$gxx" -std=c++11 -Wall -Wextra -Werror -fPIC -isystem src/include \
        -isystem "$build_work/build" -isystem lib/javascript \
        -isystem "$build_work/build/lib/javascript" -isystem "$debian/include" \
        "${sdl_flags[@]}" "${pipewire_flags[@]}" -c tests/show-replay/observe.cpp -o "$build_work/observe.o"
    "$gxx" -shared "$build_work/observe.o" -o "$build_work/observe.so" -ldl
    LD_LIBRARY_PATH="$stage/lib:$LD_LIBRARY_PATH" python3 tests/native-ci-coverage.py compatibility \
        --freej "$stage/bin/freej" --observer "$build_work/observe.so" --plugin "$effects/modules/brightness.so" \
        --pulse "$build_work/pulse" --pipewire "$pipewire" --output "$out"
    python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["canonical"])' \
        "$out/replay/video-a/observations.json" > "$out/canonical-frames.txt"
    if [[ $pass == cold ]]; then
        replay=(env "LD_LIBRARY_PATH=$stage/lib:$LD_LIBRARY_PATH"
                python3 tests/show-replay/replay.py --freej "$stage/bin/freej"
                --observer "$build_work/observe.so" --plugin "$effects/modules/brightness.so" --case video)
        status=0
        "${replay[@]}" --output "$evidence/reordered" --expect-reversed-order \
            > "$evidence/reordered.log" 2>&1 || status=$?
        cat -- "$evidence/reordered.log"
        # A startup or setup failure cannot satisfy a pixel-mismatch control.
        test "$status" -eq 1
        grep -Fx 'FAIL video-a | video-a: reordered: settled RGB bytes differ' "$evidence/reordered.log"
        grep -Fx '1 executed, 1 failed, 0 skipped' "$evidence/reordered.log"
        printf 'PASS deliberate reorder mismatch reported with exit %s\n' "$status"
    fi
)

static_show() (
    read -r -a engine_cflags <<< "$(PKG_CONFIG_PATH=$prefix/lib/pkgconfig pkg-config --cflags freej)"
    read -r -a engine_libs <<< "$(PKG_CONFIG_PATH=$prefix/lib/pkgconfig pkg-config --libs freej)"
    "$ccache_bin" "$gxx" -DNDEBUG "${engine_cflags[@]}" -c tests/native-profile-factory.cpp \
        -o "$build_work/factory.o"
    "$gxx" "$build_work/factory.o" "-Wl,-Map=$out/factory.map" \
        "${engine_libs[@]}" -o "$build_work/factory"
    "$gcc" -static tests/native-profile-sandbox.c -o "$build_work/sandbox"
    python3 tests/native-profile-runtime.py "$out/runtime" \
        --sandbox "$build_work/sandbox" --strace "$native/packages/usr/bin/strace" \
        --pipewire "$pipewire" --freej "$stage/bin/freej" \
        --factory "$build_work/factory" --pulse "$build_work/pulse"
)

viewport_startup_error() (
    mkdir -- "$out/startup-home"
    status=0
    HOME="$out/startup-home" SDL_VIDEODRIVER=freej-invalid-driver \
        LD_LIBRARY_PATH="$stage/lib:$LD_LIBRARY_PATH" \
        timeout 8 "$stage/bin/freej" -c -D 1 > "$out/viewport-startup-error.log" 2>&1 || status=$?
    test "$status" -eq 1
    test "$(grep -c '^\[!\]' "$out/viewport-startup-error.log")" -eq 1
    grep -F "Can't initialize SDL viewport 'SDL' (400x300): freej-invalid-driver not available" \
        "$out/viewport-startup-error.log"
    ! grep -Eq '^\[F\]|screen SDL initialized' "$out/viewport-startup-error.log"
)

effect_parity() (
    home="$out/effect-home"
    mkdir -- "$home"
    if [[ $profile == compatibility ]]; then
        mkdir -p -- "$home/.freej/plugins"
        cp -- "$effects"/modules/*.so "$home/.freej/plugins/"
    fi
    HOME="$home" SDL_VIDEODRIVER=dummy "$build/tests/frei0r-host-test" --frames "$out/frei0r-frames.bin"
    test "$(wc -c < "$out/frei0r-frames.bin")" -eq "$((24 * 16 * 8 * 4))"
    sha256sum "$out/frei0r-frames.bin" | cut -d ' ' -f 1 > "$out/frei0r-frames.sha256"
)

# The fixtures start an isolated daemon using the same pinned PipeWire SDK.
pipewire=$work/pipewire/sdk/bin/pipewire
test -x "$pipewire"
cold_cache=$work/cold-ccache
mkdir -- "$cold_cache"
warm_cache=${FREEJ_CI_PROJECT_CACHE:-$cold_cache}
export CCACHE_DIR="$cold_cache" CCACHE_COMPILERCHECK=content CCACHE_BASEDIR="$build_work"
for pass in cold warm; do
    out=$evidence/$pass
    mkdir -- "$out"
    ccache --zero-stats
    printf 'Building %s with %s cache\n' "$profile" "$pass"
    status=0
    tests/freej-build-test.sh "${configure[@]}" 2>&1 | tee "$out/build.log" || status=$?
    prefix=$build_work/install
    stage=$build_work/stage$prefix
    build=$build_work/build
    for log in CMakeFiles/CMakeConfigureLog.yaml tests/test-suite.xml Testing/Temporary/LastTest.log; do
        if [[ -f "$build/$log" ]]; then
            cp -- "$build/$log" "$out/"
        fi
    done
    if [[ $status != 0 ]]; then
        exit "$status"
    fi
    python3 - "$out/test-suite.xml" <<'PY' | tee "$out/checks.txt"
import sys
import xml.etree.ElementTree as ET

tests = ET.parse(sys.argv[1]).getroot().findall("testcase")
if not tests:
    raise SystemExit("CTest executed no tests")
for test in tests:
    result = test.get("status", "")
    print(f"{result} {test.get('name')}")
    if result != "run" or test.find("failure") is not None or test.find("skipped") is not None:
        raise SystemExit(f"CTest did not pass {test.get('name')}")
PY
    test -x "$stage/bin/freej"
    test "$(PKG_CONFIG_PATH=$prefix/lib/pkgconfig pkg-config --variable=profile freej)" = "$profile"
    PKG_CONFIG_PATH=$prefix/lib/pkgconfig pkg-config --variable=capabilities freej | tee "$out/capabilities.txt"
    test -s "$out/capabilities.txt"
    (cd -- "$stage" && sha256sum bin/freej) | tee "$out/binaries.sha256"
    readelf -lW -dW "$stage/bin/freej" > "$out/freej.elf.txt"
    if [[ $profile == static ]]; then
        if grep -Eq '^[[:space:]]+INTERP[[:space:]]|\(NEEDED\)' "$out/freej.elf.txt"; then
            echo 'freej unexpectedly has dynamic linkage' >&2
            exit 1
        fi
    else
        grep -q '(NEEDED)' "$out/freej.elf.txt"
        LD_LIBRARY_PATH="$stage/lib:$LD_LIBRARY_PATH" ldd "$stage/bin/freej" > "$out/freej.ldd.txt"
        grep -Eq '^libpipewire-0\.3\.so\.0[[:space:]]' \
            < <(sed 's/^[[:space:]]*//' "$out/freej.ldd.txt")
        if grep -Eq 'not found|libjack[[:alnum:]_-]*\.so' "$out/freej.ldd.txt"; then
            cat -- "$out/freej.ldd.txt" >&2
            exit 1
        fi
    fi
    echo 'CLI built, staged and passed link audits.' > "$out/compile-outcome.txt"
    read -r -a pipewire_flags <<< "$(pkg-config --cflags --libs libpipewire-0.3)"
    "$ccache_bin" "$gxx" -std=c++11 -Wall -Wextra -Werror -pthread \
        tests/show-replay/pulse.cpp "${pipewire_flags[@]}" -o "$build_work/pulse"
    viewport_startup_error
    effect_parity 2>&1 | tee "$out/frei0r-parity.log"
    if [[ $profile == static ]]; then
        cp -- "$build_work/build/src/freej.map" "$out/freej.map"
        grep -Fq 'libpipewire-0.3.a' "$out/freej.map"
        if grep -Eq 'libjack[[:alnum:]_-]*\.a' "$out/freej.map"; then
            echo 'freej unexpectedly links a JACK archive' >&2
            exit 1
        fi
        static_show 2>&1 | tee "$out/show.log"
    else
        compatibility_show 2>&1 | tee "$out/show.log"
    fi
    grep -E '^[0-9]+ executed, 0 failed, 0 skipped$' "$out/show.log" | tee -a "$out/checks.txt"
    python3 tests/native-ci-coverage.py report "$profile" "$out" | tee "$out/coverage.md"
    ccache --print-stats > "$out/ccache.tsv"
    ccache --show-stats | tee "$out/ccache.txt"
    if [[ $pass == cold ]]; then
        # Preserve the first trial, then rebuild from an empty install prefix at the same path.
        mv -- "$build_work" "$work/cold-build"
        if [[ $warm_cache != "$cold_cache" ]]; then
            mkdir -p -- "$warm_cache"
            cp -a --update=none -- "$cold_cache/." "$warm_cache/"
            export CCACHE_DIR="$warm_cache"
        fi
    fi
done

cmp "$evidence/cold/capabilities.txt" "$evidence/warm/capabilities.txt"
cmp "$evidence/cold/checks.txt" "$evidence/warm/checks.txt"
cmp "$evidence/cold/coverage.md" "$evidence/warm/coverage.md"
cmp "$evidence/cold/frei0r-frames.bin" "$evidence/warm/frei0r-frames.bin"
if [[ $profile == compatibility ]]; then
    cmp "$evidence/cold/canonical-frames.txt" "$evidence/warm/canonical-frames.txt"
fi
awk -F '\t' '
    $1 == "direct_cache_hit" || $1 == "preprocessed_cache_hit" {
        if (FILENAME == ARGV[1]) cold += $2
        else warm += $2
    }
    END {
        printf "Compiler cache hits: %d cold, %d warm\n", cold, warm
        exit !(warm > cold)
    }
' "$evidence/cold/ccache.tsv" "$evidence/warm/ccache.tsv" | tee "$evidence/cache-comparison.txt"
if cmp -s "$evidence/cold/binaries.sha256" "$evidence/warm/binaries.sha256"; then
    echo 'Staged CLI SHA-256 digests match'
else
    echo 'Staged CLI recorded different SHA-256 digests'
fi | tee -a "$evidence/cache-comparison.txt"
echo 'PASS cold/warm capabilities and test outcomes match' | tee -a "$evidence/cache-comparison.txt"

tar -C "$stage" -czf "$evidence/stage.tar.gz" .
cp -- tests/*sdk.lock tests/native-linux-archives.lock tests/native-ci.lock "$evidence/"
(
    cd -- "$evidence"
    find . -type f ! -path './SHA256SUMS' -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS
)
