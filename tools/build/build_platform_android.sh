#!/bin/sh
# Run in the existing Ubuntu chroot. Keep the host and Android libraries separate.
set -eu
cd "$(dirname "$0")/../.."
python3 tools/build/prepare_platform_android.py
cmake -S native/platform -B .cache/build/platform-android -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build .cache/build/platform-android --target pocketxr_platform_core -j8
mkdir -p .cache/stage/base-jni/arm64-v8a
cp .cache/build/platform-android/libpocketxr_platform_core.so .cache/stage/base-jni/arm64-v8a/
