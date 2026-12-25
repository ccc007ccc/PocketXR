# 开源 VR 串流方案与多协议接入

从 v0.4.0 起，手机端和头显端分别安装。头显端基于固定的 WiVRn v26.11 客户端，调整了双眼选帧与解码参数，使用独立应用包名、协议版本和配对记录。版本检查可以区分原版客户端，不验证 APK 的签名身份。

## 接收端模式

默认只接受 PocketXR 接收端，从头显手动添加手机的地址和端口 9757，首次输入配对码。游戏运行时才启动监听。打开「串流 → 兼容其他串流协议」并保存，重启游戏后同时允许 WiVRn v26.11、ALVR v20.14.1 和 ALXR v0.85.0+nightly.2026.12.13。第三方客户端可能卡顿、延迟升高或缺少部分功能。旧配置不会自动打开兼容开关。

1. 默认只有 9757 监听。兼容模式下，PocketXR 和 WiVRn 共用这个端口，另启 UDP 9943 发现 ALVR 家族。广播不可达时可指定头显 IPv4。
2. 协商只试算尺寸。PocketXR 或 WiVRn 完成配对和追踪对时，或 ALVR/ALXR 完成 StreamReady 和媒体通道建立后，先就绪的会话独占传输和设置提交。失败的候选不会关掉其他监听，也不会覆盖活动会话。闲置的后端关闭发现套接字，等待状态变化。
3. 连接后共用追踪、输入、重置和音频，默认使用 MediaCodec。目标媒体端口为 ALVR 家族的 9944，局域网默认 UDP。PocketXR 和 WiVRn 以两条独立视频流发送，连接时选择 H.265、AV1 或 H.264，其中 H.265 和 H.264 还可使用[实验性 V4L2 后端](streaming-settings.md#编码后端)。ALVR/ALXR 以一个编码器发送左右并排的 HEVC。未连接时不启动串流编码。
4. 断线时清理旧帧、追踪、PCM 和配置，兼容模式恢复发现。下一次连接采用新的会话编号，过期编码回调被丢弃。捕获目录按连接分段；`active-backend.json` 标明当前协议、布局和分段位置。

## 注视点处理与编码提交

游戏端的固定注视点由 `game_foveation.cpp` 在识别双眼投影后设置。Adreno 830 实测在共享 EGL 上下文写入参数、回读成功，游戏仍可全分辨率着色。当前实现只在游戏绑定的上下文中更新纹理参数，保留原纹理绑定。双眼数组的硬件分块可能共用，因此每层同时保护两个光轴。驱动启用位不可随意清除，关闭时把最低像素密度恢复到 1。相关接口见 [Khronos 的 GL_QCOM_texture_foveated](https://registry.khronos.org/OpenGL/extensions/QCOM/QCOM_texture_foveated.txt)。

游戏提交眼图后，手机在同一个片元着色器内做目标尺寸采样、所需的 sRGB 转换以及颜色缩放和偏移。

- MediaCodec 本地和跨进程路径都直接画到编码器输入 Surface。硬件内部的 RGB 到 YUV 转换不在这个着色器中。跨进程路径在两眼交换缓冲后仍有 GPU 同步等待。
- V4L2 默认先将同样的合成画面写到 RGBA 目标，再由 GPU 转成 NV12，通过 DMA-BUF 提交。单投影层且关闭手机预览时可实验性地合并缩放与 NV12 转换，默认关闭。
- 两条路径仍按每路完整编码帧取出数据并分包。接收端可以在收包时填充输入缓冲区，`android_decoder.cpp` 在 `partial` 时返回，完整帧才进 MediaCodec。真正边编边发需要验证编码器能否提前交付切片，还要处理丢片、时间戳、帧结束和解码器能力。

### 高通低延迟与切片实验

2026-12-22，在 OnePlus PJZ110 和 Quest 3 上用独立探针短测。v0.4.0 仍按单眼整帧输出和解码，先完成的一只眼可以先发。以下厂商选项没有作为新默认值启用。

- 手机 MediaCodec 请求 `latency=0`、`priority=0`、关闭 B 帧并使用 CBR。额外请求 `vendor.qti-ext-enc-low-latency.enable=1` 后，每眼 1548×1656 的两轮编码中位耗时从 8.46–9.66 ms 变为 8.13–8.24 ms，每眼 2064×2208 从 12.41–12.70 ms 变为 12.53–13.18 ms。两组分别以每秒 72、60 张测试图输入，编码配置为双眼 100 Mbps、90 Hz。没有观察到跨尺寸稳定收益。V4L2 已按驱动名称匹配并尝试开启 `LOWLATENCY_MODE=1` 和 `PRIORITY=0`，本机独立探针能读回这两个值。
- Quest 3 的高通 AVC、HEVC 和 AV1 普通与低延迟解码器均报告 `partial-frame=false`，低延迟组件另有厂商切片参数。双眼 HEVC 使用同一批录制的测试图回放，计时从提交输入到 ImageReader 获取图像，跳过每眼前 90 帧。1548×1656、90 FPS、每眼 450 帧时，普通组件加运行时低延迟请求的中位数为 5.62–5.66 ms，指定低延迟组件并请求低延迟时为 6.78–6.99 ms。2064×2208、72 FPS、每眼 360 帧时分别为 7.71–7.74 和 8.30–8.74 ms，普通组件不发请求为 7.64–7.69 ms。返回成功不能证明降低了延迟。此处不含网络、重投影和屏幕扫描。
- 手机 HEVC 硬编在 1548×1656、60 FPS、双眼 60 Mbps 下，单独打开厂商低延迟及切片输出，分别以间隔参数 4096 和 2048 得到每眼每帧 3 片和 6 片。每种两轮，每轮 360 帧，剔除前 60 帧。按单眼时间戳归组，首片到末片中位间隔为 2.01–2.03 和 2.74–2.76 ms。每片共用同一时间戳，输出标志未明确标记末片。现有完整帧检查会报后续片时间戳不匹配。若要提前发送，需要独立处理帧边界、丢片和关键帧，间隔不能直接当成端到端收益。
- 把同一段三切片 HEVC 按整帧提交时，普通和低延迟解码器每眼都输出 42/42 帧。改为每片独立提交、相邻片间隔约 1 ms 时，普通和低延迟组件使用部分帧标记均为 0/42。低延迟组件另加 `vendor.qti-ext-dec-slice-delivery-mode.value=1`，有无部分帧标记也均为 0/42。补测先整帧提交首张关键帧，标准标记路径仅返回第一帧。该结果只覆盖这台 Quest 3 的 API 34 系统和本次参数。后续仍可研究手机边编边发、接收端收齐后解码。

### Quest 3 对照记录

2026-12-22，OnePlus PJZ110 与 PocketXR Receiver。OpenXR 数组眼图搭配 MediaCodec、VrApi 独立眼图搭配 V4L2，各跑 19 秒。测试图使用 4× MSAA、每眼 2064×2208、90 Hz、H.265、40 Mbps。两组在同一连接中从关切到四档再关闭，各只有一个编码段。按应用提交时间匹配实际合成帧，双眼源图都显示外围单像素条纹减少，关闭后恢复。普通单采样测试图曾在驱动接受参数后仍保留全部细节。应用不会为此强制开启 MSAA。

## 验证结果

| 原版 Quest 3 客户端 | 场景证据 | 手机输出码流离屏核验 |
| --- | --- | --- |
| ALVR 20.14.1 | 9 秒远端 OpenXR 场景，649 帧头部有效，双手各 648 帧有效 | 658 帧完整解码，左右眼各 10 张对齐原图，最低 40.095 dB |
| ALXR 0.85.0 nightly | 12 秒远端 OpenXR 场景，865 帧头部有效，双手各 864 帧有效 | 871 帧完整解码，左右眼共 10 张对齐原图，最低 39.410 dB |

两次均使用默认自动发现、每眼 1548×1656、目标 72 Hz、总 30 Mbps。Quest 日志显示两款原版客户端启动了 HEVC 硬件解码器。比对使用应用帧时间找到对应合成帧，把测试场景的线性 GL_RGBA8 原图缩放和转换到 sRGB，再与拆分后的左右眼逐一比较。上述数量是手机捕获的合成码流解码帧数，不是头显实际显示帧数。早期 ALVR 运行的 transport-summary 含未使用 WiVRn 的空对象序列化错误；保留原件，当前版本已修复。两次实机记录早于新增的客户端反馈计数，不能据此声称通过了新版反馈门槛。

之后的离屏回环在同一服务进程模拟中断握手、ALVR → ALXR → WiVRn → PocketXR 和恢复发现，检查按键、头手姿态、左右振动、双向 PCM、视频与源追踪时间戳、IDR、反馈和重置。ALVR 回环用 TCP 避免同机 UDP 端口冲突，ALXR 回环使用 UDP 和上游 5% Reed-Solomon 纠错。原版 ALXR 对零校验分片不兼容，现复用其固定的 nanors 库；原版 Android 关键帧识别只接受类型 19，故对没有前导图像的 HEVC 类型 20 做兼容转换。模拟端验证不等同于人耳听音或手感确认。VRChat 进游戏、正常声音和真实麦克风的现场证据仍来自 WiVRn。当前两种新协议各提供单个控制器姿态，运行时用它作为握持与射线的共同来源，二者的精确偏移尚未现场校准。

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

合成器只保留一对尚未处理的画面。PocketXR 和 WiVRn 在编码前检查双眼是否都能接收输入，单层投影重复时保留低频心跳与关键帧恢复。「视频队列上限」控制编码后每眼等待发送的画面数。UDP 按局域网 MTU 分片并批量发送，拥塞时按眼维护可解码的参考链。ALVR 和 ALXR 每次从有界视频队列取一帧，并处理控制、声音和反馈。

在 OnePlus 上，已登记的 VRChat 使用 WiVRn 单投影、MediaCodec 且关闭手机预览时，运行时把编码输入 Surface 交给手机主应用进程。该进程复用硬件缓冲区，完成双眼 GPU 读取后回复。游戏进程继续处理编码输出、音频与网络。手机预览、复杂叠加层或外部提交失败会切回本地合成。切换可能导致一次编码器重建。无需新增 APK 或更改手机全局游戏设置。

视频提交使用 Android 的 `acquireUnstableContentProviderClient`。主应用被系统回收时，游戏可以继续运行。连接断开后会重建双眼编码器，若暂时无法重新连接，先在游戏进程内提交。主应用重新可用并回复两次状态查询后，运行时再尝试恢复跨进程提交。30 秒内连续两次断开时保留本地提交，避免频繁重建。恢复期间可能短暂停帧，本地提交可能再次受到手机游戏限帧影响。

### 开发版的 V4L2 调度

[V4L2 编码器](../native/runtime/v4l2_encoder.cpp)默认先向 GPU 提交两眼的绘制和转换指令，再逐眼等待各自的 Fence。第一眼写完 NV12 即可送给编码助手，无需等第二眼写完。两眼源图都保留到 GPU 读取完成。

[在途帧上限](../tools/android/v4l2_channel.h)按眼独立调整。每眼初始上限为 3 帧。从向助手提交到收到压缩输出，若连续 4 帧都超过 2 个视频周期，该眼上限降到 2 帧。连续 16 帧在提交时只有本帧在途且各自耗时小于 1.5 个周期，才恢复到 3 帧。任一眼达到上限，串流就跳过整对新输入。这里的周期取自协商的视频帧率。

高通驱动默认按视频目标设置工作速率。诊断时可单独提高原始输入队列的工作速率至 90 或 120 Hz，保留压缩输出帧率和头显刷新率。助手核对两眼的输入和输出速率，变更失败时尝试还原。日志中的 `operating_hz=0` 表示未启用或无法验证。升高工作速率可能增加功耗和发热。

### 开发版的 Quest 选帧与计时

[PocketXR 接收端](../receiver/stereo_frames.h)只配对帧号一致的左右眼。默认 `smooth` 通常选择最新完整对。若上次显示后连续两对新画面集中就绪，可先显示较早一对，给下一次刷新保留较新一对。只有一对新画面时直接使用，没有新画面时复用前一对。

开启接收端计时后，`compare_latest` 比较平滑与最新，两组均不等待。`compare_wait` 两组均用平滑选帧，只有实验组在原本要重复画面、最近一个周期有新眼图且提交时间充足时，尝试等待另一眼，预算最多 2 ms。两种对照都按预测显示时钟每 2 秒分组，按基线、实验、实验、基线循环。另测 72、80、90 或 120 Hz 时，用 OpenXR 实际预测周期确认显示刷新率，保持视频目标不变。

用[分段计时工具](../tools/android/README.md#编码与-quest-显示分段计时)逐项比较。首显要求左右眼在同一预测时刻使用相同视频帧。`first_pair_ms.total` 从编码起点算到预测首显，包含网络传输。`first_pair_ms.network` 取较晚解码就绪的一眼从开始发送到收齐的时间。下列三个区间都扣除了该段传输时间，终点均为预测首显。无线到达顺序仍会影响选帧和刷新时机。

| 报告字段 | 计时起点与样本 |
| --- | --- |
| `first_pair_ms.without_network` | 每对视频帧中较早的编码起点。V4L2 的 PTS 写在绘制回调之后 |
| `draw_without_network_ms` | V4L2 双眼中较早的串流绘制起点，包含 PTS 之前的绘制开销 |
| `first_source_ms.delivered_without_network` | 应用向合成器提交图层的时刻。按不同源画面去重，要求首显对应的应用与绘制记录完整 |

比较延迟时也要检查不同源画面 FPS、重复次数、长间隔和反馈覆盖率。额外的 GPU 计时可能改变同步等待的位置。各段 P95 不能相加，预测显示也不能代替面板发光测量。持续帧率和温控验收见[路线图 M5](roadmap.md#m5证明持续运行与算力收益)。

## 当前性能能说明什么

### 0.4.0 独立接收端优化复核

2026-12-22 在 OnePlus PJZ110 和 Quest 3 上完成了接收端改动的复核。测试使用独立 PocketXR Receiver，头显通过无线 ADB 连接，手机和头显处于同一局域网。下面的“不同源画面 FPS”只统计头显首次显示的不同源帧，头显重复上一张画面时不计入。

| 测试 | 接收端 | 刷新率 | 不同源画面 FPS | 首次预测显示延迟 p50 | 主要异常 |
| --- | --- | ---: | ---: | ---: | --- |
| 10 FPS 源，18 秒 | MediaCodec | 72 Hz | 10.01 | 52.83 ms | 无左右眼错配，重复帧由头显本地提交 |
| 120 Hz，24 秒 | MediaCodec | 120 Hz | 88.92 | 57.55 ms | 编码器忙跳过 97 帧，网络跳过 240 帧，丢失事件 10 次 |
| 120 Hz，24 秒 | V4L2 | 120 Hz | 105.10 | 49.45 ms | 编码器忙跳过 2 帧，网络跳过 7 帧，无丢失事件 |

120 Hz MediaCodec 这轮手机场景本身完成了 2,879 次 120 Hz 渲染，但编码器只提交了 2,486 张合成画面。V4L2 这轮提交了 2,750 张合成画面。结果说明当前 120 Hz 的首要瓶颈在手机编码吞吐和网络抖动，头显 MediaCodec 解码的中位数分别为约 5.1 ms 和 6.6 ms。V4L2 这一轮的编码器忙跳过和丢失事件较少，但在这组 40 Mbps、较高分辨率条件下仍未达到稳定 120 张不同源画面每秒。

这两轮使用了不同的场景接口和输入尺寸。MediaCodec 轮为 OpenXR、75% 游戏比例、1548×1656，V4L2 轮为 VrApi、100% 游戏比例、2064×2208，因此只能用于定位现象，不能作为严格的编码器横向性能排名。后续需要用同一接口、同一尺寸、同一场景分别切换两个后端，才能得出可比结论。

接收端还加入了以下行为。

- MediaCodec 解码器启动后请求 Android 的低延迟参数。Quest 3 的两路 `c2.qti.hevc.decoder` 都返回成功。
- 左右眼只配对同一个 frame ID。缺少另一眼时丢弃候选，避免立体画面错帧。
- 新源帧暂时没有到达时，头显继续按自己的刷新率提交上一张双眼画面，并保留 OpenXR 重投影机会。
- 画面重复时跳过手机端到头显 swapchain 的重复 blit，保留头显姿态和输入轮询。

这里的首次预测显示延迟是手机编码起点到头显预测显示时间的区间，不能当作光学 motion-to-photon 延迟。刷新率、游戏源帧率、编码吞吐和网络稳定性仍需分别观察。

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

早期 VRChat 记录中，游戏后段实际提交约 30–33 FPS，目标串流/显示为 72 Hz。编码重复显示的图像不能提高游戏的实际渲染速度。那次 WiVRn 测试采用两路独立 HEVC 和固定目标码率。当前版支持手动和自动码率在线切换。详见[串流设置](streaming-settings.md)。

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
