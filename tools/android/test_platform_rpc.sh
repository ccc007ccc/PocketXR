#!/bin/sh
# Ubuntu only. Offline fixtures exercise the pinned SDK parsers without an account.
set -eu
cd "$(dirname "$0")/../.."
src=.cache/deps/venture/src
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 tools/build/prepare_platform_android.py
sdk=$src/runtime/hle/ovrplatform
pids=''
for source in tools/android/test_platform_rpc.cpp native/platform/platform_reads.cpp \
              "$sdk/request_args.cpp" "$sdk/identity_iap.cpp" "$sdk/social.cpp" "$sdk/model.cpp" \
              "$src/common/log.cpp" .cache/stage/platform-src/helpers.cpp; do
    "${CXX:-c++}" -std=c++23 -ffunction-sections -fdata-sections \
        -I"$src" -I"$src/runtime" -I.cache/deps/nlohmann-json/include \
        -c "$source" -o "$tmp/${source##*/}.o" &
    pids="$pids $!"
done
status=0
for pid in $pids; do wait "$pid" || status=1; done
test "$status" = 0
"${CXX:-c++}" -Wl,--gc-sections "$tmp"/*.o -o "$tmp/test"
"$tmp/test" "$tmp"
