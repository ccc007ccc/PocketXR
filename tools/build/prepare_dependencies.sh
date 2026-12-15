#!/bin/sh
# The build runs in Linux. Never put the NDK toolchain on the host PATH.
set -eu
cd "$(dirname "$0")/../.."
: "${ANDROID_NDK_HOME:?Set ANDROID_NDK_HOME to the NDK installation}"
: "${NDK_LLVM_HOME:?Set NDK_LLVM_HOME to the NDK LLVM host directory}"
python3 tools/build/fetch_sources.py
if ! test -s .cache/deps/openssl-android/lib/libcrypto.a ||
   ! test -s .cache/deps/openssl-android/include/openssl/evp.h ||
   ! cmp -s .cache/deps/openssl/.pocketxr-revision .cache/deps/openssl-android/.pocketxr-revision; then
    python3 tools/build/build_openssl_android.py
fi
