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
runtime=$store/current

work=$(mktemp -d "$store/.install.XXXXXXXX")
cleanup() {
    if [[ ( -e $work/previous || -L $work/previous ) && ! -e $runtime && ! -L $runtime ]]; then
        mv -T -- "$work/previous" "$runtime" || return 1
    fi
    rm -r -- "$work"
}
trap cleanup EXIT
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

skill=.agents/skills/freej
legacy_skill=.agents/skills/freej-edit
if [[ ! -f freej/$skill/SKILL.md ]]; then
    if [[ -f $checkout/$skill/SKILL.md ]]; then
        echo "Using the FreeJ skill beside this installer."
        mkdir -p freej/.agents/skills
        cp -R -- "$checkout/$skill" "freej/$skill"
        if [[ -L freej/$skill/guide ]]; then
            # Materialize the guide and templates reached through the checkout's doc link.
            rm -- "freej/$skill/guide"
            mkdir -p "freej/$skill/guide/editor-demo"
            cp -- "$checkout/$skill/guide/"{editor,editing-guide,scripting-picture,scripting-recipes}.md "freej/$skill/guide/"
            cp -R -- "$checkout/$skill/guide/editor-demo/keynote" "freej/$skill/guide/editor-demo/"
        fi
    elif [[ -f freej/$legacy_skill/SKILL.md ]]; then
        skill=$legacy_skill
    else
        die "Release $version predates the skill. Run install.sh from the FreeJ checkout."
    fi
fi
skill_link=$skills/${skill##*/}
retired_skill=$legacy_skill
if [[ $skill == "$legacy_skill" ]]; then
    retired_skill=.agents/skills/freej
elif [[ -e freej/$legacy_skill || -L freej/$legacy_skill ]]; then
    mv -T -- "freej/$legacy_skill" "$work/legacy-skill"
fi
retired_link=$skills/${retired_skill##*/}

# Serialize publication after the complete replacement is ready on the same filesystem.
exec 9<"$store"
flock -x 9
for link in "$prefix/bin/freej" "$skill_link"; do
    [[ ! -e $link || -L $link ]] || die "Move the existing $link aside before installing."
done
if [[ -e $runtime && ! -L $runtime && ! -f $runtime/VERSION ]]; then
    die "Move the existing $runtime aside before installing."
fi
ln -sfnT -- "$runtime/bin/freej" "$prefix/bin/freej"
ln -sfnT -- "$runtime/$skill" "$skill_link"
if [[ -e $runtime || -L $runtime ]]; then
    mv -T -- "$runtime" "$work/previous"
fi
mv -T -- freej "$runtime"
if [[ -L $retired_link && $(readlink -- "$retired_link") == "$runtime/$retired_skill" ]]; then
    rm -- "$retired_link"
fi

# Remove complete release directories left by the former versioned installer.
for prior in "$store"/[0-9]*; do
    name=${prior##*/}
    [[ $name =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && ! -L $prior && -f $prior/VERSION &&
       -x $prior/bin/freej &&
       ( -f $prior/.agents/skills/freej/SKILL.md || -f $prior/$legacy_skill/SKILL.md ) ]] || continue
    if [[ $(cat "$prior/VERSION") == "$name" ]]; then
        rm -r -- "$prior"
    fi
done
printf 'Installed FreeJ %s at %s\nExecutable: %s\nSkill: %s\n' "$version" "$runtime" "$prefix/bin/freej" "$skill_link"
