#!/bin/sh
# Sign a new release pair. The existing release directory is never replaced.
set -eu
umask 077
cd "$(dirname "$0")/../.."
: "${POCKETXR_KEYSTORE:?Set POCKETXR_KEYSTORE to the authorized release keystore}"
version=$(sed -n 's/^pocketxr.versionName=//p' android/gradle.properties)
case "$version" in ''|*[!0-9A-Za-z._-]*) exit 2 ;; esac
output=artifacts/release/v$version
if test -e "$output"; then echo "$output already exists" >&2; exit 1; fi
python3 tools/build/verify_release.py
mkdir -p artifacts/release
stage=$(mktemp -d artifacts/release/.pair.XXXXXXXX)
trap 'rm -r "$stage"' EXIT
trap 'exit 130' INT TERM HUP
sign_apk() {
    input=android/$1/build/outputs/apk/release/$1-release-unsigned.apk
    name=$2
    set -- --ks "$POCKETXR_KEYSTORE"
    if test -n "${POCKETXR_KEY_ALIAS:-}"; then set -- "$@" --ks-key-alias "$POCKETXR_KEY_ALIAS"; fi
    if test -n "${POCKETXR_STORE_PASSWORD:-}"; then set -- "$@" --ks-pass env:POCKETXR_STORE_PASSWORD; fi
    if test -n "${POCKETXR_KEY_PASSWORD:-}"; then set -- "$@" --key-pass env:POCKETXR_KEY_PASSWORD; fi
    apksigner sign "$@" --v4-signing-enabled false --out "$stage/$name" "$input"
}
sign_apk app PocketXR.apk
sign_apk receiver PocketXR-Receiver.apk
set -- PocketXR.apk PocketXR-Receiver.apk
if test -n "${POCKETXR_SOURCE_EXTRAS:-}"; then
    cp "$POCKETXR_SOURCE_EXTRAS" "$stage/Source-extras.zip"
    set -- "$@" Source-extras.zip
fi
(cd "$stage" && sha256sum "$@" > SHA256SUMS)
python3 tools/build/verify_release.py --signed "$stage"
mv -T "$stage" "$output"
trap - EXIT
printf 'Prepared %s\n' "$output"
