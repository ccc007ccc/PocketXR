# Third-party code · 第三方代码

PocketXR is licensed under [GPL-3.0-or-later](../LICENSE), except where individual files specify otherwise. See [sources.json](sources.json) for upstream URLs, revisions, archive hashes and license identifiers. The [fetcher](../tools/build/fetch_sources.py) downloads dependencies under `.cache/deps/`, outside Git.

除单独标注的文件外，PocketXR 使用 [GPL-3.0-or-later](../LICENSE)。[依赖清单](sources.json)记录上游地址、固定版本、归档校验值及许可标识。[下载脚本](../tools/build/fetch_sources.py)将源码存入不提交的 `.cache/deps/`。

| Project | Use / 用途 | License / 许可 |
| --- | --- | --- |
| Monado | OpenXR runtime and compositor / 运行时与合成器 | [BSL-1.0](BSL-1.0.txt) |
| WiVRn | Streaming, handshake and adapted Quest receiver / 串流、握手和头显接收端 | GPL-3.0-or-later |
| [Blur Lab](https://github.com/ccc007ccc/blur-lab/tree/ff78b067d26ae5f9f2ff0b84330a98a6f41d6d91) | Adapted liquid glass shader and material presets / 通知玻璃着色器与材质预设移植 | [MIT](../android/shared/src/main/assets/licenses/blur-lab.txt) |
| Venture | Android compatibility and store integration / 安卓兼容层与商店接入 | GPL-3.0-or-later |
| ALVR, korejan/ALVR | ALVR and ALXR transports / 传输协议 | MIT |
| Boost.PFR | Reflection / 反射 | BSL-1.0 |
| OpenXR SDK, OpenSSL | XR API and cryptography / XR 接口与加密 | Apache-2.0 |
| curl | Networking / 网络通信 | curl |
| adblib | User-authorized local ADB reads during Quest import / 经用户授权从 Quest 读取 APK 与标准 OBB | BSD-3-Clause |
| nlohmann/json | JSON handling / 数据解析 | MIT |

The adapted Monado files retain their original notices: [compositor source](../native/runtime/pocketxr_compositor.c), [header](../native/runtime/pocketxr_compositor.h), [ActivityLifecycleListener](../android/app/src/main/java/org/freedesktop/monado/auxiliary/ActivityLifecycleListener.java) and [SystemUiController](../android/app/src/main/java/org/freedesktop/monado/auxiliary/SystemUiController.java). The [WiVRn handshake](../native/stream_server.cpp) credits Guillaume Meunier and Patrick Nicolas.

For Rust dependencies see [Cargo.lock](../native/alvr/Cargo.lock). The bundled ADB client license is at [adblib notice](../android/app/src/main/assets/licenses/adblib.txt). AndroidX, Compose, Material, Lucide and adblib dependencies are declared in the [app](../android/app/build.gradle) and [scene](../android/scene/build.gradle) build files. This is a source inventory, not a complete binary distribution notice. Keep upstream licenses and notices when redistributing builds. No prebuilt headset clients, games, proprietary system libraries or SDK binaries are included.

以上 Monado 改编文件及 WiVRn 握手代码保留上游署名。Rust 依赖见锁文件，Android 界面与图标依赖见两个模块的构建文件。此清单面向源码，不替代二进制分发所需的完整声明。分发构建产物时请保留相应许可和署名。仓库不包含预编译头显客户端、游戏、专有系统库或 SDK 二进制文件。
