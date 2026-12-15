# PocketXR

[English](README.md) · 简体中文 · [使用教程](docs/usage.zh-CN.md) · [构建说明](docs/build.zh-CN.md)

PocketXR 是实验性的 Android ARM64 XR 运行时。**手机**运行应用、渲染双眼画面并进行 HEVC 硬件编码，**Quest 头显**负责追踪、输入、解码、显示和声音。串流时不需要电脑。

## 第一次使用

1. 按[构建说明](docs/build.zh-CN.md)执行 `sh tools/build/build_android.sh`。默认版无需游戏文件。在手机上安装 **PocketXR** 和 **PocketXR Scene**，先打开 PocketXR。
2. 选择 **PocketXR Scene → 工具 → OpenXR → 离线 6 秒**。看到「场景测试通过」后，换 VrApi 再试一次。这一步无需 root、账号或头显。
3. 想在头显里看画面？两台设备连到同一个可信局域网，点「串流 60 秒」，在头显里打开兼容客户端。[配对、画质和排错](docs/usage.zh-CN.md)

## 支持范围

| 模式 | 条件 | 已验证范围 |
| --- | --- | --- |
| Scene | Android 10 及以上、ARM64、兼容的图形和 HEVC 硬件 | OpenXR 和 VrApi 双眼测试、Quest 3 串流 |
| 游戏直启 | 可选 `--direct` 构建、root、匹配的系统音频库和自有游戏 | Quest 版 VRChat `2026.4.2p3`（`1016070`）通过 WiVRn 实测，并非通用 APK 运行器 |

测试客户端：WiVRn `v26.11`、ALVR `v20.14.1`、ALXR `v0.85.0+nightly.2026.12.13`。骁龙 8 Elite 手机上的短测不保证其他机型兼容或持续帧率。两款应用均支持简体中文和英文。

**卸载 PocketXR 或更新已适配的游戏前，请退出游戏，在「总览」点「还原」。** 直启会切换游戏安装目录中的原生库。使用前请读[限制与恢复步骤](docs/usage.zh-CN.md)。仓库只发布源码，不包含游戏、账号数据或正式签名安装包。

## 开发索引

| 目录 | 内容 |
| --- | --- |
| `android/app`、`scene`、`shared` | 运行时服务与控制台、场景应用、共享主题和测试框架 |
| `native/runtime`、`compat`、`platform`、`alvr` | OpenXR 合成器、VrApi 适配、平台桥接、Rust 传输 |
| `tools/build`、`android`、`quest` | 依赖准备、构建、设备检查与头显工具 |
| `third_party`、`docs` | [锁定版本](third_party/sources.json)、[第三方声明](third_party/README.md)、[实测记录](docs/validation.zh-CN.md) |

[工作原理](docs/how-it-works.md) · [控制台](docs/control-center.md) · [画质设置](docs/streaming-settings.md) · [协议与实测](docs/streaming-backends.md) · [路线图](docs/roadmap.md)

[参与开发](CONTRIBUTING.md) · [安全与隐私](SECURITY.md) · [GPL-3.0-or-later](LICENSE)。第三方文件保留各自许可。本项目与 Meta、VRChat 和上游项目无隶属关系。
