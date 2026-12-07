#!/usr/bin/env bash
set -euo pipefail
recipe=$(cd -- "$(dirname -- "$0")" && pwd -P)
source "$recipe/mozjs-inputs.sh"
fixture=$(mktemp -d)
trap 'rm -rf -- "$fixture"' EXIT
mkdir "$fixture/cache" "$fixture/hit" "$fixture/miss" "$fixture/corrupt" "$fixture/source" "$fixture/gnu" "$fixture/musl"
printf 'verified fixture\n' > "$fixture/cache/input.tar.xz"
digest=$(sha256sum "$fixture/cache/input.tar.xz")
printf '%s file://%s/cache/input.tar.xz\n' "${digest%% *}" "$fixture" > "$fixture/lock"
mozjs_inputs "$fixture/lock" gnu "$fixture/hit" "$fixture/cache"
cmp "$fixture/cache/input.tar.xz" "$fixture/hit/input.tar.xz"
mozjs_inputs "$fixture/lock" gnu "$fixture/miss" ''
cmp "$fixture/cache/input.tar.xz" "$fixture/miss/input.tar.xz"
printf 'corrupt\n' > "$fixture/cache/input.tar.xz"
if mozjs_inputs "$fixture/lock" gnu "$fixture/corrupt" "$fixture/cache"; then
    echo 'Corrupt cache was accepted' >&2; exit 1
fi
[[ ! -e $fixture/corrupt/input.tar.xz ]]
stamp=7a5e357cc05ed44e67d9b67ab2b68a53af1df835
printf '# Release archive sourcestamp: %s (Mercurial)\n' "$stamp" >> "$fixture/lock"
printf 'release\nhttps://hg.mozilla.org/releases/mozilla-release/rev/%s\n' "$stamp" > "$fixture/source/sourcestamp.txt"
mozjs_source_stamp "$fixture/lock" "$fixture/source"
printf 'release\nwrong\n' > "$fixture/source/sourcestamp.txt"
if mozjs_source_stamp "$fixture/lock" "$fixture/source"; then
    echo 'Mismatched stamp was accepted' >&2; exit 1
fi
printf 'target std fixture\n' > "$fixture/cache/rust-std-1.95.0-x86_64-unknown-linux-musl.tar.xz"
digest=$(sha256sum "$fixture/cache/rust-std-1.95.0-x86_64-unknown-linux-musl.tar.xz")
printf '%s file://%s/cache/rust-std-1.95.0-x86_64-unknown-linux-musl.tar.xz\n' "${digest%% *}" "$fixture" > "$fixture/target.lock"
mozjs_inputs "$fixture/target.lock" gnu "$fixture/gnu" "$fixture/cache"
[[ ! -e $fixture/gnu/rust-std-1.95.0-x86_64-unknown-linux-musl.tar.xz ]]
mozjs_inputs "$fixture/target.lock" musl "$fixture/musl" "$fixture/cache"
cmp "$fixture/cache/rust-std-1.95.0-x86_64-unknown-linux-musl.tar.xz" "$fixture/musl/rust-std-1.95.0-x86_64-unknown-linux-musl.tar.xz"
echo 'mozjs inputs: 6 checks passed (cache hit, cache miss, corrupt cache, source stamp, GNU selection, musl selection)'
