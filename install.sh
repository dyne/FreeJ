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
skill_work=
cleanup() {
    # A staged skill still present means the new runtime was not fully published.
    if [[ -n $skill_work && -d $skill_work/new && ! -e $work/freej ]]; then
        mv -T -- "$runtime" "$work/freej" || return 1
    fi
    if [[ ( -e $work/previous || -L $work/previous ) && ! -e $runtime && ! -L $runtime ]]; then
        mv -T -- "$work/previous" "$runtime" || return 1
    fi
    if [[ -n $skill_work ]]; then
        if [[ ( -e $skill_work/previous || -L $skill_work/previous ) && ! -e $skill_path && ! -L $skill_path ]]; then
            mv -T -- "$skill_work/previous" "$skill_path" || return 1
        fi
        rm -r -- "$skill_work" || return 1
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
            cp -- "$checkout/$skill/guide/"{blender-export,blender-javascript,editor,editing-guide,scripting-picture,scripting-recipes}.md "freej/$skill/guide/"
            cp -R -- "$checkout/$skill/guide/editor-demo/keynote" "freej/$skill/guide/editor-demo/"
        fi
    elif [[ -f freej/$legacy_skill/SKILL.md ]]; then
        skill=$legacy_skill
    else
        die "Release $version predates the skill. Run install.sh from the FreeJ checkout."
    fi
fi
skill_path=$skills/${skill##*/}
retired_skill=$legacy_skill
if [[ $skill == "$legacy_skill" ]]; then
    retired_skill=.agents/skills/freej
elif [[ -e freej/$legacy_skill || -L freej/$legacy_skill ]]; then
    mv -T -- "freej/$legacy_skill" "$work/legacy-skill"
fi
retired_path=$skills/${retired_skill##*/}

matches_installed_skill() {
    local path=$1 packaged=$2
    if [[ -L $path ]]; then
        [[ $(readlink -- "$path") == "$packaged" ]]
    else
        [[ -d $path && -f $packaged/SKILL.md ]] &&
            diff -qr --no-dereference -- "$packaged" "$path" >/dev/null
    fi
}

# Stage the copy on the skill directory's filesystem for publication by rename.
skill_work=$(mktemp -d "$skills/.freej-install.XXXXXXXX")
cp -a -- "freej/$skill/." "$skill_work/new"

# Serialize publication after the complete replacement is ready on the same filesystem.
exec 9<"$store"
flock -x 9
if [[ -e $prefix/bin/freej && ! -L $prefix/bin/freej ]]; then
    die "Move the existing $prefix/bin/freej aside before installing."
fi
if [[ -e $runtime && ! -L $runtime && ! -f $runtime/VERSION ]]; then
    die "Move the existing $runtime aside before installing."
fi
if [[ -e $skill_path || -L $skill_path ]]; then
    matches_installed_skill "$skill_path" "$runtime/$skill" ||
        die "Move the existing $skill_path aside before installing."
fi
remove_retired=false
if matches_installed_skill "$retired_path" "$runtime/$retired_skill"; then
    remove_retired=true
fi

ln -sfnT -- "$runtime/bin/freej" "$prefix/bin/freej"
if [[ -e $skill_path || -L $skill_path ]]; then
    mv -T -- "$skill_path" "$skill_work/previous"
fi
if [[ -e $runtime || -L $runtime ]]; then
    mv -T -- "$runtime" "$work/previous"
fi
mv -T -- freej "$runtime"
mv -T -- "$skill_work/new" "$skill_path"
if [[ $remove_retired == true ]]; then
    rm -r -- "$retired_path"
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
printf 'Installed FreeJ %s at %s\nExecutable: %s\nSkill: %s\n' "$version" "$runtime" "$prefix/bin/freej" "$skill_path"
