#!/usr/bin/env bash
# Install the complete prebuilt FreeJ runtime for this user.
set -euo pipefail

die() { echo "FreeJ installer: $*" >&2; exit 1; }
platform=$(uname -s)-$(uname -m)
case $platform in
    Linux-x86_64|Linux-amd64) asset=freej-linux-amd64-static.tar.gz ;;
    *) die "No released binary package for $platform. Available: Linux amd64." ;;
esac

prefix=${HOME:?}/.local
store=$prefix/share/freej
skills=$HOME/.agents/skills
checkout=$(cd -- "$(dirname -- "$0")" && pwd -P)
mkdir -p -- "$store" "$prefix/bin" "$skills"
for link in "$store/current" "$prefix/bin/freej" "$skills/freej-edit"; do
    [[ ! -e $link || -L $link ]] || die "Move the existing $link aside before installing."
done

work=$(mktemp -d "$store/.install.XXXXXXXX")
trap 'rm -r -- "$work"' EXIT
cd "$work"
base=https://github.com/dyne/FreeJ/releases/latest/download
for file in "$asset" SHA256SUMS; do
    curl --fail --silent --show-error --location --retry 2 -o "$file" "$base/$file"
done
awk -v file="$asset" '$2 == file { print; found++ } END { exit found != 1 }' SHA256SUMS > checksum
sha256sum --check --status checksum || die "Checksum mismatch for $asset."
tar -xzf "$asset"
version=$(cat freej/VERSION)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && -x freej/bin/freej ]] || die "Invalid FreeJ release layout."

skill=.agents/skills/freej-edit
if [[ ! -f freej/$skill/SKILL.md ]]; then
    [[ -f $checkout/$skill/SKILL.md ]] || die "Release $version predates the skill. Run install.sh from the FreeJ checkout."
    echo "Release $version predates the skill. Using the copy beside this installer."
    mkdir -p freej/.agents/skills
    cp -R -- "$checkout/$skill" "freej/$skill"
fi

# Install the intact tree first so the demo can locate its media and binary.
if [[ ! -d $store/$version ]]; then
    # A concurrent installer may publish the same version first.
    mv -nT -- freej "$store/$version" || [[ -d $store/$version ]] || die "Cannot install at $store/$version."
fi
[[ -x $store/$version/bin/freej && -f $store/$version/$skill/SKILL.md ]] || die "Incomplete installation at $store/$version."
ln -sfnT -- "$store/current/bin/freej" "$prefix/bin/freej"
ln -sfnT -- "$store/current/$skill" "$skills/freej-edit"
ln -sfnT -- "$version" "$store/current"
printf 'Installed FreeJ %s at %s\nExecutable: %s\nSkill: %s\n' "$version" "$store/current" "$prefix/bin/freej" "$skills/freej-edit"
