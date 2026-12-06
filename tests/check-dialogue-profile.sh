#!/usr/bin/env bash
set -euo pipefail

profile=$1
movie=$2
stage=$3
build=$4
out=$5
cli="$stage/bin/freej"
if [[ $profile == static ]]; then
    readelf -dW -lW "$cli" > "$out/limiter-elf.txt"
    if grep -Eq '^[[:space:]]+INTERP[[:space:]]|\(NEEDED\)' "$out/limiter-elf.txt"; then
        exit 1
    fi
    grep -F "$movie/sdk/lib/libavfilter.a(af_alimiter.o)" "$build/src/freej.map" > "$out/limiter-link.txt"
    cmp -- "$movie/sdk/lib/libavfilter.a" "$stage/lib/freej-sdk/libavfilter.a"
    "${CC:-cc}" -static "$(dirname -- "$0")/native-profile-sandbox.c" -o "$out/limiter-sandbox"
    PATH=/no-runtime-tools "$out/limiter-sandbox" "$stage/bin" "$cli" edit capabilities --json > "$out/limiter.json"
else
    export LD_LIBRARY_PATH="$stage/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    ldd "$cli" > "$out/limiter-link.txt"
    provider=$(awk '$1 ~ /^libavfilter\.so\./ && $2=="=>" {print $3}' "$out/limiter-link.txt")
    test "$(realpath -- "$provider")" = "$(realpath -- "$stage/lib/${provider##*/}")"
    cmp -- "$provider" "$movie/sdk/lib/${provider##*/}"
    PATH=/no-runtime-tools "$cli" edit capabilities --json > "$out/limiter.json"
fi
python3 - "$out/limiter.json" "$profile" <<'PY'
import json
import sys

with open(sys.argv[1]) as source:
    report = json.load(source)
assert report["ok"] and report["profile"] == sys.argv[2]
assert report["delivery"]["ffmpeg"] == "7.1.5"
assert report["delivery"]["reference"]["available"]
assert report["delivery"]["webm-sdr"]["available"] == (sys.argv[2] == "compatibility")
assert report["dialogue_limiter"] == {
    "available": True, "filter": "alimiter", "libavfilter_version": (10 << 16) | (5 << 8) | 100,
    "options": "limit=0.79:level=false:latency=true:attack=5:release=50:asc=false",
}, report["dialogue_limiter"]
print("PASS installed stereo limiter impulse and EOF drain")
PY
