#!/bin/sh
# Explicit maintainer action. Publish only verified phone + Quest pairs for a pushed tag.
set -eu
cd "$(dirname "$0")/../.."
version=$(sed -n 's/^pocketxr.versionName=//p' android/gradle.properties)
tag=v$version
if [ "$#" -ne 2 ] || [ "$1" != "$tag" ] || ! test -s "$2"; then
    echo "Usage: sh $0 $tag release-notes.md" >&2; exit 2
fi
if ! grep -Fxq '## 简体中文' "$2" || ! grep -Fxq '## English' "$2"; then
    echo 'Release notes must include ## 简体中文 and ## English sections.' >&2; exit 2
fi
[ "$(git rev-parse "$tag^{commit}")" = "$(git rev-parse HEAD)" ]
output=artifacts/release/$tag
python3 tools/build/verify_release.py --signed "$output"
notes=$2
set -- "$output/PocketXR.apk" "$output/PocketXR-Receiver.apk" "$output/SHA256SUMS"
if test -f "$output/Source-extras.zip"; then set -- "$@" "$output/Source-extras.zip"; fi
exec gh release create "$tag" --verify-tag --title "PocketXR $tag" --notes-file "$notes" "$@"
