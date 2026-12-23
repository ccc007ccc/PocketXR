# PocketXR

[English](README.md) · 简体中文

用安卓手机运行 Quest 版 VRChat，戴上头显玩。不需要电脑。

**先看是否支持：** 已 root 的 ARM64 手机（Android 10 及以上），已安装自有 Quest 版 VRChat `2026.4.2p3`（`1016070`）。目前只验证过骁龙 8 Elite 手机和 Quest 3。游戏或手机系统音频库不匹配时无法启用。

## 快速开始

[下载手机端](https://github.com/ccc007ccc/PocketXR/releases/latest/download/PocketXR.apk) · [下载 Quest 接收端](https://github.com/ccc007ccc/PocketXR/releases/latest/download/PocketXR-Receiver.apk)

1. 手机安装 `PocketXR.apk`，头显安装同一版本的 `PocketXR-Receiver.apk`，连接同一 Wi-Fi。
2. 备份数据，退出游戏。打开 PocketXR → VRChat → 首页 → **启用直启**，允许 root。
3. 点 **启动游戏**。在头显打开 PocketXR Receiver，添加手机显示的地址，首次输入配对码。

以后直接点手机上的 VRChat 图标即可。**更新游戏或卸载 PocketXR 前，退出游戏，点「首页 → 管理游戏（…）→ 还原」。**

在「画面」分别调整游戏渲染和串流上限，在「串流」设置码率。自动码率默认关闭，打开后可单独设置目标和上限。用「首页 → 我的预设 → 新建」保存常用组合。继续使用 WiVRn、ALVR 或 ALXR 的用户，请先在「串流」打开兼容开关，保存并重启游戏。

[使用与排错](docs/usage.zh-CN.md) · [版本记录](https://github.com/ccc007ccc/PocketXR/releases) · [工作原理](docs/how-it-works.md)

[通知镜像与第三方 GPU 驱动](docs/notifications-and-drivers.zh-CN.md)

<details>
<summary>开发与开源</summary>

[源码构建](docs/build.zh-CN.md) · [实测记录](docs/validation.zh-CN.md) · [画质设置](docs/streaming-settings.md) · [协议](docs/streaming-backends.md) · [贡献](CONTRIBUTING.md) · [安全](SECURITY.md) · [第三方声明](third_party/README.md) · [GPL-3.0-or-later](LICENSE)

开发版还可从「游戏库」试用其他 ARM64 OpenXR 和 VrApi 应用，详见[使用与限制](docs/usage.zh-CN.md)。支持从已授权的 Quest 导入游戏，另提供实验性的商店入口。安装成功后仍需核对游戏版本与直启支持。

PocketXR 是独立的实验性项目，与 Meta、VRChat 和上游项目无隶属关系，不提供游戏或账号。

</details>
