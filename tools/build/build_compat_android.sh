#!/bin/sh
# Run only inside Ubuntu with the installed Android NDK environment.
set -eu
cd "$(dirname "$0")/../.."
python3 tools/build/prepare_vrapi_android.py
cmake -S native/compat -B .cache/build/compat-android -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build .cache/build/compat-android --target venture_vrapi venture_vrintegration venture_platform_alias pocketxr_platform_probe pocketxr_game_loader -j8
