# PocketXR 构建说明

[English](build.md) · [使用教程](usage.zh-CN.md)

日常使用请从[同一版本](https://github.com/ccc007ccc/PocketXR/releases/latest)下载手机端和 Quest 接收端。Scene 仅用于开发测试，游戏不依赖它。

## 环境

验证环境是手机上的真实 root Ubuntu ARM64/glibc chroot。构建宿主需要 root 不代表运行 Scene 需要 root。依赖安装、编译和离线检查都在 Ubuntu 内完成，不在 Termux 的 Bionic 环境编译。复用已运行的 chroot，Android 目标程序只在 Android 下执行。其他 Linux 宿主尚未验证。

| 组件 | 实测配置 |
| --- | --- |
| Android | SDK 平台 37.2、Build Tools 37.0.0、NDK 30.0.16248370，目标 ARM64，最低 API 29 |
| 宿主 | JDK 21、PATH 中的 Gradle 9.8.0、CMake 4.2.3、Ninja、C++23 编译器、Git、curl、make、Perl、pkg-config、Eigen3、glslangValidator、SPIR-V 工具 |
| Python | 3.12 及以上、Jinja2、Mako；采集验证另需 NumPy、Pillow 和 FFmpeg |
| Rust | 脚本在 `.cache/` 自动准备 1.93.1 与 `aarch64-linux-android` 目标 |

手机上的 Linux ARM64 SDK、NDK 工具属于社区或本地构建，仓库不附带工具链。配置 `ANDROID_HOME`、`ANDROID_NDK_HOME`、`NDK_LLVM_HOME`（NDK 中 `toolchains/llvm/prebuilt/<宿主>` 目录）。不要把 NDK 的 `bin` 放在普通编译器之前。ARM64 宿主还要在用户级 `gradle.properties` 将 `android.aapt2FromMavenOverride` 指向本机可执行的 AAPT2。使用系统 CMake 时，本机 `android/local.properties` 示例：

```properties
sdk.dir=/mnt/termux-home/code/toolchains/android-sdk
cmake.dir=/usr
```

## 默认版

```sh
git clone https://github.com/ccc007ccc/PocketXR.git
cd PocketXR
sh tools/build/build_android.sh
```

首次构建需联网，预留数 GB 空间和八路编译所需内存。脚本自动获取[固定版本依赖](../third_party/sources.json)、交叉编译 OpenSSL、准备 Rust、构建运行时与兼容层并运行 Gradle。不依赖游戏文件。不能只运行 Gradle 跳过原生构建。Debug 包仅供开发使用，Release 不预设签名。

普通 Debug 构建生成手机主包，含通用 OpenXR、VrApi、VRIntegration 和 Platform SDK 组件。无需 VRChat 文件即可测试[通用直启](usage.zh-CN.md)。开发测试 Scene 仍是独立应用。Release 构建还会生成独立的 Quest 接收端，共两个正式 APK。

手机调试包位于 `android/app/build/outputs/apk/debug/app-debug.apk`。用文件管理器安装，或在 ADB 宿主用 `adb devices` 确认手机序列号，替换以下命令里的 `PHONE_SERIAL`。

```sh
adb -s PHONE_SERIAL install -r android/app/build/outputs/apk/debug/app-debug.apk
```

### 可选的 Scene 测试

需要独立 OpenXR 和 VrApi 测试场景时，在 Ubuntu 的构建命令加上 `--with-scene`。直启版使用 `sh tools/build/build_android.sh --direct --with-scene`，后续 Gradle 命令也要带上 `-Ppocketxr.direct=true`。两个包都装在手机上。头显使用 PocketXR 接收端。

```sh
adb -s PHONE_SERIAL install -r android/scene/build/outputs/apk/debug/scene-debug.apk
```

开发版只有在 Scene 同签名时才显示它的游戏配置。用[测试脚本](../tools/android/README.md)运行 OpenXR 和 VrApi 离屏测试。普通工具页没有 Scene 测试区域。

### 单独构建头显端

Ubuntu 还需 gettext、librsvg2-bin 和 bsdextrautils。运行 `sh tools/build/build_receiver.sh` 后运行 `gradle -p android :receiver:assembleDebug`。将 `android/receiver/build/outputs/apk/debug/receiver-debug.apk` 安装到头显。构建从固定的 WiVRn v26.11 生成独立源码目录，校验依赖归档，不修改共享的 WiVRn 源码。

## VRChat 直启版

在通用组件之外额外适配[固定游戏和音频库](../native/game_setup.cpp)。请仅使用有权使用的文件。将自有 Quest 版 VRChat `1016070` 单 APK 放在 `private/quest/vrchat/base.apk`。在 **Android/Termux** 项目根目录准备系统库：

```sh
mkdir -p private/device
cp /system/lib64/libaaudio.so private/device/libaaudio.so
```

回到 **Ubuntu**，执行 `sh tools/build/build_android.sh --direct`。也可用 `POCKETXR_AAUDIO` 指定同一系统库的可读路径，旧工作区兼容 `.cache/audio-api-audit/libaaudio-system.so`。启用时还会校验实际设备和游戏。两种构建写入相同 APK 路径；切回默认版会排除 VRChat 专用的 Unity 和 AAudio 代理，保留通用组件。后续单独运行 Gradle 构建直启版需加 `-Ppocketxr.direct=true`。

## 发布构建

准备好上面的直启输入后执行 `sh tools/build/build_android.sh --release`。脚本同时构建手机端和头显端并运行 Lint。输出分别为 `android/app/build/outputs/apk/release/app-release-unsigned.apk` 和 `android/receiver/build/outputs/apk/release/receiver-release-unsigned.apk`。使用已获授权的同一正式密钥给两个包签名，校验包名、版本号和证书。仓库不保存签名密钥。正式证书 SHA-256 为 `45423ccc6e7abf8698aa98f9141ebe538716d82fadb2fb3bcad42ee593f87703`。发布 GitHub Release 时同时附上两个 APK 和 `SHA256SUMS`。构建脚本不会自行发布。

维护者配置 `POCKETXR_KEYSTORE` 和可选的 `POCKETXR_KEY_ALIAS` 后执行 `sh tools/build/sign_release.sh`，如需附上已核对的适配器源码和许可，签名前把 `POCKETXR_SOURCE_EXTRAS` 指向准备好的 Source-extras.zip。两个包、可选源码附件和 SHA256SUMS 保存在 `artifacts/release/v版本号/`。推送对应标签后，只有显式执行 `sh tools/build/publish_release.sh v版本号 release-notes.md` 才会验证证书、版本和校验和并创建 GitHub Release。

## 验证与排错

```sh
sh tools/check.sh
gradle --no-daemon -p android :app:assembleDebugAndroidTest :scene:assembleDebugAndroidTest :app:lintDebug :scene:lintDebug
sh tools/build/build_streaming_probes.sh
```

第一项只做宿主检查，最后一项构建 Android 探针并运行 Rust 单元测试。设备验证见[测试协议](../tools/android/README.md)。部分测试会更新安装调试包或占用前台，游玩时不要运行。

- 缺少 `libcrypto.a`：执行 `sh tools/build/prepare_dependencies.sh`，检查 `.cache/build/openssl-logs/`。
- 宿主程序无法执行：用 `file` 核对 AAPT2、Clang 和 CMake 架构，确认 chroot 内路径。
- 搬迁项目后：CMake 记录绝对路径，请使用新的构建目录。不要分发 `.cache/`、`private/`、`artifacts/`、本机配置、签名密钥和诊断采集。

每次 GitHub Release 都必须提供简体中文和英文说明，分别使用 `## 简体中文` 和 `## English` 标题。
