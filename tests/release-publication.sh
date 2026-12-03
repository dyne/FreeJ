#!/usr/bin/env bash
# Exercise publishing and recovery against a disposable repository and a stub gh.
set -euo pipefail
script=$(realpath "$(dirname "$0")/../.github/scripts/publish-release.sh")
work=$(mktemp -d)
trap 'rm -r -- "$work"' EXIT
cd "$work"
git init -q
git -c user.name=test -c user.email=test@example.org commit -qm baseline --allow-empty
git tag v2.0.0
git -c user.name=test -c user.email=test@example.org commit -qm 'fix: preserve frames' --allow-empty
GITHUB_SHA=$(git rev-parse HEAD)
export GITHUB_SHA GITHUB_REPOSITORY=test/freej GITHUB_RUN_ID=123 GITHUB_SERVER_URL=https://github.com
mkdir -p packages bin freej-2.0.1 stage/lib/pkgconfig
export PATH="$work/bin:$PATH" FIXTURE="$work"
printf '2.0.1\n' > freej-2.0.1/VERSION
tar czf packages/freej-2.0.1.tar.gz freej-2.0.1
for profile in static compatibility; do
    printf 'profile=%s\nVersion: 2.0.1\n' "$profile" > stage/lib/pkgconfig/freej.pc
    variant=$profile
    if [[ $profile == compatibility ]]; then variant=shared; fi
    tar -C stage -czf "packages/freej-2.0.1-linux-amd64-$variant.tar.gz" .
done
cat > bin/gh <<'STUB'
#!/usr/bin/env bash
set -eu
case "$1 $2" in
    'api repos/test/freej/releases/latest') echo v2.0.0 ;;
    'api --paginate') if [[ -f $FIXTURE/draft ]]; then printf 'true\t%s\n' "$GITHUB_SHA"; fi ;;
    'api --method') echo 'Changes by @contributor in #42' ;;
    'release create') test ! -f "$FIXTURE/draft"; touch "$FIXTURE/draft" ;;
    'release upload') sha256sum -c SHA256SUMS; test ! -f "$FIXTURE/fail-upload" ;;
    'release edit') cp "$6" "$FIXTURE/notes"; touch "$FIXTURE/published" ;;
    *) exit 2 ;;
esac
STUB
chmod +x bin/gh
touch fail-upload
if bash "$script" v2.0.0 2.0.1 packages; then exit 1; fi
test -f draft
test ! -f published
unlink fail-upload
bash "$script" v2.0.0 2.0.1 packages
test -f published
grep -Fq 'fix: preserve frames' notes
grep -Fq 'Changes by @contributor in #42' notes
test "$(wc -l < packages/SHA256SUMS)" -eq 3
grep -Fq '  freej-2.0.1-linux-amd64-shared.tar.gz' packages/SHA256SUMS
git tag v2.0.1 HEAD^
if bash "$script" v2.0.0 2.0.1 packages; then exit 1; fi
echo 'Passed release asset, notes, draft recovery, and conflicting tag checks.'
