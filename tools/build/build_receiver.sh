#!/bin/sh
# Build the independent Quest receiver in the Linux toolchain environment.
set -eu
cd "$(dirname "$0")/../.."
if [ ! -s .cache/deps/openssl-android/lib/libcrypto.a ] || [ ! -e .cache/deps/wivrn/.git ]; then
    sh tools/build/prepare_dependencies.sh
fi
python3 tools/build/fetch_receiver.py
python3 tools/build/prepare_receiver.py
base=$PWD/.cache/receiver
export PATH="$base/host/bin:$PATH" LD_LIBRARY_PATH="$base/host/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export CMAKE_BUILD_PARALLEL_LEVEL=8
cmake -G Ninja -S "$base/src" -B "$base/build" \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_CXX_FLAGS=-fconstexpr-steps=20000000 \
    -DGIT_TAG=v26.11 -DPOCKETXR_SSL="$PWD/.cache/deps/openssl-android" \
    -DFETCHCONTENT_BASE_DIR="$base/archives" -DCMAKE_ANDROID_ASSETS_DIRECTORIES="$base/assets" \
    -DRESOURCES_DIRECTORIES="$base/resources" -DANDROID_LIB_DIRECTORIES="$base/libs" \
    -DWIVRN_USE_SYSTEM_BOOST=OFF -DWIVRN_USE_SYSTEM_FREETYPE=OFF -DWIVRN_USE_ANDROID_BIN_LIBKTX=ON \
    -DWIVRN_BUILD_CLIENT=ON -DWIVRN_BUILD_SERVER=OFF -DWIVRN_BUILD_SERVER_LIBRARY=OFF \
    -DWIVRN_BUILD_WIVRNCTL=OFF -DWIVRN_BUILD_DASHBOARD=OFF -DWIVRN_USE_PIPEWIRE=OFF \
    -DVulkan_GLSLANG_VALIDATOR_EXECUTABLE=/usr/bin/glslangValidator -DENABLE_COLOURED_OUTPUT=OFF
cmake --build "$base/build" --target wivrn -j8
mkdir -p "$base/jni/arm64-v8a"
cp "$base/build/client/libwivrn.so" "$base/archives/KTX-Software-4.4.2-Android/arm64-v8a/lib/libktx.so" \
    "$base/archives/openxr_loader-build/src/loader/libopenxr_loader.so" "$base/jni/arm64-v8a/"
