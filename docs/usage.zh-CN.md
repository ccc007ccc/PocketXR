# 第一次玩 VRChat

[English](usage.md) · [首页](../README.zh-CN.md)

准备一台已 root 的 ARM64 安卓手机（Android 10 及以上）和 Quest 头显。手机上需已安装自有 Quest 版 VRChat `2026.4.2p3`（`1016070`），不是安卓手机版。

1. **安装**：手机装 [PocketXR](https://github.com/ccc007ccc/PocketXR/releases/latest/download/PocketXR.apk)，头显装 [WiVRn](https://github.com/WiVRn/WiVRn/releases/download/v26.11/WiVRn-release.apk)。连同一个 Wi-Fi。
2. **启用**：备份数据，退出游戏。打开 PocketXR → VRChat → 总览 → **启用直启**。允许 root，等到显示「已启用直启」。
3. **开玩**：点 **启动游戏**。头显打开 WiVRn，连接手机屏幕上的地址，首次输入配对码。以后直接点手机上的 VRChat 图标。

**更新游戏或卸载 PocketXR 前**：退出游戏，点「总览 → 还原 → 确认还原」。如果还原失败，保留应用和备份，不要手动删文件。

## 遇到问题？

- **提示不匹配**：游戏版本或手机系统音频库暂不支持，不要强行替换。
- **要求平台登录**：进入「工具 → Quest 账号」，用自己的 Meta 账号登录。
- **连不上**：确认两台设备在同一个非访客 Wi-Fi，手动输入手机地址，端口 `9757`。
- **画面卡顿**：在「画面」选 50%、72 Hz，保存后重启游戏。
- **装过开发版**：签名不同，无法覆盖安装。先在旧版还原游戏并备份设置，再卸载旧版。
