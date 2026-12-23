#!/bin/sh
# Ubuntu only. Build the pinned Venture NativeActivity without any game files.
set -eu
cd "$(dirname "$0")/../.."
source_dir=.cache/deps/venture/tests/android/test_game
out=.cache/build/quest-fixture
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
libs=$work/lib/arm64-v8a
mkdir -p "$libs"
sed -e 's/@SUFFIX@/pocketxr/g' -e '/<application android:label/i    <uses-permission android:name="android.permission.INTERNET" />' \
    -e 's/<application android:label/<application android:hasCode="false" android:extractNativeLibs="true" android:label/' \
    "$source_dir/AndroidManifest.xml" > "$work/AndroidManifest.xml"
cc="$NDK_LLVM_HOME/bin/aarch64-linux-android29-clang"
"$cc" -O2 -fPIC -c "$source_dir/game.c" -o "$work/game.o"
# Keep the stereo loop running through pairing and encoder warm-up.
sed 's/warmup = 60, samples = 300/warmup = 60, samples = 900/' "$source_dir/frames.cpp" > "$work/frames.cpp"
grep -q 'warmup = 60, samples = 900' "$work/frames.cpp"
"$cc++" -O2 -std=c++23 -fPIC -shared -static-libstdc++ -iquote .cache/deps/venture/src/runtime \
    "$work/game.o" "$work/frames.cpp" -landroid -llog -lEGL -lGLESv3 -ldl -Wl,--no-undefined -o "$libs/libtestgame.so"
for name in vrapi ovrplatformloader ovrplatform vrintegrationloader; do
    "$cc" -shared -fPIC "$source_dir/stub.c" -Wl,-soname,lib$name.so -o "$libs/lib$name.so"
done
aapt2 link -I "$ANDROID_HOME/platforms/android-37.2/android.jar" --manifest "$work/AndroidManifest.xml" -o "$work/unsigned.apk"
python3 - "$work" <<'PY'
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
import sys
base=Path(sys.argv[1])
with ZipFile(base/'unsigned.apk','a',ZIP_DEFLATED) as apk:
    for lib in sorted(base.glob('lib/*/*.so')):
        apk.write(lib,lib.relative_to(base))
PY
zipalign -f 4 "$work/unsigned.apk" "$work/aligned.apk"
keytool -genkeypair -keystore "$work/test.p12" -storepass android -alias fixture -keyalg RSA \
    -keysize 2048 -validity 7 -dname 'CN=Disposable PocketXR fixture'
apksigner sign --ks "$work/test.p12" --ks-pass pass:android --out "$out/fixture.apk" "$work/aligned.apk"
apksigner verify "$out/fixture.apk"
