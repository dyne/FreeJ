#!/bin/sh
set -eu

test_suite=${FREEJ_CI_TEST_SUITE:-full}
case "$test_suite" in
    full|standard) ;;
    *)
        printf 'Invalid FREEJ_CI_TEST_SUITE: %s (expected full or standard)\n' "$test_suite" >&2
        exit 2
        ;;
esac

# Build a disposable copy of this checkout, including unignored local files.
repo=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
if test -n "${FREEJ_BUILD_WORK:-}"; then
    # An explicit, new path lets cache trials use identical build inputs.
    mkdir -- "$FREEJ_BUILD_WORK"
    work=$(CDPATH='' cd -- "$FREEJ_BUILD_WORK" && pwd -P)
else
    work=$(mktemp -d "${TMPDIR:-/tmp}/freejbuild.XXXXXXXXXX")
fi
printf 'Build artifacts and logs: %s\n' "$work"

source=$work/source
build=$work/build
prefix=$work/install
stage=$work/stage
mkdir "$source" "$build" "$prefix" "$stage"
git -C "$repo" archive --format=tar HEAD > "$work/source.tar"
git -C "$repo" diff --binary HEAD -- > "$work/source.diff"
git -C "$repo" ls-files --others --exclude-standard -z > "$work/source-untracked"
tar -xf "$work/source.tar" -C "$source"
if test -s "$work/source.diff"; then
    (cd "$source" && git apply "$work/source.diff")
fi
if test -s "$work/source-untracked"; then
    tar -C "$repo" --null -T "$work/source-untracked" -cf "$work/source-untracked.tar"
    tar -xf "$work/source-untracked.tar" -C "$source"
fi

cmp "$repo/INSTALL" "$source/INSTALL"
if test -n "${FREEJ_BUILD_VERSION:-}"; then
    printf '%s\n' "$FREEJ_BUILD_VERSION" | grep -Exq '[0-9]+\.[0-9]+\.[0-9]+'
    printf '%s\n' "$FREEJ_BUILD_VERSION" > "$source/VERSION"
    sed -i "s/^Version:.*/Version: $FREEJ_BUILD_VERSION/" "$source/freej.spec"
fi
cmake -S "$source" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
    -DFREEJ_WITH_CPU_ACCEL=OFF "$@"
cmake --build "$build" --parallel "${FREEJ_CI_JOBS:-4}"
set --
if [ "$test_suite" = standard ]; then
    set -- -LE '^nightly$'
fi
ctest --test-dir "$build" "$@" --no-tests=error --output-on-failure --output-junit "$build/tests/test-suite.xml"
cmake --install "$build"
DESTDIR="$stage" cmake --install "$build"

version=$(sed -n 's/^Version: //p' "$build/freej.pc")
test "$version" = "${FREEJ_BUILD_VERSION:-$version}"
printf 'Installed prefix: %s\nStaged prefix: %s\n' "$prefix" "$stage$prefix"
if [ "${FREEJ_BUILD_DIST:-1}" = 1 ]; then
    dist=$work/dist
    archive="$work/freej-$version.tar.gz"
    mkdir "$dist"
    tar -C "$work" --transform "s,^source,freej-$version," -czf "$archive" source
    tar -xzf "$archive" -C "$dist"
    cmp "$repo/INSTALL" "$dist/freej-$version/INSTALL"
    printf 'Distribution: %s\n' "$archive"
fi
