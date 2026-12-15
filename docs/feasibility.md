# PocketXR 可行性评估

初始评估日期：2026-12-13。依据为固定提交的上游源码、从用户 Quest 3 提取的 VRChat APK，以及本机手机上的有限实验。

2026-12-14 的实现进展：固定版本 VRChat 的手机执行、Quest 串流、真实账号、操作和游戏声音已由用户确认；百分比分辨率与头显麦克风进入游戏已有实测，颜色修复已获确认。重置同步采用代码完善与离线验证。当前状态见 [项目概览](../README.zh-CN.md) 和 [串流设置](streaming-settings.md)。下文中的首次启动和旧探针结果保留为初期调查证据。

## 结论

**固定 Quest 版 VRChat 样本的原型已跑通，手机执行游戏、Quest 追踪与显示的架构已得到实际验证。** 更多游戏/版本、完整 API 语义和同负载性能收益仍属于后续验证；当前原型不以长时间性能对照为完成前置条件。

手机与 Quest 游戏同为 Android/ARM64，通常可直接使用 Android 的 ART、Bionic 和 ARM64 原生库，省去 Venture PC 路径中的 ARM JIT、桌面 JVM 与跨 ISA 的 C 库桥接。手机的原生 GLES/Vulkan 驱动也使桌面 ANGLE 通常不再是必需组件。但 Meta 运行时、平台服务、设备特征、图像提交语义与包加载路径仍要适配，同架构不能直接等同于游戏可运行。

目前最值得验证的复用路径为：

```text
Quest ARM64 游戏
  → Venture 原生 Android VrApi 适配 / 必要的 Quest OpenXR 扩展层
  → Khronos Android OpenXR loader 与 runtime broker
  → Monado Android 运行时 + WiVRn 远端设备、合成与传输代码
  → MediaCodec Surface 编码后端
  → 固定版本 WiVRn Quest 客户端
```

初始调查中，VRChat 原包安装后以信号 11 退出，旧编码探针也没有有效输出。后续已完成适配和硬件编码集成，不能把这些初期结果作为当前兼容状态；算力收益仍需单独对照。

## 已核实的事实

| 事实 | 证据 | 对路线的影响 |
| --- | --- | --- |
| Venture 已有原生 Android 游戏适配库 | `src/android_game/CMakeLists.txt` 构建 `libvrapi.so`、`libovrplatformloader.so` 与 Android loader；`src/quest_layer` 有 Quest 扩展层 [S1] | 优先验证这些库，不必先移植完整 PC 模拟器 |
| Monado 已有 Android 运行时基础 | Android APK 有 in-process / out-of-process 变体、RuntimeService、AHardwareBuffer 分配与 Android IPC [S2] | 可复用运行时和图像共享基础；远端 HMD、合成输出与服务集成仍需开发 |
| WiVRn 服务端具有 PC 系统依赖 | CMake 和入口包含 Avahi、D-Bus/systemd、桌面音频及进程启动等代码 [S3] | Android 服务端需替换这些边界，不能只新增一个编码器后端 |
| WiVRn 当前源码已有 Vulkan Video 编码后端 | `server/encoder/video_encoder_vulkan*.cpp` [S3] | 用户最初列出的编码器列表需要更新；手机驱动能力仍需实际查询 |
| WiVRn v26.11 以左右眼独立流发送视频 | `stream_item_idx` 的 0/1 是左右眼，2 是 alpha；流中还携带帧号、pose、FOV 和显示时间 [S4] | 优先验证两个可工作的编码流，并完整实现该版本协议 |
| Android loader 有自己的运行时发现流程 | 通过 installable/system broker 的 ContentProvider 查找运行时 [S5] | Linux 的 `XR_RUNTIME_JSON` 设置不能替代 Android 安装、注册、包可见性与加载验证 |
| VRChat 当前样本优先依赖 VrApi | `libOVRPlugin.so` 的 `DT_NEEDED` 包含 `libvrapi.so`，58 个 VrApi 导入名称 | 第一轮以 VrApi 适配为主；静态审计没有排除其他动态加载路径 |

上表是初期的源码调查。后续已实际构建 Venture 适配层、Monado Android 运行时和 WiVRn 手机服务端，实测证据见接手记录。

## VRChat 的实际检查

样本是 Quest 版 `com.vrchat.oculus.quest`，版本 `2026.4.2p3-1956-4ccf3f0a26-Release`，versionCode 1016070。提取到单个 `base.apk`，大小 384,006,831 字节，仅有 `arm64-v8a` 原生库，共 42 个。原包及原始日志在忽略目录 `private/quest/vrchat/`；版本与哈希见 [直启工具](../native/game_setup.cpp)。

`libOVRPlugin.so → libvrapi.so` 的直接依赖，以及 Quest 上运行日志中的 `VrApi_Core` / `VrApi_Rendering`，支持这份构建使用 VrApi 的判断。OVRPlugin 的 58 个 VrApi 导入名称在 Venture 的 73 个导出名称中全部找到，名称差集为空。这是优先复用的理由，不是 ABI 检验：签名、结构体布局、符号版本、GL 上下文、swapchain、预测时钟、线程等待、控制器行为都需另行验证。

在手机上安装原始 APK 后，`am start -W` 返回 `Status: ok`，随后系统记录 `reason=2 (SIGNALED), status=11`，游戏 PID 消失。现有日志没有函数级堆栈，不能确认故障发生在 VrApi，也不能判断只替换 VrApi 就能解决。原包测试还没有安装 PocketXR 兼容层，不能作为某个兼容方案的失败结论。

Venture 社区兼容表曾将 VRChat `2026.4.1p2` 列为无法运行，issue #99 记录了旧版本在 PC 模拟路径中的 PID/TID、内存保护和进程创建问题 [S6]。这些构建、执行环境和本次手机测试不同；issue 的 closed 状态也不是本次样本的兼容证明。应在真实 Android 上重新定位第一处失败。

普通 Android 版 VRChat 可以作为账号、音频或手机性能的对照，但其平面交互与 XR 路径不同。成功运行普通安卓版不能作为 Quest 版兼容验收。

## 建议的模块边界

| 模块 | 职责与主要接口 | 复用与开发范围 |
| --- | --- | --- |
| 游戏安装与启动 | 本地 APK 审计、split/资源检查、Manifest、原生库加载、Activity/Surface 生命周期；保留原包用于对照 | 研究 Venture Android 安装适配工具；目标包修改后的签名和加载行为需实测 |
| VrApi / OpenXR 兼容 | VrApi 导出、预测姿态、swapchain、层提交、控制器与触觉；对直接 OpenXR 游戏处理必要的 Quest 扩展 | Venture `src/android_game/vrapi`、`src/quest_layer`；逐项验证实际调用的 ABI 与行为 |
| 平台 API | 目标实际调用的登录、用户、权限/授权、请求与消息队列；保持错误结果可见 | Venture Platform loader 是候选；真实服务的登录与账号路径需独立验证 |
| Android OpenXR 运行时 | loader 初始化、broker 注册、服务连接、OpenXR session 与 swapchain 生命周期 | Monado Android 与 Khronos loader；选择并验证进程模型及包可见性 |
| 远端设备与时钟 | 将 Quest 的 HMD/控制器状态映射为 Monado `xrt_device`，管理 pose、FOV、参考空间、预测与触觉反馈 | WiVRn 设备与时钟代码；统一时间域和坐标系 |
| 合成与图像共享 | 获取游戏的双眼图像，处理多层、裁剪与颜色空间，安全移交给编码器 | Monado/WiVRn compositor；Android AHardwareBuffer、EGL/Vulkan 导入与 fence 需要集成 |
| 手机编码 | MediaCodec 输入 Surface、输出消费、关键帧、双流配对、背压、码率调整与结束清理 | 新的 Android 后端；首选验证 AVC/HEVC，Vulkan Video 作为能力允许时的候选 |
| WiVRn 连接与媒体 | 配对、协议协商、时间同步、视频分片与反馈、音频、断线恢复 | 固定版本的 common/driver/network 代码；替换 PC 的发现、音频与进程管理 |
| Quest 显示端 | 本地追踪、控制器/麦克风上行、视频解码与重投影、显示 | 首轮使用原版 WiVRn 客户端；需要完整匹配其协议和解码输入 |
| 诊断 | 帧号、时间戳、图像所有权、调用轨迹、崩溃、温度和端到端指标 | 自有探针与记录格式；区分原包、适配包、版本和设备条件 |

这些是架构职责，不要求第一轮就拆成十个进程。首个自有场景可用 in-process 运行时降低图像共享集成量，再验证面向独立游戏进程的 out-of-process 服务。最终进程选择取决于游戏装载、Android 生命周期、隔离与图像同步结果。

```mermaid
flowchart LR
    subgraph Phone[Android 手机]
        Game[Quest ARM64 游戏 / ART]
        Compat[VrApi 与 Quest OpenXR 适配]
        Loader[Android OpenXR loader / broker]
        Runtime[Monado 远端设备与合成器]
        Encode[MediaCodec 输入 Surface / 双眼编码]
        Network[WiVRn 协议 / 时间同步 / 音频]
        Platform[平台 API 与真实账号路径]
        Game --> Compat --> Loader --> Runtime --> Encode --> Network
        Game -->|直接 OpenXR 的游戏| Loader
        Game --> Platform
        Network -->|远端 pose 与输入| Runtime
    end
    Quest[Quest 3 / WiVRn 客户端 / 本地重投影]
    Network -->|双眼视频、音频、帧姿态| Quest
    Quest -->|追踪、输入、麦克风、解码反馈| Network
```

## 三个优先解决的工程问题

**编码基线。** MediaCodec 是 Android 提供的编码接口，但本机 CLI 探针目前没有产出压缩帧。修订探针在 AVC 640×640、72 Hz、2 秒下提交 144 帧，输出 0 帧且无 EOS；清理阶段等待后由超时终止。root 对照同样失败。下一步应在普通测试 APK 中验证 Activity/Surface/codec 的标准生命周期、实际输出与结束清理，并对比 byte-buffer 与 Surface 输入来缩小问题范围。只有单路通过后才测试双路和分辨率上限。

**图像和同步。** Android 上应用与服务之间的图像交换应使用 AHardwareBuffer 及与图形 API 匹配的同步手段。第一轮允许把游戏图像用 GPU 绘制到 codec Surface，并记录该次绘制的耗时；不要把“没有 CPU readback”当作已实现零拷贝。需明确 acquire、render complete、release、encoder consume 和 buffer reuse 的所有权，避免写入编码器仍在读取的图像。

**运行时和协议。** 游戏自己的 loader 可能绑定 Meta 服务或限制加载路径，需要验证 Android loader 初始化、broker、API layer 发现与实际运行时连接。WiVRn v26.11 的左右眼视频还必须携带正确帧号、首分片视图信息、头显时间域的显示时间和 codec 配置。仅把 H.264/H.265 裸流发给客户端不足以完成联通；应复用该版本的协议协商、序列化与反馈逻辑。

Android 服务还要处理前台服务、后台限制、网络断开、游戏切后台和 codec 错误。麦克风不能只停留在网络上行：Quest 音频如何交给 VRChat 的实际采集接口，需要验证；可评估游戏内接口适配或 Venture 的相关实现。音频输出、语音输入与权限分别验收。

## 最小原型范围

第一轮采用自有 GLES/OpenXR 或 VrApi 测试场景、Quest 3 的头部与 Touch 控制器、72 Hz、固定分辨率、AVC 或 HEVC、左右眼两路。初期关闭可选的手部/身体/面部追踪、passthrough 和复杂 foveation；只声明已经实现且符合真实设备能力的扩展。

先验证固定版本 WiVRn 客户端能显示正确双眼图像、收到输入并持续运行，再接入 VRChat。首轮可以手动连接服务器地址；自动发现、桌面 GUI 和 PC 程序启动不必成为 Android 原型的依赖。

如果手机只能稳定提供一个编码流，而选定 WiVRn 客户端要求两个，则需要降低负载或重新评估合并双眼的视频与客户端修改。这会改变“直接使用原版客户端”的前提，应在编码阶段就决定。

## 算力收益怎么判断

骁龙 8 Elite 相比 Quest 3 的芯片有更新的 CPU/GPU，但本项目还增加了合成、编码、无线传输与解码阶段，手机持续功耗与散热也不同。没有测量前不能推断它能提高 VRChat 帧率。

72 Hz 对应约 13.89 ms 的帧周期。需要同时记录游戏 CPU/GPU 帧时间、合成与编码排队、上传 pose 年龄、网络抖动、Quest 解码、丢帧和本地重投影；流水线吞吐与端到端延迟是不同指标。

比较必须使用同一游戏版本、世界、avatar 数量、画质、眼图分辨率与目标刷新率，并记录网络、功耗、温度和至少 20 分钟持续运行。编码探针的简单色块不能代表 VRChat GPU 负载。历史采集的 Quest 日志含低于 72 fps 的片段，但场景和负载未控制，不能作为手机加速的基线。

手机仍运行 Quest/Android 客户端，内容与 shader 等限制仍由该客户端和资源平台决定。获得更多手机算力不会自动获得 PC 版世界、avatar 或渲染特性 [S7]。

## 许可证与发布边界

Venture 的相关原生适配代码为 GPL-3.0-or-later，WiVRn 的代码也采用 GPL v3 或后续版本；Monado 的主要代码为 BSL-1.0，Khronos OpenXR SDK 的许可证需随所用文件保留 [S1–S5]。复用、链接与发布应按具体代码组合保留相应源码、许可证和声明，尤其要核对加入游戏进程的兼容库的分发方式。

公开项目发布自有代码、构建与本地适配工具；提取的游戏 APK、游戏资源、账号数据和原始私有日志保存在忽略目录。当前未导入或发布任何上游适配库或游戏包，也尚未确定整个未来实现的最终许可证组合。

## 固定版本与来源

| 标识 | 来源与固定版本 |
| --- | --- |
| S1 | [Venture](https://github.com/Villagers654/Venture/tree/9928231e820867da00e519be05248b2c07a9f813)，提交 `9928231e820867da00e519be05248b2c07a9f813`；[Android 游戏库](https://github.com/Villagers654/Venture/blob/9928231e820867da00e519be05248b2c07a9f813/src/android_game/CMakeLists.txt)、[VrApi 原生运行时](https://github.com/Villagers654/Venture/blob/9928231e820867da00e519be05248b2c07a9f813/src/android_game/vrapi/runtime.cpp)、[Quest 扩展层](https://github.com/Villagers654/Venture/blob/9928231e820867da00e519be05248b2c07a9f813/src/quest_layer/CMakeLists.txt) |
| S2 | [Monado](https://gitlab.freedesktop.org/monado/monado/-/tree/5654211edea30a2a5d45dd1db84a0af883d8a6e2)，提交 `5654211edea30a2a5d45dd1db84a0af883d8a6e2`；`src/xrt/targets/openxr_android`、`src/xrt/auxiliary/android/android_ahardwarebuffer_allocator.c`、`src/xrt/ipc/server/ipc_server_mainloop_android.c` |
| S3 | [WiVRn 源码评估快照](https://github.com/WiVRn/WiVRn/tree/f94e453f74b59e72e56b23e9ef8b8fa0c7fb8d00)，提交 `f94e453f74b59e72e56b23e9ef8b8fa0c7fb8d00`；[服务端构建边界](https://github.com/WiVRn/WiVRn/blob/f94e453f74b59e72e56b23e9ef8b8fa0c7fb8d00/server/CMakeLists.txt) |
| S4 | 建议首轮固定 [WiVRn v26.11](https://github.com/WiVRn/WiVRn/releases/tag/v26.11)，提交 `b0c05813fec30edaca338ece79ab9910999dff87`；[协议定义](https://github.com/WiVRn/WiVRn/blob/b0c05813fec30edaca338ece79ab9910999dff87/common/wivrn_packets.h)、[协议版本计算](https://github.com/WiVRn/WiVRn/blob/b0c05813fec30edaca338ece79ab9910999dff87/common/protocol_version.h)；该版本的 Monado pin 为 `8b259763fdd23c46592fd4cdd30b4eea997d4b70` |
| S5 | [Khronos OpenXR-SDK-Source](https://github.com/KhronosGroup/OpenXR-SDK-Source/tree/040046ba7934bf01265b6e95b8a2bd674a2f20f9)，提交 `040046ba7934bf01265b6e95b8a2bd674a2f20f9`；[Android broker 查询](https://github.com/KhronosGroup/OpenXR-SDK-Source/blob/040046ba7934bf01265b6e95b8a2bd674a2f20f9/src/loader/android_utilities.cpp) |
| S6 | [Venture 社区兼容表](https://github.com/Villagers654/Venture/wiki/Compatibility)、[VRChat issue #99](https://github.com/Villagers654/Venture/issues/99)，读取于 2026-12-13；属于其他版本与环境的观察 |
| S7 | [VRChat Android 平台说明](https://creators.vrchat.com/platforms/android/)、[Quest 内容限制](https://creators.vrchat.com/platforms/android/quest-content-limitations/) |
| S8 | [Android MediaCodec](https://developer.android.com/reference/android/media/MediaCodec)，用于 Surface 输入、输出消费与 EOS 的接口语义；不代表本机性能验收 |

源码快照中的 Monado HEAD 与 WiVRn pin 不同。集成 WiVRn 时应从选定 WiVRn 版本的 Monado pin 开始评估 Android 移植，核对其中的 Android 实现与需要回移的改动，避免任意替换成另一个 HEAD。
