#!/usr/bin/env bash
set -euo pipefail

previous=${1:?expected previous tag}
version=${2:?expected release version}
packages=$(realpath -- "${3:?expected artifact directory}")
tag=v$version
stable='^[0-9]+\.[0-9]+\.[0-9]+$'
[[ ${previous#v} =~ $stable && $version =~ $stable && $previous != "$tag" ]]
[[ $(git rev-parse HEAD) == "${GITHUB_SHA:?}" ]]
git merge-base --is-ancestor "$previous" HEAD

# An old workflow rerun can finish after a later master release.
latest=$(gh api "repos/$GITHUB_REPOSITORY/releases/latest" --jq .tag_name)
if [[ $latest != "$tag" ]] && git merge-base --is-ancestor HEAD "refs/tags/$latest"; then
    echo "A later release ($latest) already includes this commit."
    exit 0
fi
if git show-ref --verify --quiet "refs/tags/$tag"; then
    [[ $(git rev-parse "$tag^{commit}") == "$GITHUB_SHA" ]] || {
        echo "$tag already belongs to a different commit" >&2
        exit 1
    }
fi

prefix=freej-$version
shared="$prefix-linux-amd64-shared.tar.gz"
static=freej-linux-amd64-static.tar.gz
assets=("$prefix.tar.gz" "$shared" "$static")
source_version=$(tar -xOzf "$packages/$prefix.tar.gz" "$prefix/VERSION")
[[ $source_version == "$version" ]]
pc=$(tar -xOzf "$packages/$shared" ./lib/pkgconfig/freej.pc)
grep -Fxq 'profile=compatibility' <<< "$pc"
grep -Fxq "Version: $version" <<< "$pc"
static_version=$(tar -xOzf "$packages/$static" freej/VERSION)
[[ $static_version == "$version" ]]
(cd "$packages" && sha256sum -- "${assets[@]}" > SHA256SUMS)

# Only resume a draft created for this candidate. Published assets are final.
releases=$(gh api --paginate "repos/$GITHUB_REPOSITORY/releases?per_page=100" \
    --jq ".[] | select(.tag_name == \"$tag\") | [.draft,.target_commitish] | @tsv")
case $releases in
    false$'\t'*) [[ $(git rev-parse "$tag^{commit}") == "$GITHUB_SHA" ]]; exit 0 ;;
    true$'\t'"$GITHUB_SHA"|'') ;;
    *) echo "Conflicting release draft for $tag" >&2; exit 1 ;;
esac

notes=$(mktemp)
{
    gh api --method POST "repos/$GITHUB_REPOSITORY/releases/generate-notes" \
        -f tag_name="$tag" -f target_commitish="$GITHUB_SHA" \
        -f previous_tag_name="$previous" --jq .body
    printf '\n<details><summary>Commits since %s</summary>\n\n' "$previous"
    git log --no-merges --reverse --format='- %s (%h)' "$previous..$GITHUB_SHA"
    printf '\n</details>\n\n## Downloads\n\n'
    echo "Choose the Linux amd64 shared package for external frei0r plugins. The static package uses built-in effects and extracts into freej/, with the release version in freej/VERSION."
    echo "Verify the source and both packages with \`sha256sum -c SHA256SUMS\`."
    printf "\n[Build and test results](%s/%s/actions/runs/%s) for commit \`%s\`.\n" \
        "$GITHUB_SERVER_URL" "$GITHUB_REPOSITORY" "$GITHUB_RUN_ID" "$GITHUB_SHA"
} > "$notes"
if [[ -z $releases ]]; then
    gh release create "$tag" --draft --target "$GITHUB_SHA" --title "FreeJ $version" --notes-file "$notes"
fi
(
    cd "$packages"
    gh release upload "$tag" "${assets[@]}" SHA256SUMS --clobber --repo "$GITHUB_REPOSITORY"
)
gh release edit "$tag" --draft=false --notes-file "$notes" --latest
