#!/bin/sh
# Ubuntu only. Requires the built ARM64 libraries from build_compat_android.sh.
set -eu
cd "$(dirname "$0")/../.."
source_dir=tools/android/quest_java
out=.cache/build/quest-fixture
mkdir -p "$out"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
lib=$work/lib/arm64-v8a
mkdir -p "$lib" "$work/classes"
sdk=$ANDROID_HOME/platforms/android-37.2/android.jar
javac --release 11 -classpath "$sdk" -d "$work/classes" "$source_dir"/*.java
d8 --min-api 29 --lib "$sdk" --output "$work" "$work"/classes/*/*/*.class "$work"/classes/org/pocketxr/fixture/*.class
"$NDK_LLVM_HOME/bin/aarch64-linux-android29-clang++" -std=c++20 -DXR_USE_PLATFORM_ANDROID -Wall -Werror \
    -I.cache/deps/openxr-sdk/include -fPIC -shared -static-libstdc++ "$source_dir/probe.cpp" -ldl -o "$lib/libprobe.so"
names='openxr_loader ovrplatformloader'
target=java.apk
case "${1:-}" in
    --xr-only) names=openxr_loader; target=java-xr.apk ;;
    --split) names=openxr_loader; target=java-base.apk ;;
    '') ;;
    *) exit 2 ;;
esac
for name in $names; do
    "$NDK_LLVM_HOME/bin/llvm-strip" --strip-unneeded -o "$lib/lib$name.so" ".cache/build/compat-android/lib$name.so"
done
aapt2 link -I "$sdk" --manifest "$source_dir/AndroidManifest.xml" -o "$work/unsigned.apk"
if [ "$target" = java-base.apk ]; then
    # Only the configuration split contains native libraries. Sign the two
    # APKs together below and let Android extract the selected ABI normally.
    mkdir "$work/split"
    python3 - "$source_dir/AndroidManifest.xml" "$work/split/AndroidManifest.xml" <<'PY'
import sys
import xml.etree.ElementTree as xml
android = 'http://schemas.android.com/apk/res/android'
xml.register_namespace('android', android)
base = xml.parse(sys.argv[1]).getroot()
split = xml.Element('manifest', base.attrib, split='config.arm64_v8a')
xml.SubElement(split, 'application', {'{%s}hasCode' % android: 'false'})
xml.ElementTree(split).write(sys.argv[2], encoding='utf-8')
PY
    aapt2 link -I "$sdk" --manifest "$work/split/AndroidManifest.xml" -o "$work/split.apk"
fi
(cd "$work" && python3 - <<'PY'
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
with ZipFile('unsigned.apk','a',ZIP_DEFLATED) as apk:
    apk.write('classes.dex')
with ZipFile('split.apk' if Path('split.apk').exists() else 'unsigned.apk','a',ZIP_DEFLATED) as apk:
    for file in Path('lib/arm64-v8a').glob('*.so'):
        apk.write(file)
PY
)
keytool -genkeypair -keystore "$work/test.p12" -storepass android -alias fixture -keyalg RSA \
    -keysize 2048 -validity 7 -dname 'CN=Disposable PocketXR Java test'
sign_fixture() {
    zipalign -f 4 "$work/$1" "$work/aligned.apk"
    apksigner sign --ks "$work/test.p12" --ks-pass pass:android --out "$out/$2" "$work/aligned.apk"
    apksigner verify "$out/$2"
}
sign_fixture unsigned.apk "$target"
if [ "$target" = java-base.apk ]; then sign_fixture split.apk java-arm64.apk; fi
