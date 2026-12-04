#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 3 ]]; then
    echo "Usage: $0 MOZJS_OBJDIR STATIC_SDK NEW_PROBE_DIR" >&2
    exit 2
fi

probe=$(cd -- "$(dirname -- "$0")" && pwd -P)
engine=$(realpath -- "$1")
static_sdk=$(realpath -- "$2")
work=$(realpath -m -- "$3")
cc=${CC:?Set CC to the compiler used to build the engine}
cxx=${CXX:?Set CXX to the compiler used to build the engine}

cache=()
if command -v ccache >/dev/null; then
    cache=(ccache)
fi

shared_lib="$engine/dist/bin/libmozjs-161.so"
engine_archive="$engine/js/src/build/libjs_static.a"
support_archives=(
    "$engine/x86_64-unknown-linux-gnu/release/libjsrust.a"
    "$engine/build/pure_virtual/libpure_virtual.a"
    "$static_sdk/archives/debian/usr/lib/x86_64-linux-gnu/libz.a"
)
for file in "$shared_lib" "$engine_archive" "${support_archives[@]}"; do
    if [[ ! -f $file ]]; then
        printf 'Missing engine or SDK artifact: %s\n' "$file" >&2
        exit 1
    fi
done

mkdir -- "$work"
mkdir -- "$work/shared" "$work/static"
"${cache[@]}" "$cxx" -std=c++20 -O2 -Wall -Wextra -Werror -pthread -DXP_UNIX \
    -isystem "$engine/dist/include" -c "$probe/main.cpp" -o "$work/main.o"
"${cache[@]}" "$cc" -std=c17 -O2 -Wall -Wextra -Werror \
    -c "$probe/../native-profile-sandbox.c" -o "$work/sandbox.o"
"$cc" -static "$work/sandbox.o" -o "$work/sandbox"

shared="$work/shared/mozjs-probe"
static="$work/static/mozjs-probe"
static_archive="$work/libmozjs-161-static.a"
cp -- "$shared_lib" "$work/shared/"
"$cxx" -pthread "$work/main.o" -L"$work/shared" -lmozjs-161 \
    "-Wl,-rpath,\$ORIGIN" "-Wl,-Map=$work/shared.map" -o "$shared"
# Keep glibc's abort when its static archive also provides the abort lock.
objcopy --weaken-symbol=abort "$engine_archive" "$static_archive"
"$cxx" -static -pthread "$work/main.o" "-Wl,-Map=$work/static.map" \
    -Wl,--start-group "$static_archive" "${support_archives[@]}" \
    -Wl,--end-group -ldl -lm -o "$static"

readelf -lW "$shared" > "$work/shared.program-headers.txt"
readelf -dW "$shared" > "$work/shared.dynamic.txt"
readelf -lW "$static" > "$work/static.program-headers.txt"
readelf -dW "$static" > "$work/static.dynamic.txt"
grep -Eq '^[[:space:]]+INTERP[[:space:]]' "$work/shared.program-headers.txt"
grep -Eq '\(NEEDED\).*\[libmozjs-161\.so\]' "$work/shared.dynamic.txt"
if grep -Eq '^[[:space:]]+INTERP[[:space:]]|\(NEEDED\)' \
    "$work/static.program-headers.txt" "$work/static.dynamic.txt"; then
    echo 'The strict-static probe has dynamic linkage' >&2
    exit 1
fi
readelf -dW "$work/shared/libmozjs-161.so" > "$work/engine.dynamic.txt"
sha256sum -- "$shared_lib" "$engine_archive" "$static_archive" \
    "${support_archives[@]}" "$shared" "$static" > "$work/SHA256SUMS"

cp -- "$probe"/{smoke,compile-throws,compile-invalid}.js "$work/static/"
for shape in shared static; do
    printf 'Running %s probe\n' "$shape"
    run=(env -i LC_ALL=C TZ=UTC timeout 20 "$shared")
    scripts="$probe"
    if [[ $shape == static ]]; then
        run=(env -i LC_ALL=C TZ=UTC timeout 20 "$work/sandbox" "$work/static" "$static")
        scripts="$work/static"
    fi

    "${run[@]}" "$scripts/smoke.js"
    "${run[@]}" --ownership
    "${run[@]}" --scheduling
    "${run[@]}" --compile-only "$scripts/compile-throws.js"
    status=0
    "${run[@]}" --compile-only "$scripts/compile-invalid.js" \
        > "$work/$shape-invalid.stdout" 2> "$work/$shape-invalid.stderr" || status=$?
    if [[ $status != 1 ]] || ! grep -Fq 'compile-invalid.js:1:' "$work/$shape-invalid.stderr" ||
        ! grep -Fq 'SyntaxError:' "$work/$shape-invalid.stderr"; then
        printf 'Expected a named syntax error from the %s probe, exit status %s\n' "$shape" "$status" >&2
        cat -- "$work/$shape-invalid.stderr" >&2
        exit 1
    fi
    printf 'PASS compile-only rejects malformed source\n'
done
