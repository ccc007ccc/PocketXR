#!/bin/sh
# Explicit maintainer action. Publish only verified phone + Quest pairs for a pushed tag.
set -eu
cd "$(dirname "$0")/../.."
version=$(sed -n 's/^pocketxr.versionName=//p' android/gradle.properties)
tag=v$version
if [ "$#" -ne 2 ] || [ "$1" != "$tag" ] || ! test -s "$2"; then
    echo "Usage: sh $0 $tag release-notes.md" >&2; exit 2
fi
[ "$(git rev-parse "$tag^{commit}")" = "$(git rev-parse HEAD)" ]
output=artifacts/release/$tag
python3 tools/build/verify_release.py --signed "$output"
phone=$output/PocketXR.apk
quest=$output/PocketXR-Receiver.apk
exec gh release create "$tag" --verify-tag --title "PocketXR $version" --notes-file "$2" "$phone" "$quest" "$output/SHA256SUMS"
