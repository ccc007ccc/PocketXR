#!/bin/sh
# Linux host only. Uses pinned dependencies already fetched by the platform build.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
src=.cache/deps/venture/src
python3 tools/build/prepare_platform_android.py
"${CXX:-c++}" -std=c++23 -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -I.cache/stage/platform-src -I"$src" -I.cache/deps/nlohmann-json/include \
    tools/android/test_store_catalog.cpp "$src/common/meta/store.cpp" "$src/common/paths.cpp" \
    -o "$tmp/catalog"
"$tmp/catalog"
