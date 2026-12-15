#!/bin/sh
# Run only in the Ubuntu chroot with the shared ARM64 toolchain loaded.
set -eu
cd "$(dirname "$0")/../.."
if ! test -s .cache/deps/openssl-android/lib/libcrypto.a || ! test -s .cache/deps/openssl-android/include/openssl/evp.h; then
    sh tools/build/prepare_dependencies.sh
fi
cmake -S native -B .cache/build/native-android -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release
cmake --build .cache/build/native-android -j8
