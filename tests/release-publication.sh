#!/usr/bin/env bash
# Exercise publishing and recovery against a disposable repository and a stub gh.
set -euo pipefail
scripts=$(realpath "$(dirname "$0")/../.github/scripts")
repo=$(realpath "$scripts/../..")
work=$(mktemp -d)
trap 'rm -r -- "$work"' EXIT
cd "$work"
git init -q
git -c user.name=test -c user.email=test@example.org commit -qm baseline --allow-empty
git tag v2.0.0
git -c user.name=test -c user.email=test@example.org commit -qm 'fix: preserve frames' --allow-empty
GITHUB_SHA=$(git rev-parse HEAD)
export GITHUB_SHA GITHUB_REPOSITORY=test/freej GITHUB_RUN_ID=123 GITHUB_SERVER_URL=https://github.com
mkdir -p packages bin stage/lib/pkgconfig stage/include stage/bin
export PATH="$work/bin:$PATH" FIXTURE="$work"

docs=stage/share/doc/freej
mkdir -p "$docs/scripts/javascript/"{examples,lib,tests} "$docs/editor/"{demo,layouts} "$docs/spidermonkey" "$docs/clay"
mkdir -p "$docs/frei0r/licenses/frei0r"
for name in plugins manifest provenance omissions; do
    printf '{}\n' > "$docs/frei0r/$name.json"
done
mkdir -p "$docs/editor/transitions"
mkdir -p "$docs/examples/svg"
cp "$repo/doc/editor-demo/svg/bolt-washer.js" "$repo/website/live/examples/bolt-washer.svg" "$docs/examples/svg/"
cp -a "$scripts/../../doc/editor-demo/transitions/." "$docs/editor/transitions/"
rm "$docs/editor/transitions/generate-assets.py"
cp "$scripts/../../doc/"{editing-guide,scripting-picture,scripting-recipes}.md "$docs/"
printf 'frei0r fixture notice\n' > "$docs/frei0r/licenses/frei0r/COPYING"
skill="$scripts/../../.agents/skills/freej"
mkdir -p "$docs/skills/freej/"{scripts,references,examples}
mkdir -p "$docs/btrack" "$docs/mini-yaml"
cp "$repo/lib/btrack/"{LICENSE.txt,NOTICE} "$docs/btrack/"
cp "$repo/lib/mini-yaml/LICENSE" "$docs/mini-yaml/"
cp "$skill/SKILL.md" "$docs/skills/freej/"
mkdir -p "$docs/skills/freej/guide"
cp "$repo/doc/"{blender-export,blender-javascript}.md "$docs/skills/freej/guide/"
cp "$skill"/scripts/*.py "$skill"/scripts/*.js "$skill"/scripts/*.json "$docs/skills/freej/scripts/"
cp "$skill"/references/*.md "$docs/skills/freej/references/"
cp "$skill"/examples/path-reveal.yaml "$docs/skills/freej/examples/"
cp -a "$skill/examples/beat-sync" "$docs/skills/freej/examples/"
cp "$repo/scripts/javascript/examples/"beat-sync.{js,md} "$docs/scripts/javascript/examples/"
cp -a "$repo/scripts/javascript/examples/pdf-slides" "$docs/scripts/javascript/examples/"
cp -a "$repo/scripts/javascript/examples/blender-playback" "$docs/scripts/javascript/examples/"
cp "$repo/tests/blender/fixtures/baked-linear.glb" "$docs/scripts/javascript/examples/blender-playback/scene.glb"
cp "$skill/examples/beat-sync/clicks.wav" "$repo/doc/blender-javascript.md" "$repo/doc/blender-export.md" \
    "$docs/scripts/javascript/examples/blender-playback/"
cp "$repo/tests/pdf/content-slides.pdf" "$repo/tests/pdf/LICENSE-fixtures.txt" \
    "$repo/tests/pdf/assets/LICENSE-DejaVu.txt" "$repo/doc/pdf-builds.md" \
    "$docs/scripts/javascript/examples/pdf-slides/"
# Generated BUNDLE references are install outputs, not checked-in ABI copies.
touch "$docs/skills/freej/references/"{frei0r-index.md,frei0r-inventory.json,frei0r-reference.md}
touch stage/lib/libfreej.a stage/include/freej.h stage/bin/build-helper \
    "$docs/COPYING" "$docs/clay/LICENSE.md" "$docs/spidermonkey/"{LICENSE,engine.lock} \
    "$docs/scripts/javascript/examples/modern-show.js" "$docs/scripts/javascript/lib/param.js" \
    "$docs/scripts/javascript/tests/image.js" "$docs/editor/demo/"{design_study,interview}.py
touch "$docs/editor/demo/DejaVuSans.ttf" "$docs/editor/layouts/"{layouts.js,layout-show.js,DejaVuSans.ttf}
cat > stage/bin/freej <<'STUB'
#!/usr/bin/env bash
[[ $1 == -v ]] || exit 1
echo '[*] freej version 2.0.1   free the veejay'
STUB
chmod +x stage/bin/freej
printf 'profile=static\nVersion: 2.0.2\n' > stage/lib/pkgconfig/freej.pc
if bash "$scripts/package-static-runtime.sh" 2.0.2 stage packages; then exit 1; fi
printf 'profile=static\nVersion: 2.0.1\n' > stage/lib/pkgconfig/freej.pc
mv "$docs/frei0r/provenance.json" "$docs/frei0r/provenance.saved"
if bash "$scripts/package-static-runtime.sh" 2.0.1 stage packages; then exit 1; fi
test ! -e packages/freej-linux-amd64-static.tar.gz
mv "$docs/frei0r/provenance.saved" "$docs/frei0r/provenance.json"
bash "$scripts/package-static-runtime.sh" 2.0.1 stage packages
archive=packages/freej-linux-amd64-static.tar.gz
tar -tzf "$archive" | sed '/\/$/d' | LC_ALL=C sort > contents
diff -u - contents <<'CONTENTS'
freej/.agents/skills/freej/SKILL.md
freej/.agents/skills/freej/examples/beat-sync/README.md
freej/.agents/skills/freej/examples/beat-sync/clicks.wav
freej/.agents/skills/freej/examples/beat-sync/colors.mkv
freej/.agents/skills/freej/examples/beat-sync/file-show.js
freej/.agents/skills/freej/examples/beat-sync/sequence.yaml
freej/.agents/skills/freej/examples/path-reveal.yaml
freej/.agents/skills/freej/guide/blender-export.md
freej/.agents/skills/freej/guide/blender-javascript.md
freej/.agents/skills/freej/references/automation.md
freej/.agents/skills/freej/references/choreography.md
freej/.agents/skills/freej/references/design.md
freej/.agents/skills/freej/references/drawing.md
freej/.agents/skills/freej/references/edit-cli.md
freej/.agents/skills/freej/references/frei0r-index.md
freej/.agents/skills/freej/references/frei0r-inventory.json
freej/.agents/skills/freej/references/frei0r-reference.md
freej/.agents/skills/freej/references/layers.md
freej/.agents/skills/freej/references/scripting.md
freej/.agents/skills/freej/references/svg.md
freej/.agents/skills/freej/references/timeline.md
freej/.agents/skills/freej/scripts/design_text.js
freej/.agents/skills/freej/scripts/fingerprint-show.js
freej/.agents/skills/freej/scripts/freej_edit.py
freej/.agents/skills/freej/scripts/frei0r-use-tags.json
freej/.agents/skills/freej/scripts/generate_frei0r_catalog.py
freej/.agents/skills/freej/scripts/hatch-study.js
freej/.agents/skills/freej/scripts/start_sequence.py
freej/.agents/skills/freej/scripts/vector-overlay.js
freej/VERSION
freej/bin/freej
freej/examples/editing-guide.md
freej/examples/interview/DejaVuSans.ttf
freej/examples/interview/design_study.py
freej/examples/interview/interview.py
freej/examples/javascript/beat-sync.js
freej/examples/javascript/beat-sync.md
freej/examples/javascript/blender-playback/LICENSE-media.txt
freej/examples/javascript/blender-playback/README.md
freej/examples/javascript/blender-playback/blender-export.md
freej/examples/javascript/blender-playback/blender-javascript.md
freej/examples/javascript/blender-playback/clicks.wav
freej/examples/javascript/blender-playback/moving.mkv
freej/examples/javascript/blender-playback/scene.glb
freej/examples/javascript/blender-playback/show.js
freej/examples/javascript/modern-show.js
freej/examples/javascript/pdf-slides/LICENSE-DejaVu.txt
freej/examples/javascript/pdf-slides/LICENSE-fixtures.txt
freej/examples/javascript/pdf-slides/README.md
freej/examples/javascript/pdf-slides/capture.js
freej/examples/javascript/pdf-slides/content-slides.pdf
freej/examples/javascript/pdf-slides/pdf-builds.md
freej/examples/javascript/pdf-slides/show.js
freej/examples/layouts/DejaVuSans.ttf
freej/examples/layouts/layout-show.js
freej/examples/layouts/layouts.js
freej/examples/lib/param.js
freej/examples/scripting-picture.md
freej/examples/scripting-recipes.md
freej/examples/svg/bolt-washer.js
freej/examples/svg/bolt-washer.svg
freej/examples/transitions/A.mov
freej/examples/transitions/A.png
freej/examples/transitions/B.mov
freej/examples/transitions/B.png
freej/examples/transitions/LICENSE-CC0.txt
freej/examples/transitions/README.md
freej/examples/transitions/backdrop.js
freej/examples/transitions/dip.js
freej/examples/transitions/fader.js
freej/examples/transitions/filter-a.json
freej/examples/transitions/filter-output.json
freej/examples/transitions/foreground.png
freej/examples/transitions/join.json
freej/examples/transitions/join.yaml
freej/examples/transitions/print.js
freej/examples/transitions/save-dip.js
freej/examples/transitions/unknown-plugin.json
freej/licenses/COPYING
freej/licenses/btrack/LICENSE.txt
freej/licenses/btrack/NOTICE
freej/licenses/clay/LICENSE.md
freej/licenses/frei0r/COPYING
freej/licenses/mini-yaml/LICENSE
freej/licenses/spidermonkey/LICENSE
freej/provenance/frei0r/manifest.json
freej/provenance/frei0r/omissions.json
freej/provenance/frei0r/plugins.json
freej/provenance/frei0r/provenance.json
CONTENTS
mkdir extracted
tar -xzf "$archive" -C extracted
test "$(cat extracted/freej/VERSION)" = 2.0.1
extracted/freej/bin/freej -v

# The opt-in PDF artifact has its own identity and retains renderer notices.
stock_sha=$(sha256sum "$archive")
mkdir -p "$docs/pdf"
printf 'PDF license fixture\n' > "$docs/pdf/poppler-COPYING"
printf 'profile=static\nVersion: 2.0.1\ncapabilities=sdl pdf\n' > stage/lib/pkgconfig/freej.pc
bash "$scripts/package-static-runtime.sh" 2.0.1 stage packages
test -s packages/freej-linux-amd64-static-pdf.tar.gz
tar -xOf packages/freej-linux-amd64-static-pdf.tar.gz freej/licenses/pdf/poppler-COPYING | grep -Fxq 'PDF license fixture'
test "$(sha256sum "$archive")" = "$stock_sha"
rm -r "$docs/pdf"
rm packages/freej-linux-amd64-static-pdf.tar.gz
printf 'profile=static\nVersion: 2.0.1\n' > stage/lib/pkgconfig/freej.pc

# Exercise installation from the exact published tree, including a repeat and a failed download check.
cat > bin/curl <<'STUB'
#!/usr/bin/env bash
set -eu
file=${!#}
cp -- "$FIXTURE/packages/${file##*/}" "${file##*/}"
STUB
chmod +x bin/curl
(cd packages && sha256sum freej-linux-amd64-static.tar.gz > SHA256SUMS)
test_home="$work/home with spaces"
store="$test_home/.local/share/freej"
runtime=$store/current
installed_skill=$test_home/.agents/skills/freej
install_fixture() { env HOME="$test_home" "$scripts/../../install.sh"; }
check_install() {
    [[ -d $runtime && ! -L $runtime ]]
    [[ -d $installed_skill && ! -L $installed_skill ]]
    diff -r extracted/freej "$runtime"
    "$test_home/.local/bin/freej" -v
    diff -r extracted/freej/.agents/skills/freej "$installed_skill"
}
install_fixture
check_install

# Preserve local edits to a copied skill.
touch "$installed_skill/local-notes.md"
if install_fixture; then exit 1; fi
test -f "$installed_skill/local-notes.md"
test ! -e "$runtime/.agents/skills/freej/local-notes.md"
rm "$installed_skill/local-notes.md"

# Migrate the skill link installed by earlier versions.
mv "$installed_skill" "$work/first-skill"
ln -s -- "$runtime/.agents/skills/freej" "$installed_skill"
install_fixture
check_install

legacy_name=freej-edit
legacy_link=$test_home/.agents/skills/$legacy_name
ln -s -- "$runtime/.agents/skills/$legacy_name" "$legacy_link"
printf 'damaged binary\n' > "$runtime/bin/freej"
touch "$runtime/obsolete-example"
install_fixture
check_install

[[ ! -e $legacy_link && ! -L $legacy_link ]]
mkdir "$test_home/custom-skill"
ln -s -- "$test_home/custom-skill" "$legacy_link"
install_fixture
check_install
[[ $(readlink -- "$legacy_link") == "$test_home/custom-skill" ]]

# Recreate the former layout with two installed releases and an unrelated directory.
mv "$runtime" "$store/2.0.1"
cp -R "$store/2.0.1" "$store/2.0.0"
echo 2.0.0 > "$store/2.0.0/VERSION"
mv "$store/2.0.0/.agents/skills/freej" "$store/2.0.0/.agents/skills/$legacy_name"
ln -s 2.0.1 "$runtime"
mkdir "$store/4.5.6"
cp "$archive" original.tar.gz
echo 2.0.2 > extracted/freej/VERSION
sed -i 's/2.0.1/2.0.2/' extracted/freej/bin/freej
printf '\nUpdated skill fixture.\n' >> extracted/freej/.agents/skills/freej/SKILL.md
tar -C extracted -czf "$archive" freej
(cd packages && sha256sum freej-linux-amd64-static.tar.gz > SHA256SUMS)

# A failed skill publication restores both previous installations.
cat > bin/mv <<'STUB'
#!/usr/bin/env bash
set -eu
if [[ ${FAIL_SKILL_MOVE:-0} == 1 && ${!#} == "$HOME/.agents/skills/freej" && ${*: -2:1} == */new ]]; then
    exit 1
fi
exec /usr/bin/mv "$@"
STUB
chmod +x bin/mv
if FAIL_SKILL_MOVE=1 install_fixture; then exit 1; fi
test "$(cat "$runtime/VERSION")" = 2.0.1
diff -r "$work/first-skill" "$installed_skill"
rm bin/mv

install_fixture
check_install
[[ ! -e $store/2.0.0 && ! -e $store/2.0.1 && ! -e $store/2.0.2 && -d $store/4.5.6 ]]

# A different release also replaces an existing unversioned installation.
mv original.tar.gz "$archive"
tar -xzf "$archive" -C extracted
(cd packages && sha256sum freej-linux-amd64-static.tar.gz > SHA256SUMS)
install_fixture
check_install
sed -i 's/^./x/' packages/SHA256SUMS
if install_fixture; then exit 1; fi
check_install

# Verify an earlier released archive during the skill rename.
mkdir -p legacy-fixture/packages legacy-fixture/tree legacy-fixture/bootstrap
tar -xzf "$archive" -C legacy-fixture/tree
legacy_tree=legacy-fixture/tree/freej/.agents/skills
mv "$legacy_tree/freej" "$legacy_tree/$legacy_name"
sed -i "s/^name: freej$/name: $legacy_name/" "$legacy_tree/$legacy_name/SKILL.md"
tar -C legacy-fixture/tree -czf "legacy-fixture/$archive" freej
(cd legacy-fixture/packages && sha256sum freej-linux-amd64-static.tar.gz > SHA256SUMS)
cp "$repo/install.sh" legacy-fixture/bootstrap/install.sh
env FIXTURE="$work/legacy-fixture" HOME="$work/legacy-home" legacy-fixture/bootstrap/install.sh
test -f "$work/legacy-home/.agents/skills/$legacy_name/SKILL.md"
test ! -L "$work/legacy-home/.agents/skills/$legacy_name"
env FIXTURE="$work/legacy-fixture" HOME="$work/legacy-home" "$repo/install.sh"
test -f "$work/legacy-home/.agents/skills/freej/guide/editing-guide.md"
test -f "$work/legacy-home/.agents/skills/freej/guide/scripting-picture.md"
test -f "$work/legacy-home/.agents/skills/freej/guide/blender-export.md"
test -f "$work/legacy-home/.agents/skills/freej/guide/blender-javascript.md"
test ! -L "$work/legacy-home/.agents/skills/freej"
test ! -e "$work/legacy-home/.agents/skills/$legacy_name"
test ! -e "$work/legacy-home/.local/share/freej/current/.agents/skills/$legacy_name"

cat > bin/gh <<'STUB'
#!/usr/bin/env bash
set -eu
case "$1 $2" in
    'api repos/test/freej/releases/latest') echo v2.0.0 ;;
    'api --paginate') if [[ -f $FIXTURE/draft ]]; then printf 'true\t%s\n' "$GITHUB_SHA"; fi ;;
    'api --method') echo 'Changes by @contributor in #42' ;;
    'release create') test ! -f "$FIXTURE/draft"; touch "$FIXTURE/draft" ;;
    'release upload')
        [[ $# == 8 && $4 == freej-linux-amd64-static.tar.gz && $5 == SHA256SUMS &&
           $6 == --clobber && $7 == --repo && $8 == "$GITHUB_REPOSITORY" ]] || exit 1
        sha256sum -c SHA256SUMS
        test ! -f "$FIXTURE/fail-upload"
        ;;
    'release edit') cp "$6" "$FIXTURE/notes"; touch "$FIXTURE/published" ;;
    *) exit 2 ;;
esac
STUB
chmod +x bin/gh
mv "$archive" correct-static.tar.gz
printf '2.0.2\n' > extracted/freej/VERSION
tar -C extracted -czf "$archive" freej
if bash "$scripts/publish-release.sh" v2.0.0 2.0.1 packages; then exit 1; fi
test ! -f draft
mv correct-static.tar.gz "$archive"
touch fail-upload
if bash "$scripts/publish-release.sh" v2.0.0 2.0.1 packages; then exit 1; fi
test -f draft
test ! -f published
unlink fail-upload
bash "$scripts/publish-release.sh" v2.0.0 2.0.1 packages
test -f published
grep -Fq 'fix: preserve frames' notes
grep -Fq 'Changes by @contributor in #42' notes
grep -Fq 'static musl package' notes
grep -Fq 'GitHub provides the source archives' notes
test "$(wc -l < packages/SHA256SUMS)" -eq 1
grep -Fq '  freej-linux-amd64-static.tar.gz' packages/SHA256SUMS
git tag v2.0.1 HEAD^
if bash "$scripts/publish-release.sh" v2.0.0 2.0.1 packages; then exit 1; fi
echo 'Passed static archive layout, release version, notes, draft recovery, and conflicting tag checks.'
