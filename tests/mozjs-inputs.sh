#!/usr/bin/env bash
# Shared by the build recipe and its input-validation tests. No work on source.
mozjs_inputs() {
    local lock=$1 profile=$2 destination=$3 cache=$4 digest url name input
    while read -r digest url; do
        [[ -n $digest && $digest != \#* ]] || continue
        [[ $url != *-unknown-linux-musl.tar.xz || $profile == musl ]] || continue
        name=${url##*/}
        if [[ -n $cache && -f $cache/$name ]]; then
            input=$cache/$name
            printf 'input cache-hit %s\n' "$name"
        else
            input=$destination/$name.download
            printf 'input cache-miss %s\n' "$name"
            curl --fail --silent --show-error --location --retry 3 --connect-timeout 10 --max-time 1800 \
                --output "$input" "$url" || return
        fi
        printf '%s  %s\n' "$digest" "$input" | sha256sum --check || return
        if [[ $input == "$destination/$name.download" ]]; then
            mv -- "$input" "$destination/$name" || return
        else
            cp -- "$input" "$destination/$name" || return
        fi
    done < "$lock"
}

mozjs_source_stamp() {
    local lock=$1 source=$2 expected actual
    expected=$(sed -n 's/^# Release archive sourcestamp: \([0-9a-f]*\).*/\1/p' "$lock")
    actual=$(tail -n 1 "$source/sourcestamp.txt") || return
    actual=${actual##*/}
    if [[ ! $expected =~ ^[0-9a-f]{40}$ || $actual != "$expected" ]]; then
        printf 'Release source stamp mismatch: expected %s, found %s\n' "$expected" "$actual" >&2
        return 1
    fi
    printf 'source-stamp=%s\n' "$actual"
}

mozjs_target_zlib() {
    local sysroot=$1
    if [[ ! -f $sysroot/include/zlib.h || ! -f $sysroot/lib/libz.a || ! -f $sysroot/lib/pkgconfig/zlib.pc ]]; then
        printf 'Missing target zlib in %s (host fallback prohibited)\n' "$sysroot" >&2
        return 1
    fi
}
