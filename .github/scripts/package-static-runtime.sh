#!/usr/bin/env bash
set -euo pipefail

version=${1:?expected release version}
stage=${2:?expected staged install prefix}
packages=${3:?expected output directory}
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]

docs=$stage/share/doc/freej
pc=$stage/lib/pkgconfig/freej.pc
grep -Fxq 'profile=static' "$pc"
grep -Fxq "Version: $version" "$pc"

work=$(mktemp -d)
trap 'rm -r -- "$work"' EXIT
runtime=$work/freej
mkdir -p -- "$runtime/bin" "$runtime/examples" "$runtime/licenses/spidermonkey" "$runtime/provenance/frei0r"
install -m 755 -- "$stage/bin/freej" "$runtime/bin/freej"
reported_version=$("$runtime/bin/freej" -v 2>&1)
grep -Fq "freej version $version   " <<< "$reported_version"
printf '%s\n' "$version" > "$runtime/VERSION"

cp -a -- "$docs/scripts/javascript/examples" "$runtime/examples/javascript"
cp -a -- "$docs/scripts/javascript/lib" "$runtime/examples/lib"
cp -a -- "$docs/editor/demo" "$runtime/examples/interview"
cp -a -- "$docs/editor/layouts" "$runtime/examples/layouts"
cp -a -- "$docs/editor/transitions" "$runtime/examples/transitions"
cp -a -- "$docs/examples/svg" "$runtime/examples/svg"
cp -- "$docs/"{editing-guide,scripting-picture,scripting-recipes}.md "$runtime/examples/"
# Share the bundled font bytes across the two self-contained example folders.
ln -f -- "$runtime/examples/interview/DejaVuSans.ttf" "$runtime/examples/layouts/DejaVuSans.ttf"
mkdir -p -- "$runtime/.agents/skills"
cp -a -- "$docs/skills/freej" "$runtime/.agents/skills/"
cp -- "$docs/frei0r/"{plugins,manifest,provenance,omissions}.json "$runtime/provenance/frei0r/"
if [[ -d $docs/spidermonkey/provenance ]]; then
    cp -a -- "$docs/spidermonkey/provenance" "$runtime/provenance/spidermonkey"
fi
cp -a -- "$docs/btrack" "$docs/clay" "$docs/mini-yaml" "$runtime/licenses/"
if [[ -d $docs/lunasvg ]]; then
    cp -a -- "$docs/lunasvg" "$runtime/licenses/"
fi
for notice in pdf ray threepp; do
    if [[ -d $docs/$notice ]]; then
        cp -a -- "$docs/$notice" "$runtime/licenses/"
    fi
done
cp -- "$docs/COPYING" "$runtime/licenses/"
cp -a -- "$docs/spidermonkey/." "$runtime/licenses/spidermonkey/"
rm -rf -- "$runtime/licenses/spidermonkey/provenance"
if [[ -d $docs/frei0r/licenses ]]; then
    cp -a -- "$docs/frei0r/licenses/." "$runtime/licenses/"
fi
rm -f -- "$runtime/licenses/spidermonkey/"{engine.lock,native-stack-static.patch,sourcestamp.txt}

archive=freej-linux-amd64-static.tar.gz
if grep -Eq '^capabilities=.*\bpdf\b' "$pc"; then
    archive=freej-linux-amd64-static-pdf.tar.gz
fi
tar -C "$work" -czf "$packages/$archive" freej
