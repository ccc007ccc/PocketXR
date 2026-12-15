# PocketXR

[English](README.md) · 简体中文

用安卓手机运行 Quest 版 VRChat，戴上头显玩。不需要电脑。

**先看是否支持：** 已 root 的 ARM64 手机（Android 10 及以上），已安装自有 Quest 版 VRChat `2026.4.2p3`（`1016070`）。目前只验证过骁龙 8 Elite 手机和 Quest 3。游戏或手机系统音频库不匹配时无法启用。

## 三步开始

1. **安装**：手机装 [PocketXR.apk](https://github.com/ccc007ccc/PocketXR/releases/latest/download/PocketXR.apk)，头显装 [WiVRn](https://github.com/WiVRn/WiVRn/releases/download/v26.11/WiVRn-release.apk)。连同一个 Wi-Fi。
2. **启用**：备份数据，退出游戏。打开 PocketXR → VRChat → 总览 → **启用直启**，允许 root。
3. **连接**：点 **启动游戏**。在头显打开 WiVRn，连接手机显示的地址，首次输入配对码。

以后直接点手机上的 VRChat 图标即可。**更新游戏或卸载 PocketXR 前，退出游戏，点「总览 → 还原」。**

[使用与排错](docs/usage.zh-CN.md) · [版本记录](https://github.com/ccc007ccc/PocketXR/releases) · [工作原理](docs/how-it-works.md)

<details>
<summary>开发与开源</summary>

[源码构建](docs/build.zh-CN.md) · [实测记录](docs/validation.zh-CN.md) · [画质设置](docs/streaming-settings.md) · [协议](docs/streaming-backends.md) · [贡献](CONTRIBUTING.md) · [安全](SECURITY.md) · [第三方声明](third_party/README.md) · [GPL-3.0-or-later](LICENSE)

PocketXR 是独立的实验性项目，与 Meta、VRChat 和上游项目无隶属关系，不提供游戏或账号。

</details>
