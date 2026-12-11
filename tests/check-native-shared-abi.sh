#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 3 ]]; then
    echo "Usage: $0 STAGE SDK_CLIENT EVIDENCE_DIR" >&2
    exit 2
fi

stage=$1
client=$2
out=$3
soname=libfreej.so.2
old_library="$stage/lib/libfreej.so.1"
if [[ -e "$old_library" || -L "$old_library" ]]; then
    echo "Unexpected ABI 1 library in the fresh installation: $old_library" >&2
    exit 1
fi

test -f "$stage/lib/pkgconfig/freej.pc"
abi=$(PKG_CONFIG_PATH="$stage/lib/pkgconfig" pkg-config --variable=abi_version freej)
printf '%s\n' "$abi" > "$out/shared-abi-version.txt"
test "$abi" = 2

readelf -dW "$stage/lib/libfreej.so" > "$out/shared-abi-library.elf.txt"
grep -Eq '\(SONAME\).*\[libfreej\.so\.2\]$' "$out/shared-abi-library.elf.txt"
library=$(realpath -e -- "$stage/lib/$soname")
test "$(realpath -e -- "$stage/lib/libfreej.so")" = "$library"

for subject in cli client; do
    if [[ $subject == cli ]]; then
        executable="$stage/bin/freej"
        # The installed CLI locates its own library through its RUNPATH.
        loader_path=${LD_LIBRARY_PATH:-}
    else
        executable=$client
        # An independently linked client uses the installed SDK on its loader path.
        loader_path="$stage/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    fi
    elf="$out/shared-abi-$subject.elf.txt"
    loader="$out/shared-abi-$subject.ldd.txt"
    readelf -dW "$executable" > "$elf"
    grep -Eq '\(NEEDED\).*\[libfreej\.so\.2\]$' "$elf"
    if grep -Eq '\(NEEDED\).*\[libfreej\.so\.1\]$' "$elf"; then
        echo "Unexpected ABI 1 dependency in $executable" >&2
        exit 1
    fi
    LD_LIBRARY_PATH="$loader_path" ldd "$executable" > "$loader"
    loaded=$(awk -v soname="$soname" '$1 == soname && $2 == "=>" { print $3 }' "$loader")
    test "$(realpath -e -- "$loaded")" = "$library"
done

printf 'PASS installed %s and both staged loader resolutions\n' "$soname"
