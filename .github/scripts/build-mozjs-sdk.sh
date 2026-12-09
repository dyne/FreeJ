#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 1 ]]; then
    echo 'Usage: build-mozjs-sdk.sh NEW_ENGINE_WORK' >&2
    exit 2
fi
repo=$(cd -- "$(dirname -- "$0")/../.." && pwd -P)
host=$(mktemp -d "${TMPDIR:-/tmp}/freej-mozjs-host.XXXXXXXX")
trap 'rm -rf -- "$host"' EXIT
export FREEJ_MOZJS_PROFILE=musl
bash "$repo/tests/test-mozjs-inputs.sh"
python3 "$repo/tests/legacy-linux-sdk.py" "$host/sdk" --skip-historical-media
bash "$repo/tests/mozjs-linux-sdk.sh" "$1" "$host/sdk/gcc12"
python3 "$repo/tests/test-mozjs-musl.py" "$1"

if [[ -n ${FREEJ_MOZJS_DOWNLOAD_CACHE:-} ]]; then
    mkdir -p -- "$FREEJ_MOZJS_DOWNLOAD_CACHE"
    cp -- "$1/inputs/"* "$FREEJ_MOZJS_DOWNLOAD_CACHE/"
fi
