# Build PocketXR

[简体中文](build.zh-CN.md) · [User guide](usage.md)

Use the phone and headset APKs from the [same release](https://github.com/ccc007ccc/PocketXR/releases/latest). Only developers need the Scene test app.

## Environment

The reference host is Ubuntu ARM64/glibc in a real rooted Android chroot. This is the **build host**; the Scene app does not require root. Run Linux commands in Ubuntu, not Termux/Bionic. Reuse an existing chroot session. Run Android binaries only under Android. Other Linux hosts are not yet validated.

| Component | Tested configuration |
| --- | --- |
| Android | SDK platform 37.2, Build Tools 37.0.0, NDK 30.0.16248370; ARM64 target, minimum API 29 |
| Host | JDK 21, Gradle 9.8.0 on PATH, CMake 4.2.3, Ninja, host C++23 compiler, Git, curl, make, Perl, pkg-config, Eigen3, glslangValidator, SPIR-V tools |
| Python | 3.12+ with Jinja2 and Mako; NumPy, Pillow and FFmpeg for capture tests |
| Rust | 1.93.1 and `aarch64-linux-android`, prepared automatically under `.cache/` |

Use host-native tools. The ARM64 Linux SDK/NDK binaries used for the reference build are community/local builds and are not bundled. Set `ANDROID_HOME`, `ANDROID_NDK_HOME` and `NDK_LLVM_HOME` (the NDK `toolchains/llvm/prebuilt/<host>` directory). Do not put its `bin` before host compilers. On ARM64 configure `android.aapt2FromMavenOverride` in your **user** `gradle.properties` to point at the host-native `aapt2`. For a system CMake, create ignored `android/local.properties` with the actual SDK path and `cmake.dir=/usr`.

## Default build

```sh
git clone https://github.com/ccc007ccc/PocketXR.git
cd PocketXR
sh tools/build/build_android.sh
```

The first build requires network access, several GB of storage and enough memory for eight compile jobs. It fetches [pinned sources](../third_party/sources.json), builds Android OpenSSL, sets up Rust, builds the runtime and adapters and runs Gradle. No private input is required. Gradle alone cannot prepare the native dependencies. Debug APKs are signed for development only. Release signing is not configured.

The default debug build creates the phone app with experimental OpenXR, VrApi, VRIntegration and Platform SDK support. [Generic launch](usage.md) needs no VRChat files. The developer Scene app remains separate. A release build also compiles the independent Quest receiver and creates two release APKs. For ADB, use `adb devices` to identify the phone and replace `PHONE_SERIAL` in this command.

```sh
adb -s PHONE_SERIAL install -r android/app/build/outputs/apk/debug/app-debug.apk
```

### Optional Scene tests

Add `--with-scene` to the build command in Ubuntu to build the independent OpenXR and VrApi test app. For a phone with direct launch enabled, use `sh tools/build/build_android.sh --direct --with-scene` and keep `-Ppocketxr.direct=true` on subsequent Gradle commands. The headset uses its streaming client. Both debug APKs belong on the phone.

```sh
adb -s PHONE_SERIAL install -r android/scene/build/outputs/apk/debug/scene-debug.apk
```

Only debug builds show the matching signed Scene profile. Run the [offscreen tests](../tools/android/README.md) to check OpenXR and VrApi.

### Quest receiver

Install gettext, librsvg2-bin and bsdextrautils in Ubuntu. Run `sh tools/build/build_receiver.sh` followed by `gradle -p android :receiver:assembleDebug`. Install `android/receiver/build/outputs/apk/debug/receiver-debug.apk` on Quest. The script prepares a separate source tree from pinned WiVRn v26.11 and verifies dependency archives.

## VRChat direct launch

This optional local build is specific to the [pinned game and system library](../native/game_setup.cpp). Only use inputs you are authorized to use. Put your own Quest VRChat `1016070` single APK at `private/quest/vrchat/base.apk`. From **Android/Termux** in the project root, prepare the phone input:

```sh
mkdir -p private/device
cp /system/lib64/libaaudio.so private/device/libaaudio.so
```

Then in **Ubuntu** run `sh tools/build/build_android.sh --direct`. `POCKETXR_AAUDIO` can select another readable path to the same library. Older workspaces can reuse `.cache/audio-api-audit/libaaudio-system.so`. The runtime still verifies the actual device and game at activation. Switching back to the default build omits the VRChat-specific Unity and AAudio proxies and keeps the shared components. Both modes write to the same main APK path. For subsequent direct Gradle commands include `-Ppocketxr.direct=true`.

## Release build

With the direct inputs above, `sh tools/build/build_android.sh --release` builds, lints and checks the unsigned phone and receiver APKs. Do not distribute debug builds or private inputs.

Maintainers can set `POCKETXR_KEYSTORE` and optionally `POCKETXR_KEY_ALIAS`, then run `sh tools/build/sign_release.sh` for the official signing identity. To include reviewed adapter sources and notices, set `POCKETXR_SOURCE_EXTRAS` to the path of the prepared Source-extras.zip before signing. The APKs, optional archive and SHA256SUMS are stored together under `artifacts/release/vVERSION/`. After pushing the corresponding tag, `sh tools/build/publish_release.sh vVERSION release-notes.md` checks package names, versions, the pinned certificate and all checksums before creating a GitHub release. No build step publishes files.

## Checks and recovery

```sh
sh tools/check.sh
gradle --no-daemon -p android :app:assembleDebugAndroidTest :scene:assembleDebugAndroidTest :app:lintDebug :scene:lintDebug
sh tools/build/build_streaming_probes.sh
```

The first command runs host checks only. The last builds Android probes and runs the Rust unit tests. For on-device checks see [the test protocol (Chinese)](../tools/android/README.md); some tests reinstall debug packages or use the foreground. Do not run them during play.

- Missing `libcrypto.a`: run `sh tools/build/prepare_dependencies.sh`; inspect `.cache/build/openssl-logs/`.
- Host executable errors: check `file` on AAPT2, Clang and CMake, and verify the SDK paths inside the chroot.
- Moved checkout: CMake records absolute paths. Use a fresh build directory. Never distribute `.cache/`, `private/`, `artifacts/`, local settings, signing keys or diagnostic captures.

Every GitHub Release must include both Simplified Chinese and English release notes. Use `## 简体中文` and `## English` headings in the notes file.
