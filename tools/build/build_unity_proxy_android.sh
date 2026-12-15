#!/bin/sh
# Run in Ubuntu; the game APK is supplied locally and never distributed.
set -eu
cd "$(dirname "$0")/../.."
[ "$#" -eq 1 ] || { printf 'Usage: %s game.apk\n' "$0" >&2; exit 2; }
python3 tools/build/prepare_vrapi_android.py
python3 tools/build/prepare_unity_proxy.py "$1"
cmake -S native/compat -B .cache/build/compat-android -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build .cache/build/compat-android --target pocketxr_unity_proxy -j8
