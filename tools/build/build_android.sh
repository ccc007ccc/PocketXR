#!/bin/sh
# Run inside Ubuntu. Only developer builds include the independent test app.
set -eu
cd "$(dirname "$0")/../.."
case "$*" in
    '') direct=false ;;
    --direct|--release) direct=true ;;
    *) echo "Usage: sh $0 [--direct | --release]" >&2; exit 2 ;;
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
cp .cache/build/runtime-android/libpocketxr_openxr.so .cache/build/native-android/libpocketxr_setup.so "$dest/"
cd android
if [ "${1:-}" = --release ]; then
    exec gradle --no-daemon -Ppocketxr.direct=true :app:assembleRelease :app:lintRelease
fi
gradle --no-daemon -Ppocketxr.direct="$direct" :app:assembleDebug :scene:assembleDebug
