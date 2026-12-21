# 开源 VR 串流方案与多协议接入

2026-12-15。PocketXR 支持 WiVRn v26.11、ALVR v20.14.1 和 ALXR v0.85.0+nightly.2026.12.13。手机运行一套 XR 运行时，按连接选择一种传输协议。当前没有同负载下的性能排名。

## 使用和自动选择

在 PocketXR 顶部选择游戏，到「串流」页选择「自动」（默认）或固定一个协议。ALVR 和 ALXR 默认使用 UDP，也可以按游戏选择 TCP。详情见[控制台](control-center.md)。打开相应的头显客户端即可。WiVRn 从头显连接手机的 TCP 9757，首次按原协议配对。ALVR 和 ALXR 在同一局域网广播发现；广播不可达时，可在游戏配置里填头显 IPv4。固定 IP 仅用于 ALVR 家族。自动模式下，已配对的 WiVRn 和能通过版本协商的 ALVR 家族客户端均可参与选择。

1. 未连接时只运行 WiVRn 监听和一份 UDP 9943 发现服务。后者识别兼容广播，主动建立到头显 TCP 9943 的连接，再验证首个控制包。固定协议时只初始化指定后端，ALVR 与 ALXR 仍须匹配所选版本。
2. 协商只试算尺寸。WiVRn 完成配对和追踪对时，或 ALVR/ALXR 完成 StreamReady 和媒体通道建立后，先就绪的会话独占传输和设置提交。失败的候选不会关掉其他监听，也不会覆盖活动会话。闲置的后端关闭发现套接字，等待状态变化。
3. 连接后共用追踪、输入、重置、音频和 MediaCodec。目标媒体端口为 ALVR 家族的 9944，局域网默认 UDP。WiVRn 以两条独立视频流发送，连接时选择 H.265、AV1 或 H.264，ALVR/ALXR 以一个编码器发送左右并排的 HEVC。未连接时不启动串流编码。
4. 断线时清理旧帧、追踪、PCM 和配置，自动模式恢复发现。下一次连接采用新的会话编号，过期编码回调被丢弃。捕获目录按连接分段；`active-backend.json` 标明当前协议、布局和分段位置。

## 验证结果

| 原版 Quest 3 客户端 | 场景证据 | 手机输出码流离屏核验 |
| --- | --- | --- |
| ALVR 20.14.1 | 9 秒远端 OpenXR 场景，649 帧头部有效，双手各 648 帧有效 | 658 帧完整解码，左右眼各 10 张对齐原图，最低 40.095 dB |
| ALXR 0.85.0 nightly | 12 秒远端 OpenXR 场景，865 帧头部有效，双手各 864 帧有效 | 871 帧完整解码，左右眼共 10 张对齐原图，最低 39.410 dB |

两次均使用默认自动发现、每眼 1548×1656、目标 72 Hz、总 30 Mbps。Quest 日志显示两款原版客户端启动了 HEVC 硬件解码器。比对使用应用帧时间找到对应合成帧，把测试场景的线性 GL_RGBA8 原图缩放和转换到 sRGB，再与拆分后的左右眼逐一比较。上述数量是手机捕获的合成码流解码帧数，不是头显实际显示帧数。早期 ALVR 运行的 transport-summary 含未使用 WiVRn 的空对象序列化错误；保留原件，当前版本已修复。两次实机记录早于新增的客户端反馈计数，不能据此声称通过了新版反馈门槛。

之后的离屏回环在同一服务进程模拟中断握手、ALVR → ALXR → WiVRn 和恢复发现，检查按键、头手姿态、左右振动、双向 PCM、视频与源追踪时间戳、IDR、反馈和重置。ALVR 回环用 TCP 避免同机 UDP 端口冲突，ALXR 回环使用 UDP 和上游 5% Reed-Solomon 纠错。原版 ALXR 对零校验分片不兼容，现复用其固定的 nanors 库；原版 Android 关键帧识别只接受类型 19，故对没有前导图像的 HEVC 类型 20 做兼容转换。模拟端验证不等同于人耳听音或手感确认。VRChat 进游戏、正常声音和真实麦克风的现场证据仍来自 WiVRn。当前两种新协议各提供单个控制器姿态，运行时用它作为握持与射线的共同来源，二者的精确偏移尚未现场校准。

## 方案选择

| 方案 | 公开实现与客户端 | PocketXR 接入判断 |
| --- | --- | --- |
| [ALVR](https://github.com/alvr-org/ALVR) | MIT；完整服务器、协议和 Quest 客户端；支持 Quest 1/2/3/3S/Pro 等 | 已接入。复用协议、网络与会话结构，手机采用自己的 XR 运行时及 MediaCodec，不需要运行 SteamVR |
| [ALXR](https://github.com/korejan/ALVR/wiki/ALXR-Client) | ALVR 分支的 OpenXR 客户端，另有原生 OpenXR 引擎；仍有活跃 nightly | 已接入。该分支与当前 ALVR 20 的协议和包布局不同，须使用匹配的分支服务器/薄后端 |
| [WiVRn](https://github.com/WiVRn/WiVRn) | GPL-3.0；Linux OpenXR 串流，Quest 客户端和协议公开 | 保留已有后端；改善我们自己的编码、排队和发送实现，方便与其他后端比较 |
| [Sunshine](https://github.com/SunshineStream/Sunshine) / [Moonlight](https://github.com/moonlight-stream/moonlight-android) | GPL-3.0；低延迟 GameStream 服务端与 Android 客户端 | 可参考媒体传输、码率和丢包恢复，也可扩展为平面串流。标准客户端缺少完整 VR 的头部/双手、每眼姿态/FOV 和 VR 重投影链路，不能直接替换 WiVRn 客户端 |
| [AMD ReLive VR](https://github.com/GPUOpen-LibrariesAndSDKs/Radeon-ReLive-VR) | 官方仓库主要提供说明和 APK，未提供可直接移植的完整协议源码；说明要求 AMD Adrenalin/Windows | 不列为可直接复用的开源后端 |

Virtual Desktop、Quest Link/Air Link 和 Steam Link VR 有名，但没有完整开放的 VR 串流协议及服务端/客户端实现供这条方案直接复用。VDXR 的 OpenXR 运行时源码已经公开，Steam Link 也有公开的硬件 SDK；这些组件不代表完整 VR 串流协议已开放。

## 版本与协议核对

ALVR 官方最新正式发行查到 `v20.14.1`，发布时间 2025-07-14，对应提交 `a9f6542fa507a841f40ab4f3fcb531427cd02550`；主仓库截至 2026-12-10 仍在更新。构建固定相应客户端和协议实现。

ALXR 最新 nightly 查到 `v0.85.0+nightly.2026.12.13`。其源码仓库 `korejan/ALVR` 在本次读取时提交为 `e5180484df8c04b03b26f5aff59a6bce255706f0`，`alvr_common` 包版本为 `18.30.0`，名字为 `ALXR`。它的输入包布局、握手与 ALVR 20 不同；nightly 的客户端版本号也不能直接当作 ALVR 协议版本号。ALXR 文档要求使用其分支提供的服务器。

ALVR 20 的 `alvr_packets` 定义了追踪、音频、视频、触觉和统计通道；控制消息使用 TCP 帧和 bincode 序列化，流通道使用分片以及可配置的 UDP/TCP。协议身份来自版本兼容规则的哈希，不能只把端口或名称改成 ALVR。

## 模块边界

`native/stream_backend.h` 定义统一的追踪、按钮、音频、视频、振动与状态接口。`native/stream_backend.cpp` 负责选择，WiVRn 仍沿用 `native/stream_server.cpp`；`native/alvr/` 通过 C ABI 接入两个上游分支的 packets、session、sockets。构建使用 `third_party/sources.json`、Cargo.lock 和固定子模块；`prepare_streaming_wires.py` 给缓存副本加上已连接套接字入口、控制消息长度上限和关闭检测。无需桌面 SteamVR 或虚拟声卡。

`native/runtime/render.cpp` 在同一个合成流程里选择编码布局。标准 SDR、有限范围、无注视点压缩；原始头显追踪时间戳与应用查询时间关联，并随着对应视频帧送回客户端。ALVR 20 处理独立按钮包、分片视频、解码配置和 ClientStatistics，ALXR 18 处理合并输入、旧版视频头、TimeSync 和校验包。两者都使用 48 kHz 游戏双声道和头显单声道 PCM。编码目标码率可从全局或独立配置在线更新。缺少参考帧时，发送端保留可解码的前缀，等待新的 IDR 帧再继续。恢复过程可通过[预览回环](control-center.md)逐包验证。

构建与离屏复现见 [Android 工具](../tools/android/README.md)。原版 APK 由 `tools/quest/fetch_streaming_clients.py` 根据版本下载并核对 SHA-256，不会启动头显。

### 编码和发送

合成器只保留一对待编码画面。WiVRn 独立眼流共用输入限额，单层投影重复时保留低频心跳与关键帧恢复。UDP 按局域网 MTU 分片并批量发送，拥塞时按眼维护可解码的参考链。ALVR 和 ALXR 每次从有界视频队列取一帧，并处理控制、声音和反馈。

在 OnePlus 上，已登记的 VRChat 使用 WiVRn 单投影且关闭手机预览时，运行时把编码输入 Surface 交给手机主应用进程。该进程复用硬件缓冲区，完成双眼 GPU 读取后回复。游戏进程继续处理编码输出、音频与网络。手机预览、复杂叠加层或外部提交失败会切回本地合成。切换可能导致一次编码器重建。无需新增 APK 或更改手机全局游戏设置。

视频提交使用 Android 的 `acquireUnstableContentProviderClient`。主应用被系统回收时，游戏可以继续运行。连接断开后会重建双眼编码器，若暂时无法重新连接，先在游戏进程内提交。主应用重新可用并回复两次状态查询后，运行时再尝试恢复跨进程提交。30 秒内连续两次断开时保留本地提交，避免频繁重建。恢复期间可能短暂停帧，本地提交可能再次受到手机游戏限帧影响。

## 当前性能能说明什么

### OnePlus PJZ110 与 Quest 3 短测

WiVRn 双路 HEVC，每眼 3096×3312，150% 渲染比例，头显 90 Hz，测试时设置双眼总码率 100 Mbps，手机预览关闭。按头显反馈匹配同一显示时刻、同一帧的左右眼，剔除空图和重复源时间戳。游戏场景和无线链路会变化，以下为各轮观察结果。

| VRChat 采样区间 | 游戏提交 FPS | 头显不同源画面 FPS | 双眼提交等待中位数 |
| --- | ---: | ---: | ---: |
| 旧版前 37 秒 | 27.59 | 26.92 | 31.11 ms |
| 新版前 37 秒 | 46.46 | 39.41 | 0.74 ms |
| 新版第 30–75 秒 | 49.00 | 44.36 | 0.73 ms |

新版这轮合成日志跨度 83.18 秒，3,707 次提交均经过主应用进程。按头显首尾有效画面时间计算，全程显示 41.31 FPS。第 20–25 秒游戏只提交 7.4 FPS。第 60–65 秒网络耗时 p95 达 57.8 ms。加载和网络抖动仍可能导致卡顿。头显反馈中的显示时刻是预测值，不能用于证明光学延迟下降。

单独模拟主应用进程退出，游戏保持原进程，切换本地提交时两次双眼显示间隔约 367 ms。测试重新唤起主应用后，运行时恢复跨进程提交。ColorOS 可能限制自动唤起，此时本地提交约 30 FPS。切换时不启动额外 Activity，以免暂停 Unity。

独立 VrApi 测试场景采用相同分辨率，20 秒性能轮显示 75.64 FPS。另一次画质测试解码左右眼各 769 帧，各核对 6 张原图，最低 RGB PSNR 为 41.47 dB。画质轮为采样增加等待，未纳入帧率。以上短测不包含手柄交互和长期温控验收。

### 早期记录

用户认为当前体验不如其他方案，值得对比。但现有结果不能判定 WiVRn 协议本身劣于 ALVR。

早期 VRChat 记录中，游戏后段实际提交约 30–33 FPS，目标串流/显示为 72 Hz。编码重复显示的图像不能提高游戏的实际渲染速度。那次 WiVRn 测试采用两路独立 HEVC 和固定目标码率。当前版允许手动在线修改双眼总码率。详见[串流设置](streaming-settings.md)。

重新分析同一轮已保存的反馈，得到以下近似时间，没有新增头显测试：

| 同一设备时间基准内的区间 | p50 | p95 |
| --- | --- | --- |
| Surface 提交到编码输出（含排队等） | 18.669 ms | 35.594 ms |
| 编码输出到服务端开始发送 | 0.242 ms | 16.603 ms |
| 客户端首个到最后一个分片 | 0.047 ms | 11.657 ms |
| 客户端交给解码器到解码返回 | 5.280 ms | 13.068 ms |
| 客户端解码返回到 blit | 9.018 ms | 34.888 ms |

这些区间来自不同帧样本，不能相加为端到端延迟；分片接收跨度也不是单向网络延迟。blit 和预测显示时间不是光学 motion-to-photon 测量。原始汇总在 `artifacts/streaming-research/existing-wivrn-timing.json`。

ALVR 已有网络分片缓冲复用、动态码率及编码/网络/解码延迟限制器，值得复用。合并视频能改变编码器/解码器调度成本，但性能收益需要同眼图尺寸、刷新率、码率和同游戏负载比较；不能根据协议名称保证变快。这些优化也可应用到现有后端。

新协议的游戏实测与同负载性能对比需另择空闲时间。用户游戏期间只运行本机离屏测试。

## 核对过的源码

- [ALVR v20.14.1 发行](https://github.com/alvr-org/ALVR/releases/tag/v20.14.1)、[服务器核心 C API](https://github.com/alvr-org/ALVR/blob/a9f6542fa507a841f40ab4f3fcb531427cd02550/alvr/server_core/src/c_api.rs)。
- [ALVR 包定义](https://github.com/alvr-org/ALVR/blob/a9f6542fa507a841f40ab4f3fcb531427cd02550/alvr/packets/src/lib.rs)、[流分片](https://github.com/alvr-org/ALVR/blob/a9f6542fa507a841f40ab4f3fcb531427cd02550/alvr/sockets/src/stream_socket.rs)、[码率管理](https://github.com/alvr-org/ALVR/blob/a9f6542fa507a841f40ab4f3fcb531427cd02550/alvr/server_core/src/bitrate.rs)。
- [ALXR 文档](https://github.com/korejan/ALVR/wiki/ALXR-Client)、[nightly 发行](https://github.com/korejan/ALXR-nightly/releases)、[分支包定义](https://github.com/korejan/ALVR/blob/e5180484df8c04b03b26f5aff59a6bce255706f0/alvr/sockets/src/packets.rs)、[分支版本](https://github.com/korejan/ALVR/blob/e5180484df8c04b03b26f5aff59a6bce255706f0/alvr/common/Cargo.toml)。
- [Sunshine](https://github.com/SunshineStream/Sunshine)、[Moonlight Android](https://github.com/moonlight-stream/moonlight-android)、[AMD ReLive VR 仓库](https://github.com/GPUOpen-LibrariesAndSDKs/Radeon-ReLive-VR)、[VDXR 源码](https://github.com/mbucchia/VirtualDesktop-OpenXR)、[Steam Link 硬件 SDK](https://github.com/ValveSoftware/steamlink-sdk)。

公开源码快照保存在 `.cache/streaming-research`；选择结果和引用哈希保存在 `artifacts/streaming-research/research-summary.json`。
