#!/bin/sh
# Run inside Ubuntu. Opt in to the independent Scene test app.
set -eu
cd "$(dirname "$0")/../.."
scene=false
case "$*" in
    '') direct=false ;;
    --direct|--release) direct=true ;;
    --with-scene) direct=false; scene=true ;;
    '--direct --with-scene'|'--with-scene --direct') direct=true; scene=true ;;
    *) echo "Usage: sh $0 [--direct] [--with-scene] | --release" >&2; exit 2 ;;
esac
if [ "$direct" = true ]; then
    sh tools/build/stage_game_adapters.sh --check
fi
sh tools/build/prepare_dependencies.sh
sh tools/build/build_runtime_android.sh
sh tools/build/build_compat_android.sh
sh tools/build/build_platform_android.sh
sh tools/build/build_native_android.sh
if [ "$direct" = true ]; then
    sh tools/build/stage_game_adapters.sh
fi
dest=.cache/stage/base-jni/arm64-v8a
mkdir -p "$dest"
# Keep restore available even after switching to the public build.
cp .cache/build/runtime-android/libpocketxr_openxr.so .cache/build/native-android/libpocketxr_setup.so \
    .cache/build/native-android/libpocketxr_hotspot.so .cache/build/native-android/libpocketxr_v4l2_helper.so "$dest/"
for library in openxr_loader vrapi vrintegrationloader ovrplatformloader ovrplatform; do
    cp ".cache/build/compat-android/lib$library.so" "$dest/"
done
if [ "${1:-}" = --release ]; then sh tools/build/build_receiver.sh; fi
cd android
if [ "${1:-}" = --release ]; then
    gradle --no-daemon -Ppocketxr.direct=true :app:assembleRelease :app:lintRelease :receiver:assembleRelease :receiver:lintRelease
    cd ..
    exec python3 tools/build/verify_release.py
fi
set -- :app:assembleDebug
if [ "$scene" = true ]; then set -- "$@" :scene:assembleDebug; fi
exec gradle --no-daemon -Ppocketxr.direct="$direct" "$@"
