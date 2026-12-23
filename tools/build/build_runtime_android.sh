#!/bin/sh
# Run in the existing Ubuntu chroot with the ARM64 toolchain environment.
set -eu
cd "$(dirname "$0")/../.."
sh tools/build/build_alvr_android.sh
cmake -S native/runtime -B .cache/build/runtime-android -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DEigen3_DIR=/usr/share/eigen3/cmake
cmake --build .cache/build/runtime-android --target \
    pocketxr_openxr openxr_loader pocketxr_recenter_probe pocketxr_input_probe -j8
