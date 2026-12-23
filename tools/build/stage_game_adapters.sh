#!/bin/sh
# Package only our own AArch64 adapters. No original game binaries or user data.
set -eu
cd "$(dirname "$0")/../.."
apk=private/quest/vrchat/base.apk
audio=${POCKETXR_AAUDIO:-private/device/libaaudio.so}
if [ -z "${POCKETXR_AAUDIO:-}" ] && [ ! -f "$audio" ]; then
    audio=.cache/audio-api-audit/libaaudio-system.so
fi
if ! test -s "$apk" || ! test -s "$audio"; then
    echo 'Direct launch requires private/quest/vrchat/base.apk and private/device/libaaudio.so. See docs/build.md.' >&2
    exit 2
fi
if [ "${1:-}" = --check ]; then exit 0; fi
export POCKETXR_AAUDIO="$audio"
# Revalidate local inputs every time. A partial staging directory is not a cache hit.
python3 tools/build/prepare_audio_proxy.py
sh tools/build/build_unity_proxy_android.sh "$apk"
cmake --build .cache/build/compat-android --target venture_vrapi venture_platform_loader pocketxr_unity_proxy -j8
cmake -S native -B .cache/build/native-android -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 \
    -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release
cmake --build .cache/build/native-android --target pocketxr_aaudio -j8
dest=.cache/stage/direct-jni/arm64-v8a
mkdir -p "$dest"
# Now shared by the public build. Remove the old duplicate from incremental builds.
rm -f "$dest/libovrplatformloader.so" "$dest/libvrapi.so"
cp .cache/build/compat-android/libOculusXRPlugin.so \
   .cache/build/native-android/libpxaud0.so "$dest/"
