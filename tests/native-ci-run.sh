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
test_suite=${FREEJ_CI_TEST_SUITE:-full}
export LC_ALL=C
export CC="$gcc" CXX="$gxx" CFLAGS='-O2 -DNDEBUG' CXXFLAGS='-O2 -DNDEBUG'
export CPPFLAGS="-I$debian/include" LDFLAGS="-L$debian_lib"
export PKG_CONFIG_PATH="$work/sdl/sdk/lib/pkgconfig:$work/movie/sdk/lib/pkgconfig:$work/pipewire/sdk/lib/pkgconfig:$debian_lib/pkgconfig"
export LD_LIBRARY_PATH="$work/sdl/sdk/lib:$work/movie/sdk/lib:$work/pipewire/sdk/lib:$debian_lib"
export FREEJ_CI_JOBS="$jobs" FREEJ_BUILD_WORK="$build_work"
configure=("-DFREEJ_NATIVE_PROFILE=$profile"
           "-DFREEJ_MOZJS_OBJDIR=$work/mozjs/obj"
           "-DFREEJ_FREI0R_BUNDLE=$effects"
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
    configure+=("-DFREEJ_NATIVE_SDK=$native")
else
    configure+=("-DFREEJ_MOVIE_RUNTIME_SDK=$work/movie/sdk")
    if [[ -n $extra_pkg_config_path ]]; then
        PKG_CONFIG_PATH="$PKG_CONFIG_PATH:$extra_pkg_config_path"
    fi
fi

{
    printf 'profile=%s\n' "$profile"
    printf 'test_suite=%s\n' "$test_suite"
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
    local flags
    flags=$(PKG_CONFIG_PATH="$stage/lib/pkgconfig:$PKG_CONFIG_PATH" pkg-config --cflags freej)
    read -r -a engine_cflags <<< "$flags"
    "$ccache_bin" "$gxx" -std=c++20 -Wall -Wextra -Werror -fPIC \
        -isystem "$stage/include/freej/mozjs" "${engine_cflags[@]}" \
        -c tests/show-replay/observe.cpp -o "$build_work/observe.o"
    "$gxx" -shared "$build_work/observe.o" -o "$build_work/observe.so" -ldl
    LD_LIBRARY_PATH="$stage/lib:$LD_LIBRARY_PATH" python3 tests/native-ci-coverage.py compatibility \
        --freej "$stage/bin/freej" --observer "$build_work/observe.so" --plugin "$effects/modules/brightness.so" \
        --pulse "$build_work/pulse" --pipewire "$pipewire" --output "$out"
    python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["canonical"])' \
        "$out/replay/video-a/observations.json" > "$out/canonical-frames.txt"
    if [[ $pass == "${passes[0]}" ]]; then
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

installed_factory() (
    export PKG_CONFIG_PATH="$stage/lib/pkgconfig:$PKG_CONFIG_PATH"
    local cflags libs
    pkg-config --cflags --libs freej > "$out/consumer-pkg-config.txt"
    pkg-config --static --cflags --libs freej > "$out/consumer-pkg-config-static.txt"
    # Both queries must advertise the same complete link for the selected
    # profile. In particular the static profile never relies on --static.
    cmp -- "$out/consumer-pkg-config.txt" "$out/consumer-pkg-config-static.txt"
    cflags=$(pkg-config --cflags freej)
    libs=$(pkg-config --libs freej)
    read -r -a engine_cflags <<< "$cflags"
    read -r -a engine_libs <<< "$libs"
    "$ccache_bin" "$gxx" -std=c++20 -DNDEBUG "${engine_cflags[@]}" -c tests/native-profile-factory.cpp \
        -o "$build_work/factory.o"
    "$gxx" "$build_work/factory.o" "-Wl,-Map=$out/factory.map" \
        "${engine_libs[@]}" -o "$build_work/factory"
    readelf -lW -dW "$build_work/factory" > "$out/factory.elf.txt"
)

static_show() (
    "$ccache_bin" "$gcc" -static -c tests/native-profile-sandbox.c -o "$build_work/sandbox.o"
    "$gcc" -static "$build_work/sandbox.o" -o "$build_work/sandbox"
    python3 tests/native-profile-runtime.py "$out/runtime" --discard-runtime-copies \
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

modern_show() (
    mkdir -- "$out/modern-show"
    cd -- "$out/modern-show"
    status=0
    HOME="$PWD" SDL_VIDEODRIVER=dummy timeout 15 "$stage/bin/freej" -c -D 1 -s 80x60 \
        -j "$stage/share/doc/freej/scripts/javascript/examples/modern-show.js" \
        > "$out/modern-show.log" 2>&1 || status=$?
    test "$status" -eq 1
    grep -F 'Modern show rendered 24 frames' "$out/modern-show.log"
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
warm_cache=${FREEJ_CI_PROJECT_CACHE:-$work/warm-ccache}
case ${FREEJ_CI_CACHE_TRIALS:-cold-warm} in
    cold-warm)
        passes=(cold warm)
        mkdir -- "$cold_cache"
        ;;
    warm) passes=(warm) ;;
    *)
        echo 'FREEJ_CI_CACHE_TRIALS must be cold-warm or warm.' >&2
        exit 2
        ;;
esac
mkdir -p -- "$warm_cache"
export CCACHE_COMPILERCHECK=content CCACHE_BASEDIR="$build_work"
for pass in "${passes[@]}"; do
    if [[ $pass == cold ]]; then
        export CCACHE_DIR="$cold_cache"
    else
        export CCACHE_DIR="$warm_cache"
    fi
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
    cp -a -- "$build/tests/edit-verify-evidence" "$out/"
    python3 - "$out/test-suite.xml" "$test_suite" <<'PY' | tee "$out/checks.txt"
import sys
import xml.etree.ElementTree as ET

tests = ET.parse(sys.argv[1]).getroot().findall("testcase")
names = {test.get("name") for test in tests}
if "edit-verify" not in names or ("edit-demo" in names) != (sys.argv[2] == "full"):
    raise SystemExit(f"Unexpected editor tests for the {sys.argv[2]} CTest suite")
playback = {"edit-play", "edit-play-portrait", "edit-play-layouts", "edit-play-notes",
            "edit-play-note-return", "edit-play-approval", "edit-review-identity",
            "edit-play-long", "edit-composite-fade", "edit-dialogue", "edit-keynote-handoff"}
if sys.argv[2] == "full" and playback - names:
    raise SystemExit(f"Full CTest suite requires {', '.join(sorted(playback - names))} (Xvfb and libXtst)")
for test in tests:
    result = test.get("status", "")
    print(f"{result} {test.get('name')}")
    if result != "run" or test.find("failure") is not None or test.find("skipped") is not None:
        raise SystemExit(f"CTest did not pass {test.get('name')}")
PY
    test -x "$stage/bin/freej"
    test "$(PKG_CONFIG_PATH=$stage/lib/pkgconfig pkg-config --variable=profile freej)" = "$profile"
    PKG_CONFIG_PATH=$stage/lib/pkgconfig pkg-config --variable=capabilities freej | tee "$out/capabilities.txt"
    test -s "$out/capabilities.txt"
    engine_version=$(PKG_CONFIG_PATH=$stage/lib/pkgconfig pkg-config --variable=spidermonkey_version freej)
    test -n "$engine_version"
    printf '%s\n' "$engine_version" > "$out/spidermonkey-version.txt"
    (
        cd -- "$stage"
        # Expand the versioned engine basename inside the installed prefix.
        if [[ $profile == static ]]; then
            sha256sum -- lib/freej-sdk/libmozjs-*-static.a lib/freej-sdk/libjsrust.a lib/freej-sdk/libpure_virtual.a
        else
            sha256sum -- lib/libmozjs-*.so
        fi
    ) > "$out/spidermonkey.sha256"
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
        readelf -dW "$stage/lib/libfreej.so" "$stage/lib/libmozjs-"*.so > "$out/shared-sdk.elf.txt"
        grep -Eq 'SONAME.*\[libfreej\.so\.1\]' "$out/shared-sdk.elf.txt"
        mozjs_loaded=$(awk '$1 ~ /^libmozjs-[0-9]+\.so$/ && $2 == "=>" { print $3 }' "$out/freej.ldd.txt")
        test "$(realpath -- "$mozjs_loaded")" = "$(realpath -- "$stage/lib/libmozjs-"*.so)"
        for library in avcodec avformat avutil swscale swresample avfilter; do
            movie_loaded=$(awk -v prefix="lib$library.so." 'index($1,prefix)==1 && $2=="=>" {print $3}' "$out/freej.ldd.txt")
            test "$(realpath -- "$movie_loaded")" = "$(realpath -- "$stage/lib/${movie_loaded##*/}")"
            cmp -- "$movie_loaded" "$work/movie/sdk/lib/${movie_loaded##*/}"
        done
        grep -Fq "Library runpath: [\$ORIGIN/../lib]" "$out/freej.elf.txt"
        grep -Fq "Library runpath: [\$ORIGIN]" "$out/shared-sdk.elf.txt"
        grep -Eq '^libpipewire-0\.3\.so\.0[[:space:]]' \
            < <(sed 's/^[[:space:]]*//' "$out/freej.ldd.txt")
        if grep -Eq 'not found|libjack[[:alnum:]_-]*\.so' "$out/freej.ldd.txt"; then
            cat -- "$out/freej.ldd.txt" >&2
            exit 1
        fi
    fi
    bash tests/check-dialogue-profile.sh "$profile" "$work/movie" "$stage" "$build" "$out"
    echo 'CLI built, staged and passed link audits.' > "$out/compile-outcome.txt"
    read -r -a pipewire_cflags <<< "$(pkg-config --cflags libpipewire-0.3)"
    read -r -a pipewire_libs <<< "$(pkg-config --libs libpipewire-0.3)"
    "$ccache_bin" "$gxx" -std=c++11 -Wall -Wextra -Werror -pthread \
        "${pipewire_cflags[@]}" -c tests/show-replay/pulse.cpp -o "$build_work/pulse.o"
    "$gxx" -pthread "$build_work/pulse.o" "${pipewire_libs[@]}" -o "$build_work/pulse"
    viewport_startup_error
    modern_show
    effect_parity 2>&1 | tee "$out/frei0r-parity.log"
    installed_factory
    if [[ $profile == static ]]; then
        cp -- "$build_work/build/src/freej.map" "$out/freej.map"
        grep -Fq 'libpipewire-0.3.a' "$out/freej.map"
        if grep -Eq 'libjack[[:alnum:]_-]*\.a' "$out/freej.map"; then
            echo 'freej unexpectedly links a JACK archive' >&2
            exit 1
        fi
        static_show 2>&1 | tee "$out/show.log"
    else
        LD_LIBRARY_PATH="$stage/lib:$LD_LIBRARY_PATH" SDL_VIDEODRIVER=dummy \
            "$build_work/factory" | tee "$out/factory.log"
        compatibility_show 2>&1 | tee "$out/show.log"
    fi
    grep -E '^[0-9]+ executed, 0 failed, 0 skipped$' "$out/show.log" | tee -a "$out/checks.txt"
    python3 tests/native-ci-coverage.py report "$profile" "$out" | tee "$out/coverage.md"
    ccache --print-stats > "$out/ccache.tsv"
    ccache --show-stats | tee "$out/ccache.txt"
    if [[ $pass == cold ]]; then
        # Preserve the first trial, then rebuild from an empty install prefix at the same path.
        mv -- "$build_work" "$work/cold-build"
        cp -a --update=none -- "$cold_cache/." "$warm_cache/"
    fi
done

if [[ ${passes[0]} == cold ]]; then
    for metric in capabilities.txt checks.txt coverage.md frei0r-frames.bin spidermonkey-version.txt spidermonkey.sha256; do
        cmp "$evidence/cold/$metric" "$evidence/warm/$metric"
    done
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
fi

tar -C "$stage" -czf "$evidence/stage.tar.gz" .
cp -- tests/*sdk.lock tests/native-linux-archives.lock tests/native-ci.lock \
    tests/mozjs-probe/engine.lock "$evidence/"
(
    cd -- "$evidence"
    find . -type f ! -path './SHA256SUMS' -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS
)
