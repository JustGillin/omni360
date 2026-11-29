#!/bin/sh
# Removes the PC helper's files from every published release but the newest,
# then says how big the list of releases the app checks has become.
#
#     sh tools/trim_old_helpers.sh
#
# Run it after publishing a release (RELEASING.md, step 5). Why: the update
# check reads GitHub's list of the 20 newest releases, and every file
# attached to a release makes that list longer. Apps up to 0.28.0-beta give
# up past 256 KB and say they couldn't reach GitHub - which v0.28.0-beta,
# the tenth release in a row carrying the helper's seven files, set off.
# Running helpers only ever update from the newest release, so older copies
# of its files have no use. Every release keeps its Omni360.xex and .sig.
#
# Only after publishing, never while the new release is a draft: until it's
# out, the release before it is the newest, and running helpers update from
# it.
set -e
cd "$(dirname "$0")/.."

newest=$(gh release view --json tagName --jq .tagName)
echo "keeping the helper's files on $newest"
for tag in $(gh release list --exclude-drafts --limit 40 --json tagName --jq '.[].tagName'); do
    [ "$tag" = "$newest" ] && continue
    for asset in $(gh release view "$tag" --json assets --jq '.assets[].name' | grep '^Omni360Helper' || true); do
        gh release delete-asset "$tag" "$asset" -y
        echo "  $tag: removed $asset"
    done
done

size=$(curl -s "https://api.github.com/repos/JustGillin/omni360/releases?per_page=20" | wc -c)
echo "the releases list the app reads is now $size bytes (apps up to 0.28.0-beta stop at 262144)"
if [ "$size" -ge 262144 ]; then
    echo "WARNING: still too big - consoles on 0.28.0-beta or older can't check for updates" >&2
    exit 1
fi
