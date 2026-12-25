# Security and privacy · 安全与隐私

PocketXR is experimental. Prefer the default [Scene build](docs/build.md) for evaluation. Use only trusted devices on a private LAN. Do not forward streaming or ADB ports. Keep wireless ADB on a trusted private network and revoke debugging authorization on shared devices. Video, tracking, controller input and optional audio may pass between the phone and headset. Stop audio sharing and sign out when using a shared phone.

Direct launch requires root. It changes installed native libraries. Back up your data, use only your own supported installation and [restore](docs/usage.md) before updating the game or removing PocketXR. If verification fails, keep the backups and stop. Do not publish game APKs, keys, account details, pairing codes, device addresses, private captures or raw diagnostics.

The optional V4L2 backend also needs root. PocketXR launches the packaged Qualcomm encoder helper for a registered game or a matching signed Scene. The helper receives buffers over a private socket and has no network listener. Keep Auto or MediaCodec selected to avoid starting it.

The optional ColorOS hotspot switch is off by default. Its root helper checks the streaming app's identity, active connection, hotspot interface and thermal policy before temporarily changing the hotspot transmit queue. This affects every connected device and can increase heat and battery drain. The helper leaves system thermal settings and emergency shutdown protection intact. It checks for newer system rules before restoring the previous limit. If recovery fails, stop streaming and restart the hotspot.

For sensitive issues, use **Security → Report a vulnerability** on GitHub if available. Otherwise open an issue requesting a private contact channel without disclosing details. Include the affected commit and environment in the private report.

## 中文

项目处于实验阶段。建议先使用 [Scene 默认版](docs/build.zh-CN.md)。仅在受信任的私有局域网中连接自己的设备，不要向公网转发串流或 ADB 端口。无线 ADB 仅用于可信私有网络，共用头显请撤销调试授权。手机和头显之间可能传输画面、追踪、手柄输入和可选音频。共用手机时，使用后请停止音频共享并退出登录。

可选的游戏直启需要 root，会切换已安装的原生库。请先备份数据，仅使用自己有权使用且受支持的安装包。更新游戏或卸载 PocketXR 前先[还原](docs/usage.zh-CN.md)。校验失败时请保留备份、停止操作。不要公开 APK、密钥、账号、配对码、设备地址、私有采集或原始诊断日志。

可选的 V4L2 后端也需要 root。PocketXR 为已登记的游戏或同签名 Scene 启动主包内的高通编码助手。助手通过私有套接字接收缓冲区，不监听网络端口。选择自动或 MediaCodec 时不会启动该助手。

ColorOS 热点开关默认关闭。PocketXR 校验串流应用身份后，root 助手会核对实际连接、热点接口和高温策略，再临时调整热点发送队列。该操作影响所有热点设备，可能增加发热和耗电。系统温控配置和紧急关停保护保持原样。恢复原上限前会核对系统有无下发新规则。若无法确认恢复，请停止串流并重启热点。

敏感问题请通过 GitHub 的 **Security → Report a vulnerability** 私下报告。若没有该入口，只在 Issue 中请求私下联系方式，不要公开细节。私下报告时请附受影响的提交号和环境。
