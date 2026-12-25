# Android 评估工具

[使用教程](../../docs/usage.zh-CN.md) · [构建环境](../../docs/build.zh-CN.md) · [English](../../docs/build.md)

以下是开发者测试，会在设备上安装调试包或运行诊断程序。仅在自己的测试设备空闲时运行。日常使用不需要这些脚本。

这些工具检查本地自有 APK、编码、手机运行时与实际场景图像。依赖安装、编译、离线审计和脚本检查在真实 root Ubuntu chroot 中执行；Android 目标程序在手机上执行。

## 通用直启回归

使用当前调试主包和同签名测试包。Ubuntu 中执行 `sh tools/build/build_quest_fixture.sh`，从固定版本 Venture 自带的 NativeActivity 和占位库构建一次性测试 APK，不依赖游戏文件。只测试组件选择和拒绝错误身份时，在 Android 的 root shell 运行 `am instrument -w -r -e quest_store components org.pocketxr.test/org.pocketxr.OffscreenRunner`。该模式不替换应用库，也不使用账号网络请求。

完整回归会短暂占用前台。在 Termux 执行 `sh tools/android/test_quest_fixture.sh` 做离线测试，或执行 `sh tools/android/test_quest_fixture.sh QUEST_SERIAL PHONE_IP` 使用已授权的 Quest 和手机局域网地址。脚本在临时测试包已存在时停止。新安装后核对启用、更新、两种平台库名、VrApi 和 VRIntegration，再检查双眼循环、头显反馈（实机模式）、还原后的五个文件摘要和卸载。测试应用无商店身份，其平台初始化应失败。此测试不能验证真实账号或内购。

### 平台 SDK 和 Java 兼容

在 Ubuntu 中准备好固定依赖后执行下列命令。宿主测试使用离线响应，检查 24 个读取接口和分页标识。测试 APK 使用临时证书，不需要游戏原包。

~~~sh
sh tools/android/test_platform_rpc.sh
sh tools/android/test_store_catalog.sh
sh tools/build/build_compat_android.sh
sh tools/build/build_quest_java_test.sh
sh tools/build/build_quest_java_test.sh --xr-only
sh tools/build/build_quest_java_test.sh --split
~~~

回到 Android / Termux 依次执行。默认模式直接测试随测试 APK 携带的新库。未登记身份的初始化应失败。另一个独立进程在测试应用内部模拟手机响应，检查 Java 与原生 SDK 的请求队列、分页、商品列表、错误码、版本和存档路径。后两种模式需要手机已安装支持通用直启的 Debug 控制台和同签名测试包，分别用单包和拆分安装验证补充平台库、启用、更新和还原。三种模式共用一个临时包名，遇到已有安装会退出。

默认模式的 `reads` 还会在获取 Android 上下文前后读取语言，检查普通启动信息和两页模拟资源清单。测试使用临时包自己的缓存目录代替 OBB 目录。检查重新登记后刷新、文件截短、存储不可用和授权失效。宿主测试另检查资源筛选、混合版本分页、符号链接与语言匹配。控制台的 `quest_store fixtures` 覆盖安装前清单核对，`quest_store components` 检查错误身份和越界参数。均无需真实下载。

~~~sh
sh tools/android/test_quest_java.sh
sh tools/android/test_quest_java.sh --xr-only
sh tools/android/test_quest_java.sh --split
~~~

## 控制台与原生场景离屏检查

在真实 Ubuntu chroot 内从项目根目录执行 `sh tools/build/build_android.sh --with-scene`，再到 `android/` 运行 `gradle --no-daemon :app:assembleDebugAndroidTest :scene:assembleDebugAndroidTest :app:lintDebug :scene:lintDebug`。

在 Termux 项目根目录运行 `sh tools/android/test_control_ui.sh`。脚本保留应用数据，更新安装两个应用和对应测试包，后台查询 Khronos broker，运行 Compose、OpenXR 和 VrApi 测试。它不会切换前台。回到 Ubuntu 项目根目录运行 `python3 tools/android/verify_control_ui.py`，校验 APK、原生库和双眼视频。结果见 `artifacts/control-scene-ui/verification.json` 和[复现说明](../../docs/control-center.md)。

已启用直启的手机请用 `--direct --with-scene`，并在后续 Gradle 命令加入 `-Ppocketxr.direct=true`。单独构建主应用不会清除以前的 Scene 产物。

### ColorOS 热点限速与恢复

宿主检查 `sh tools/check.sh` 覆盖策略解析、端口和 UID 匹配、系统换档及还原。上面的离屏测试用独立偏好和普通子进程检查开关与串流生命周期，测试本身无需申请 root。

在支持 HTB 和 PPQ 的 Android 内核上还可单独验证实际队列。先在 Ubuntu 项目根目录编译。

```sh
mkdir -p .cache/hotspot-build
"$NDK_LLVM_HOME/bin/aarch64-linux-android29-clang++" -std=c++23 -O2 -Wall -Wextra -Werror \
    -static-libstdc++ tools/android/test_hotspot_android.cpp -o .cache/hotspot-build/test-hotspot-android
```

回到 Termux，在项目根目录执行 `su -c 'timeout -k 2 30 .cache/hotspot-build/test-hotspot-android'`。程序先创建独立网络命名空间，失败则退出。测试使用虚拟接口、模拟的 AP 角色和温控读数，以及真实的 TCP 连接和流量控制队列。检查临时解除、管道关闭、超时、终止信号、系统自行清除限速及 TCP 断开。该测试不启动手机热点，也不能测出真实头显串流的延迟变化。

## Quest 实机串流

先完成上面的测试包安装。保持头显唤醒，确认 ADB 已连接且没有正在进行的游戏或采集。脚本会重启空闲的 PocketXR 运行时，打开指定头显的接收端。通过 `RECEIVER=pocketxr|wivrn` 选择 PocketXR Receiver 或 WiVRn，默认 PocketXR Receiver，使用临时参数并保存采集。测试参数依次为头显 ADB 序列号、手机 IPv4、接口、比例、刷新率、双眼总码率和秒数。末尾可追加编码档位 auto、hevc、avc 或 av1，默认 auto。手动档必须与实际协商结果一致才能通过测试。在手机 Termux 执行以下命令。

编码格式后可追加后端 `auto`、`mediacodec` 或 `v4l2`。测试通过独立配置传入后端并核对实际运行结果。V4L2 需要手机端 PocketXR 的 root 授权。`CHANGE_RATE=true` 会在同一次运行中从指定总码率切换到 40 Mbps 后再切回，需至少 7 秒且初始值不能是 40。`EXPECT_RECOVERY=true` 用于专门的中断测试，需在运行中手动停止本次测试的助手。此时只接受 V4L2 起始、MediaCodec 完整接替且有头显新画面反馈的结果。普通测试仍要求完整出帧。

```sh
sh tools/android/test_quest_stream.sh --images QUEST_SERIAL PHONE_IP vrapi 75 72 30 5 hevc v4l2
CHANGE_RATE=true sh tools/android/test_quest_stream.sh QUEST_SERIAL PHONE_IP openxr 75 72 30 8 avc v4l2
```

```sh
sh tools/android/test_quest_stream.sh QUEST_SERIAL PHONE_IP vrapi 150 90 100 20
```

高分辨率抓图可能错过显示时隙。单独验画质时，在脚本名后、序列号前加 `--images`。此模式仅在采样帧提交后等 45 毫秒，使用下方第二条命令检查。性能报告会拒绝这种采集。

在 Ubuntu 用脚本输出目录替换 `RUN`。首条命令报告每个连接内头显首次显示的不同应用画面。第二条命令完整解码双眼码流，核对对应原图，允许手柄休眠。验证交互时把 `--video-only` 换成 `--require-interaction`，并实际操作手柄。短测不能代替长时验收。采集含追踪和图像数据，请留在本机。

```sh
python3 tools/android/report_benchmark.py RUN
python3 tools/android/verify_runtime_capture.py RUN --require-remote --video-only
```

### 编码与 Quest 显示分段计时

手机和接收端都要使用带计时支持的构建。诊断录制会增加负载，只用同一场景、配置和采集方式比较。手机在 V4L2 采集中记录两眼的 `v4l2-controls.jsonl` 与 `eye-*-packets.jsonl`，时间戳为手机单调时钟，单位纳秒，`pts_us` 除外。控制项在启动编码后回读，写入与读取都成功且值符合预期才记为已验证。QBUF 前到 DQBUF 后的区间含驱动排队和调度，GPU 同步等待也可能包含之前的游戏 GPU 任务。

在对应设备的 shell 中用 `setprop` 设置下表临时属性，每轮从退出状态启动，保留和恢复原值。手机侧使用 root，头显用 ADB。首次记录前确认目标设备和测试包，保存测试前属性值，结束时清理本次启动的进程和临时属性。默认值为空时用 `setprop 名称 ''` 恢复。

| 设备 | 属性 | 测试值 |
| --- | --- | --- |
| 手机 | `debug.pocketxr.fence` | `0` 双眼整体同步，`1` 逐眼 Fence（默认），`compare` 在有采集目录时每 32 帧按整体、逐眼、逐眼、整体循环 |
| 手机 | `debug.pocketxr.fuse` | 默认关闭。`1` 允许单投影层且未预览时直接转 NV12，支持透明混合、颜色缩放和偏置。`compare` 每 32 帧按关闭、开启、开启、关闭循环。用包日志的 `direct` 确认实际路径 |
| 手机 | `debug.pocketxr.queue` | 默认 `adaptive`。单眼连续 4 次等待输出超过两个周期后从 3 帧收紧为 2 帧，连续 16 次深度为 1 且用时小于 1.5 个周期后恢复。可用 `2`、`3` 固定上限 |
| 手机 | `debug.pocketxr.oprate` | 默认不更改。高通 V4L2 的 `90`、`120` 只提高原始输入队列的工作速率。录制时可用 `compare` 每 32 帧按原速、120、120、原速对照。验证两眼工作速率和编码帧率，失败回退。包日志 `operating_hz=0` 表示未启用或无法验证。工作速率升高可能增加功耗和发热 |
| 手机 | `debug.pocketxr.gputime` | 默认关闭，仅 V4L2 采集有效。`1` 逐帧计时，`compare` 每 32 帧按关闭、开启、开启、关闭循环。查询和额外的 `glFlush` 会改变等待位置 |
| 手机 | `debug.pocketxr.latch` | 默认关闭。采集时用 `compare` 对照立即选帧与限时等待。按手机预测显示时钟每 2 秒分组，按基线、实验、实验、基线循环 |
| 手机 | `debug.pocketxr.dscp` | 默认关闭。`1` 给 PocketXR 接收端的 UDP 视频设置 AF41。`compare` 仅在采集时每 64 个视频帧按原值、AF41、AF41、原值循环 |
| Quest | `debug.pocketxr.trace` | `1` 逐帧计时，仅记录帧号、时序和调度标记 |
| Quest | `debug.pocketxr.pick` | 默认 `smooth` 平滑，`latest` 选最新完整对。`late` 在最新策略上最多等 1/10 周期，`smooth_wait` 在平滑策略上最多等 2 ms。开启 trace 后，`compare` 对照平滑与延后，`compare_wait` 对照平滑与平滑等待，`compare_latest` 对照平滑与最新（两组都不等待） |
| Quest | `debug.pocketxr.hz` | 支持时单独申请 72、80、90 或 120 Hz。用实际预测周期确认是否生效 |

启动接收端前在手机另一个 Termux 窗口执行 `adb -s QUEST_SERIAL logcat -v raw -T 1 'PocketXRFrame:I' '*:S' > .cache/quest.frames`，结束后停止此命令。每次运行单独存放。Ubuntu 内将 `RUN` 替换为包含单段包日志和反馈的目录。支持可选 `visible-ranges.json` 的 `half_open_frame_ranges` 字段，内容为可见帧号区间列表，包含起点、排除终点。默认统计整段。首显以相同预测时刻和视频帧号的双眼反馈为准，重复提交同一预测取首次。Vulkan 时间来自下一次等待 Fence 后取回的上一帧查询。`xrWaitFrame` 可与前帧重叠，各段分位数不可相加。预测时间不能直接代表光学延迟。

```sh
python3 -B tools/android/report_pipeline.py RUN --trace .cache/quest.frames
# 单次只改变一项。手机对照可分别追加 --fenced 0/1、--direct 0/1、--operating-hz 72/120、--dscp 0/34 或 --latch 0/1
python3 -B tools/android/report_pipeline.py RUN --latch-only
```

手机限时选帧实验仅在单客户端、上一张投影已提交、下一张应用画面已到期但 GPU 尚未就绪时考虑等待。请求截止时间取唤醒后 1/8 周期、唤醒后 1.5 ms 和预测显示前 3 ms 中最早的时刻。实际调度可能超出预算。两组都记录候选，只有实验组可以等待。

`--latch-only` 独立读取 `latch-trial.jsonl`，包括合并重复画面前的记录，不过滤加载画面。每组的 `selection.selected_pct` 以能确认选帧结果的候选为分母，`unknown` 单列。另看实际等待次数、等待耗时和等待后的选中率。渲染线程可能跳过待处理画面，`unobserved_system_ids` 统计首末完整记录之间缺失的系统帧号。强制退出可能截断末尾。用 `--latch 0` 和 `--latch 1` 分别复算编码与首显，按合成器帧号和预测时间关联，包含该组未等待的画面。首显统计只覆盖有双眼反馈的编码对，不能据此计算候选选中率。

视频优先级实验只修改当前连接的 UDP 套接字，保留 ECN 位，跳过已有非零 DSCP 的连接。标记写入或回读失败时尝试恢复原值并停止切换。音频和控制消息继续走 TCP。采集时 `traffic-*.jsonl` 记录每眼发送时的套接字标记。`--dscp` 仅统计两眼记录齐全、标记一致且符合筛选值的帧。回读只能确认手机端的设置，无法确定接入点如何处理。比较时同时看首显率、不同源画面频率、延迟分布和不足 50 ms 的比例，注意链路丢包也会影响关键帧请求次数。

检查 `receiver.hz` 的实测分布。若与请求不同，可读取头显的 `debug.oculus.refreshRate` 检查是否有系统覆盖。接收端不会改动系统属性。`by_policy` 的 0、1、2、3 分别对应平滑、最新、延后、平滑等待。三种对照都按预测显示时钟每 2 秒切换，按基线、实验、实验、基线循环。仅在本次原本要复用旧画面且最近一个周期有新眼图像到达时才允许等待。预算还要为提交保留一个刷新周期和至少 2 ms 余量。线程唤醒可能超出请求的等待时长。

`by_policy` 按匹配到双眼反馈的显示周期累计时长计算源画面频率。`selection` 记录等待次数、等到新双眼对的次数、等待时的选帧耗时、重复画面、复用次数以及涉及通知模糊的重复画面。旧日志不提供等待和模糊标记。`end_after_prediction` 只检查提交返回时刻是否晚于预测显示，无法证明实际显示没有丢帧。全段 `encoded_source_fps` 与 `source_fps` 则按编码 PTS 计算，分别统计送入编码器和首次双眼提交的不同源时间戳。反馈缺失可能来自采集结束或反馈包丢失。V4L2 的 `pair_ms` 统计每对从开始绘制至两眼编码均返回的时间，`first_pair_ms.total` 从最早的编码 PTS 算到首次预测显示，仅统计有首次双眼反馈的画面。

通知卡片仍每次刷新跟随头部。复用同一对画面时，只有两眼的模糊投影相对上次实际绘制每轴最多偏移 1/8 个卡片像素，且模糊形状、强度和淡出系数都不变，才可跳过背景重绘。`blur_repeats` 包括模糊消失时的清理帧，`blur_reuses` 记录其中复用的次数。`receiver.ms.gpu` 只统计实际绘制，`projection_gpu_per_slot` 将复用时跳过的投影绘制计为零。两者都排除缺少 GPU 时间戳的绘制（`missing_gpu`），均不包含系统合成器开销。

`delivery.pictures` 按单眼关键帧和非关键帧统计，`delivery.pairs` 按同一帧号中有零眼、一眼或两眼为关键帧分组。`no_feedback` 表示缺少至少一份所需反馈，`incomplete` 表示有反馈但未确认收齐。`displayed` 要求首次双眼提交，`first_pairs_under_50ms` 的分母是 `first_pairs`。对于最后解码完成的眼睛，`send_to_first_packet` 与 `first_to_last_packet` 将网络区间拆为首包等待与后续收齐。前者跨设备，受时钟估计误差影响，后者在头显时钟上计量，两项均仅采纳有首包时间的完整首显样本。

`by_hz` 按每次 OpenXR 预测周期换算并四舍五入到整数 Hz，与 `by_policy` 使用相同的统计口径。头显中途切换刷新率时，重复画面只给新组累计时间，同一画面的首显仍只归入首次使用的组。周期缺失或非正的记录不参与刷新率分组。该值描述头显调度，与视频目标和编码器工作速率分开。

长测可在 `--trace` 后加 `--window-seconds 60`。`by_elapsed_seconds` 从首个匹配的预测时刻起分组，键为起始秒数。每组有两种口径。

- `feedback_source_fps` 按完整窗口的秒数计算，包含停顿时间。`feedback_slots` 和 `feedback_sources` 统计全部双眼反馈周期和不同源画面的首显数，包含缺少头显日志的周期。末组缺少后续预测来确认完整时长时，`partial` 为真，`elapsed_seconds` 截到最后一个双眼预测时刻，画面率留空。没有双眼反馈的窗口跳过，无法确定其画面率。
- `source_fps`、延迟和选帧统计只使用匹配头显日志的周期。核对 `matched_seconds`，覆盖不全时画面率可能偏高。`without_network_under_50ms` 仅统计扣网络后严格小于 50 ms 的首显，分母为对应组 `without_network_ms.count`，全段分母为 `first_pair_ms.without_network.count`。

全段 `unmatched_trace` 统计缺少头显日志的完整双眼反馈周期，`unmatched_feedback` 统计所选编码帧中未匹配完整反馈的头显日志周期。两项都不能直接推算网络丢帧。发送与收齐跨越两台设备的时钟，`negative_network_samples` 标记负时间差的首显对数，统计保留原始估计值。

头显的 `post` 行记录提交后反馈发送和读取输入的耗时。`receiver.ms.feedback_send` 只统计成功返回的反馈发送调用，`read_actions` 覆盖读取输入的整个调用。`end_to_next_wait` 从 `xrEndFrame` 返回算到相邻日志中的下一次 `xrWaitFrame` 调用。`receiver.longest_end_to_next_wait` 列出最长间隔及其对应的两段耗时。该间隔还可能包含未记录的循环、应用暂停和日志缺口。旧日志缺少 `post` 时仍能查看总间隔，两段耗时留空。

#### 手机编码提交前的耗时

V4L2 的两组分段均从双眼较早的编码 PTS 算起，使用手机单调时钟。`v4l2.last_output` 对每一对编码帧选择手机最后收到编码输出的眼，无需头显日志。带 `--trace` 时另有 `v4l2.first_display`，沿用首次双眼显示反馈中较晚解码完成的眼。无线到达顺序可能改变这只眼的选择。`eyes` 给出各眼被选中的次数。若缺少提交时间戳或没有对应样本，该组为 `null`。

| `ms` 中的区间 | 含义 |
| --- | --- |
| `pts_to_wait` | 最早 PTS 到开始第一次同步等待，含发出两眼 GPU 指令的剩余时间 |
| `wait_0`、`between_waits`、`wait_1` | 首次同步、两次等待之间的提交工作、第二次同步。选择眼 0 时后两项记零。整体同步模式在首次等待内完成双眼同步 |
| `ready_to_submit`、`submit_to_qbuf` | 选中眼同步返回至发送请求前、发送请求前至助手即将调用 QBUF |
| `qbuf_to_dqbuf`、`return` | 驱动排队与编码、助手取出结果至手机运行时收到输出 |
| `sync_wait`、`pre_qbuf`、`encode` | 分别汇总两次同步等待、PTS 至 QBUF、PTS 至输出返回。三者有重叠 |

`pre_qbuf_tail` 只统计 `pre_qbuf` 达到或超过本组 P95 的同一批帧，按纳秒筛选，包含并列值。比较其中各段均值可定位慢帧。助手提交眼 0 时可能已在等待眼 1，不要再把眼 0 的 QBUF 耗时计入眼 1。同步等待还可能包含游戏 GPU 任务、驱动排队和线程唤醒，不能据此确定着色器执行时间。

#### 从绘制开始和应用提交复算

V4L2 的 `pts_us` 在绘制回调结束后写入。带 `--trace` 时，顶层和 `by_policy` 中的 `draw_without_network_ms` 以双眼较早的 `draw_ns` 为起点，`draw_without_network_under_50ms` 给出其中严格低于 50 ms 的对数。选择最后解码完成的眼，先核对同一眼的编码时长，再把手机的绘制至输出、该眼发送排队和头显收齐至预测显示三段相加。两眼的跨设备时钟偏移可能不同。保留原来的 `first_pair_ms.without_network` 作历史对照，`first_pairs_under_50ms` 仍包含网络。

`first_source_ms` 按首次显示的不同 `source_display_time_ns` 去重，要求该次提交有完整的合成器关联。它记录应用提交至就绪、就绪至选中、选中至开始绘制，以及分别从绘制和应用提交到预测首显的扣网络区间。对齐依赖合成器实际选中的应用帧，不能把 VrApi、应用、合成器和视频帧号直接等同。缺少计时时不以后续同源重编码代替。应用提交时刻取 Monado 图层提交开始，就绪时刻取同步完成回调的观测时间，二者之差包含 CPU 调度。

用 `--gpu-timing 0` 选对照组，`--gpu-timing 1` 选计时尝试组。后者保留失败样本，具体状态见 `v4l2.last_output.gpu.states`。只有成功查询才计入 GPU 分段，`draw` 和 `compute` 分别统计两眼的绘制和计算区间。使用融合模式时投影也在计算阶段。GPU 相对时间与同步等待有重叠，不可相加。比较计时开关时同时查看 `v4l2.pair_ms` 和 `draw_without_network_ms`，避免误把移到 PTS 之前的等待当成收益。

#### 固定输入探针

也可独立测试支持高通 V4L2 的手机，无需运行游戏。先在 Ubuntu 构建。

```sh
sh tools/build/build_native_android.sh
"$NDK_LLVM_HOME/bin/aarch64-linux-android29-clang++" -std=c++23 -O2 -Wall -Wextra -Werror \
    -static-libstdc++ -Itools/android tools/android/test_v4l2_encoder.cpp native/runtime/v4l2_encoder.cpp \
    -lEGL -lGLESv3 -landroid -llog -o .cache/build/test-v4l2
```

Termux 里在空闲设备上运行，末尾加 `array` 可测双层纹理、两种透明混合和颜色转换。`burst` 连续提交，`recovery` 后半段每次额外等待 30 ms。探针遇忙会等待，并记录 `busy` 次数，实际串流遇忙会在编码前跳过。返回 Ubuntu 后用上面的分析命令去掉 `--trace` 参数分析探针目录。建议另行用 FFmpeg 完整解码核对双眼图案。

```sh
out=$(mktemp -d artifacts/probe-XXXXXX)
su -c "timeout 30 .cache/build/test-v4l2 .cache/build/native-android/libpocketxr_v4l2_helper.so '$out' 216"
```

### 自动码率

`AUTO_RATE=true` 从手动码率切换到自动模式，依次请求 130、80、35 Mbps，最后恢复手动值。`AUTO_RATE=start` 直接以自动 150 Mbps 启动，再执行相同的在线切换。要求初始手动值大于 60 Mbps，至少运行 17 秒，不与其他参数切换测试合用。脚本检查编码器实际后端、接受目标、上限、头显反馈及单个编码段。低帧率源使用 OpenXR，不加 `--images`。

```sh
AUTO_RATE=start sh tools/android/test_quest_stream.sh QUEST_SERIAL PHONE_IP openxr 75 90 90 20 hevc mediacodec
AUTO_RATE=true sh tools/android/test_quest_stream.sh QUEST_SERIAL PHONE_IP openxr 75 90 90 20 hevc v4l2
SLOW_SOURCE=true AUTO_RATE=true sh tools/android/test_quest_stream.sh QUEST_SERIAL PHONE_IP openxr 75 72 90 20 hevc mediacodec
```

### 固定注视点渲染

`GAME_FFR` 默认 0。0 到 4 对应关、低、中、高、极高。`LIVE_FFR=true` 需要至少 15 秒，会循环切换游戏渲染档位，并检查头显有画面、档位生效、编码器连续和最终关闭。`FFR_CHART=true` 需要 `--images`，仅在测试场景使用 4× MSAA 和单像素交替条纹。

```sh
FFR_CHART=true LIVE_FFR=true sh tools/android/test_quest_stream.sh --images QUEST_SERIAL PHONE_IP openxr 100 90 40 19 hevc mediacodec
FFR_CHART=true LIVE_FFR=true sh tools/android/test_quest_stream.sh --images QUEST_SERIAL PHONE_IP vrapi 100 90 40 19 hevc v4l2
```

在 Ubuntu 对每个输出目录执行 `python3 -B tools/android/verify_foveation.py RUN`。它要求源图和编码尺寸相同，验证双眼源图的中心条纹、外围降采样和关闭恢复，在游戏注视点关闭时对齐合成帧并解码核对视频。驱动没有实际降低着色率也会失败。测性能时去掉 `--images` 和 `FFR_CHART`。

### 在线调整与分辨率对照

在 Termux 运行下列隔离场景。第一组固定游戏 150%、90 Hz 和 100 Mbps，按 100% → 120% → Quest 原图 → 100% 切换上限。第二组验证 75% 的游戏不会被自动放大。最后一组固定 100% 游戏画面，联合切换串流分辨率、刷新率、格式、后端、码率、队列、关键帧间隔、声音和手柄参数。V4L2 测试需要已授权的兼容设备。各轮之间等待上一轮退出。

```sh
LIVE_SIZES=true sh tools/android/test_quest_stream.sh QUEST_SERIAL PHONE_IP openxr 150 90 100 25 hevc mediacodec
LIVE_SIZES=true sh tools/android/test_quest_stream.sh QUEST_SERIAL PHONE_IP openxr 150 90 100 25 hevc v4l2
LIVE_SIZES=true sh tools/android/test_quest_stream.sh QUEST_SERIAL PHONE_IP vrapi 150 72 200 25 hevc v4l2
sh tools/android/test_quest_stream.sh QUEST_SERIAL PHONE_IP openxr 75 72 30 6 hevc mediacodec
LIVE_SETTINGS=true CHANGE_RATE=true sh tools/android/test_quest_stream.sh QUEST_SERIAL PHONE_IP vrapi 100 72 30 19 hevc mediacodec
```

在 Ubuntu 对每个输出目录运行 `python3 tools/android/verify_live_settings.py RUN`。核对单次连接、视口尺寸、每段首帧、连续帧号、合成节奏、双眼完整解码及头显显示反馈。切换间隔取旧段最后一对与新段第一对匹配画面的预测显示时间差。`submission_to_decoded_ms` 量到头显解码输出，未测量屏幕发光时间。音频和手柄的参数检查不验证实际听感、收音或手柄响应。

### 仅测手机的分辨率切换

先在 Ubuntu 内构建 `cmake --build .cache/build/native-android --target pocketxr_transport_probe -j8`，安装最新调试包及 Scene 测试包。回到 Termux 执行 `sh tools/android/test_quest_stream.sh --phone-sizes v4l2` 或将后端改为 `mediacodec`。固定 VrApi、150% 游戏渲染、72 Hz、200 Mbps、HEVC 和 25 秒，依次切换 100% → 120% → 150% → 100%。测试端在本机用 TCP 接收并丢弃码流，模拟静止头部姿态，不产生解码和显示反馈。结果目录以 `phone-loopback-` 开头。

在 Ubuntu 运行 `python3 tools/android/verify_live_settings.py --phone-only RUN`。它检查四段的尺寸、帧号、关键帧、实际编码后端及双眼码流离线解码。以每对编码输出中较晚的一眼计算出帧率和跨段间隔。仅本机测试允许使用此参数，不能据此判断热点、Quest 解码和显示性能。

### 手机 GPU 缩小画面对照

在 Ubuntu 内执行以下命令。

```sh
"$NDK_LLVM_HOME/bin/aarch64-linux-android29-clang++" -std=c++23 -O2 -static-libstdc++ tools/android/test_downsample.cpp -lEGL -lGLESv3 -o .cache/test-downsample
```

退出 Ubuntu 后，在手机空闲时运行 `.cache/test-downsample`。对比普通 2D 和双层数组纹理，在相同程序中分别打开和关闭缩小滤波。测试检查 1∶1 采样行一致、150% 下棋盘格混叠降低、条纹对比度提高。每个模式交错测量 30 次单眼绘制，包含 `glFinish`，不含游戏、编码或网络。

## 手机预览的端到端回环

先按上节构建四个 APK，在 Ubuntu 内执行 `sh tools/build/build_streaming_probes.sh` 生成本机 ALVR 接收端。回到 Android / Termux，依次执行以下命令。和普通控制台测试一样，每次运行都会更新安装本项目的 debug 包，保留用户数据。

```sh
sh tools/android/test_control_ui.sh --preview-loopback openxr
sh tools/android/test_control_ui.sh --preview-loopback vrapi
```

两次测试分别输出到 `artifacts/preview-loopback/` 和 `artifacts/preview-loopback-vrapi/`。测试使用隔离的内存配置和模拟追踪。接收端仅在本机接收并确认，离线解码在 Ubuntu 里进行。除 FFmpeg 外需要 Python 3.11 或更高、NumPy 和 Pillow。在 Ubuntu 项目根目录执行以下命令。

```sh
python3 tools/android/test_verify_preview_loopback.py
python3 tools/android/verify_preview_loopback.py
```

只跑一种接口时，第二条命令增加 `--api openxr` 或 `--api vrapi`。默认核对每个发送包、丢弃计数和关键帧恢复。加 `--require-no-drops` 可要求接收码流与编码文件完全一致。两种模式都要求完整解码每个接收帧、双眼标记与应用日志一致、全部手机截图与接收画面对齐。检查结果写入各自目录的 `verification.json`。[测试结果和适用范围](../../docs/control-center.md)

## 四协议离屏检查

先在已有 Ubuntu chroot 内构建：

```sh
sh tools/build/build_android.sh
sh tools/build/build_streaming_probes.sh
```

在 Android / Termux 中运行 `sh tools/android/test_streaming_offscreen.sh`。脚本有测试锁和超时，不启动 Activity、游戏或 ADB。结果保存在 `artifacts/streaming-loopback/`。检查 `auto.json` 的四协议切换和 ALVR、ALXR 轻触，`peer.log` 的媒体收发，`wivrn.json` 的加密重连、音频、手部和两种通知格式，`recenter.json` 的空间重置，以及 `input.log` 的 VrApi 触摸、握把偏移和关节模拟。

## Quest 通知与输入实机检查

确认没有游戏或采集占用串流后，在手机 Termux 执行以下命令。它会在端口 9757 等待 PocketXR Receiver，连接后运行 12 秒。

```sh
flock -n .cache/runtime-phone.lock .cache/build/native-android/pocketxr_stream_server --receiver-check 12
```

在 Quest 上连接手机，首次配对输入终端显示的配对码。第 1 秒出现蓝橙色图标、中文和表情，大小 80%、背景不透明度 50%、中档模糊。让移动色块经过卡片，检查左右眼都只有卡片下方的边缘变柔，文字和图标保持清晰。第 4 秒换成大小 60%、背景不透明度 30% 的纯标题卡片，关闭模糊，1 秒后淡出。检查游戏画面没有残留模糊。可先轻触摇杆、扳机或按键，再放下手柄让双手进入视野。无需授权手机通知。诊断只发送合成图像和两条预设消息。

成功退出表示头显声明支持 PXN2 样式卡片，且手机收到双眼显示反馈。用 `hand_packets` 查看手部消息数，`optical_samples` 查看含光学关节的样本数，`contact_frames` 查看含轻触信号的输入帧数。手柄休眠或没有人在头显前操作时，后两项可以为零。实际手势和卡片外观需分别核对。

在 Ubuntu 构建接收端后再次运行 `sh tools/check.sh`，会使用缓存的 GLM 和 OpenXR 头文件检查非对称视场、双眼间距、旋转和模糊区域投影。手机离屏测试还会用合成应用检查名单、样式、正文隐藏和图标回退。

原版客户端的版本、设置与已验证范围见[多协议接入](../../docs/streaming-backends.md)。后面的 `test_runtime.sh` 和 `test_vrchat_native.sh` 会占用手机前台；用户游戏期间不运行，也不切换 Quest 应用。

## 手机运行时与场景

在已运行的 Ubuntu chroot 内构建测试场景。

```sh
sh tools/build/build_android.sh --with-scene
```

两个测试 APK 为 `android/app/build/outputs/apk/debug/app-debug.apk` 和 `android/scene/build/outputs/apk/debug/scene-debug.apk`。先安装并打开 PocketXR 运行时包，再运行独立场景，让 Android 能发现 broker provider。自有 APK 的手机端测试可从 Termux 执行：

```sh
sh tools/android/test_runtime.sh 6 true
sh tools/android/test_runtime.sh 6 false
```

第二个参数选择一个双层数组 swapchain 或左右眼各一个 2D swapchain。每次测试都有互斥锁、明确时限和退出清理；保存应用帧、合成器帧、双眼 HEVC、原图和统计。测试结束后在 Ubuntu 中对输出目录执行：

```sh
python3 tools/android/verify_runtime_capture.py artifacts/runtime-时间-array-true
```

验证器检查正常完成、有效姿态、图像提交、PTS/帧号、EOS、完整解码，以及至少三个原图样本与对应编码帧的 RGB PSNR。应用帧时间与合成器保存的源时间直接对应，不能把不同帧的相似画面作为通过结果。

远端测试用第三个参数 `false`；第四个参数为等待用户连接的秒数（1–90，默认 90）：

```sh
sh tools/android/test_runtime.sh 600 true false 90
```

这个命令启动手机场景并监听连接。十分钟测试属于后续持续验收；当前原型可使用短测。如已授权自己的 Quest 使用 ADB，Ubuntu 中可用 `python3 tools/android/connect_quest.py 手机地址 六位配对码 --serial 设备序列号` 连接。用户中途退出或切换应用时保留实际时长与结果。

VrApi 库位于 `.cache/build/compat-android/libvrapi.so` 与 `libvrintegrationloader.so`。最小 VrApi 场景已完成两轮 6 秒同进程重入及原图比对，可从 Termux 用 `sh tools/android/test_runtime.sh 6 false true 90 vrapi true` 复现。完整游戏语义仍待验证。WiVRn 协议与 X448 本地检查程序为 `.cache/build/native-android/pocketxr_protocol_check`，它是 Android/ARM64 程序，在 Android 环境运行。

## VRChat 手机诊断与账号

此节需要先按[直启版说明](../../docs/build.zh-CN.md)准备私有输入并运行 `sh tools/build/build_android.sh --direct`。

日常使用请按[桌面直启说明](../../docs/how-it-works.md)操作。已启用直启时，临时替换库的旧脚本会退出。只检查已启用版本能否启动监听时可用 `sh tools/android/test_direct_start.sh`。它会短暂打开并关闭游戏，占用手机前台，只适合游戏已退出、自动协议且允许前台测试的场合。监听成功不能证明已经连上真实头显。

验证 PocketXR 升级时，先记录游戏原版备份的 SHA-256、文件编号和当前生效目录内的四个适配库摘要，再覆盖安装同签名的直启版。核对升级日志 `PocketXRUpdate`。部分系统会跳过升级广播，打开控制台或等游戏进程退出也能触发同步。核对四个生效文件与主包随附文件逐一相同，备份摘要与文件编号保持不变。重复安装相同包后，生效目录也应保持原文件编号。测试时区分脚本清理产生的 `FORCE STOP`、系统回收依赖进程导致的 `DEPENDENCY DIED` 与实际崩溃。

在 Ubuntu 中使用自有 APK 构建 Unity XR 代理并准备恢复校验元数据：

```sh
sh tools/build/build_unity_proxy_android.sh private/quest/vrchat/base.apk
python3 tools/build/prepare_platform_android.py private/quest/vrchat/base.apk
```

手机安装当前 PocketXR APK 后，打开「Quest 游戏账号」并通过浏览器登录 Meta。凭据由应用私有的 Android Keystore 加密存储保存；游戏服务核对已登记的包版本与签名，向游戏返回真实账号、授权和用户证明结果。账号入口未完成登录时，SDK 返回明确错误。

从 Termux 运行有时限的手机诊断：

```sh
sh tools/android/test_platform.sh
sh tools/android/test_vrchat_native.sh 60 true false true true
```

VRChat 脚本的参数依次为观察秒数、显式离线姿态、是否收集线程堆栈、是否启用 Unity XR 代理、是否启用平台适配、是否采样渲染线程帧时间、是否启用离线手柄输入、是否启用直接 AAudio 适配。后三项默认关闭，离线手柄仅能用于离线诊断。脚本占用同一手机测试锁，临时替换适配库，正常结束、失败或中断后恢复并核对哈希，保留原包与游戏数据。直接音频模式还替换 Unity 引擎库并创建临时 AAudio 适配库，结束时一并恢复和删除。

在 Ubuntu 中核验返回的私有输出目录：

```sh
python3 tools/android/verify_game_capture.py private/quest/vrchat/native-时间 --minimum-seconds 60
```

工具核对进程观察、库恢复、应用图层、双眼完整解码并保存预览，期望尺寸从 `runtime/stream-profile.json` 读取。`--require-quest-microphone` 另外要求实际非零头显 PCM 已进入游戏输入。游戏可玩性由用户确认与实际场景证据单独记录。诊断的强制停止可能留下最后一条不完整帧日志，工具明确记录这一情况。

在原库状态下复现历史开发短测可执行 `sh tools/android/test_vrchat_native.sh 180 false false true true false false true`，配对码由脚本输出，使用上述 ADB 连接工具。观察达到目的后创建输出目录中的 `stop-observation` 可提前结束并恢复原库。VRChat 已由用户确认进入游戏、操作和声音正常，真实账号登录保留。

## 双向音频

当前 VRChat 首选直接 AAudio 适配：游戏输出进入私有 PCM 队列，再通过运行时和 WiVRn 发送 48 kHz 双声道 PCM16 到 Quest，不需要 MediaProjection。AAudio 输入使用静音输出流提供时钟，实际回调或阻塞读取来自 Quest 的 48 kHz 单声道 PCM，不打开手机麦克风。用户已确认游戏声音正常，最新游戏捕获验证了非零 Quest 麦克风进入输入接口。

可选的「设置 → 备用音频 → 共享游戏声音」通过 Android 的媒体共享确认，只采集开始共享时所选游戏的 UID，并送入私有音频管道。结束后点击「停止共享」或通知中的停止按钮。

游戏的 VrApi 麦克风接口也读取实际 Quest 的 48 kHz 单声道 PCM。需接受头显麦克风权限；消费缓慢时丢弃过旧数据，断线后清空缓冲。统计分别记录收到、读取、非零和丢弃样本，不能用手机录音替代头显输入。

## 百分比分辨率与重置

PocketXR →「游戏配置」→「画面」按包名保存游戏渲染比例、缩放位置、串流上限、目标刷新率和总码率。Quest 3 的 100% 为每眼 2064×2208，250% 为每眼 5160×5520。游戏渲染与 HEVC 编码尺寸分开记录，详见[串流设置](../../docs/streaming-settings.md)。用 `sh tools/android/test_control_ui.sh --scale-250` 可在 Android 上运行隔离的双接口 250% 离屏测试。该测试显式解除面板上限以验证编码预算。解码与比对步骤见[控制台说明](../../docs/control-center.md)。

构建运行时同时生成 `.cache/build/runtime-android/pocketxr_recenter_probe`。在 Android/Termux 中运行，它用实际 Monado 空间图检查头部与双手、眼高、地板、参考空间事件及退出；加密回环还检查 WiVRn 重置标记的延后和去重。此项不直接测试 Quest 重置。

当前手机端探针：

```sh
.cache/build/native-android/pocketxr_audio_probe
.cache/build/compat-android/pocketxr_platform_probe "$PWD/.cache/build/compat-android/libovrplatformloader.so"
```

前者检查 PCM 转换、有界队列和并发读写，后者检查实际 SDK 异步错误、消息释放与没有头显时的麦克风生命周期；`test_platform.sh` 另外核对 Android Keystore、音频管道回读和调用者边界。

## 性能记录

手机本机的加密 TCP 音频与重连检查（Android/Termux 中执行，无需头显）：

```sh
mkdir -p artifacts/transport-loopback
flock -n .cache/runtime-phone.lock .cache/build/native-android/pocketxr_transport_probe \
  artifacts/transport-loopback > artifacts/transport-loopback/result.json
```

探针使用独立临时配对状态，检查双向 PCM、32 条合并消息的批量接收、麦克风边界和开关、触觉指令、UDP 视频与反馈、断连记录及已配对重连。回环只覆盖手机本机，实际声音、输入、无线传输和持续连接仍需在 Quest 上验收。

构建生成 `.cache/build/native-android/pocketxr_phone_metrics`，手机诊断自动保存每秒频率、温度与电池原始数据。整段 WiVRn 视频反馈也写入每个测试的私有输出目录，避免把末尾窗口作为整段结果。

显式采样渲染线程的 CPU 与 GPU 时间区间：

```sh
sh tools/android/test_vrchat_native.sh 20 true false true true true
```

CPU 指标为渲染线程的 `CLOCK_THREAD_CPUTIME_ID`，GPU 指标为 SDK `BeginFrame → SubmitFrame` 的 GL 时间戳区间。读取前先检查 GPU 查询是否完成，采样默认关闭。它们不等于整应用的 CPU/GPU 忙碌时间；20 秒欢迎界面的探针不能代替 20 分钟同世界、同 avatar 负载的性能对照。

在 Ubuntu 中生成整段汇总：

```sh
python3 tools/android/report_benchmark.py private/quest/vrchat/native-时间 --minimum-seconds 1200
```

汇总区分实际解码、预测显示时间、持续时长、重连、渲染线程样本、功耗校准和 Quest 本地对照。客户端预测显示时间不能作为光学延迟；未提供真实远端时长与可比负载时不会标为基准完成。

`single_session_source_span_met` 要求单次反馈会话中不同源画面的首次双眼显示跨度达到指定时长。`remote_duration_gate_passed` 还要求在线运行时长足够，并由传输汇总确认只有一次连接。缺失传输汇总时仍可查看画面跨度。跨度只校验首尾，须结合 `longest_source_gap_ms`、逐分钟覆盖率和队列趋势判断稳定性。

优先读取 `transport-summary.json`（`transport_source=final`）。显式选择 PocketXR 或 WiVRn 并启用诊断时，先断开接收端，让手机端完成反馈写入，再结束游戏。若游戏仍在等待重连，运行时会留下 `transport-disconnect-summary.json`，新连接开始时清除。自动协议不使用这份快照。缺少最终汇总时，报告只在唯一反馈文件的名称、原始记录总数及带显示时间的记录数全部相符时采用快照（`disconnect`）。快照不匹配（`unverified_disconnect`）或两种汇总均缺失（`missing`）时，远端时长检查不通过。

Quest 本地运行时，对单个游戏进程采集 `adb logcat --pid=PID -v epoch -T 1 VrApi:I '*:S'`，将输出保存到私有目录。下例在 Ubuntu 中跳过开头 60 秒，支持原始日志或已有的 `quest-metrics.jsonl`。需要 20 分钟有效样本时，还要为启动和预热另留时间。

```sh
python3 -B tools/android/collect_quest_metrics.py --report RUN/quest-vrapi.txt --skip-seconds 60
```

先查看有效样本跨度、最大采样间隔、刷新率分布和进程核对结果。前半段与后半段按时间中点划分。均值、P1、P5 和中位数对每条 VrApi 应用 FPS 报告等权统计，保留零值和超过刷新率的报告。低分位反映报告周期内的低帧率，无法推算单帧时长。对照手机时，需另行确认世界、人物负载、视角、眼图尺寸和刷新率。接收端的刷新次数和去重后的串流画面率都不能直接作为 Quest 本地游戏帧率。

## APK 静态审计

在 Ubuntu 的项目目录运行：

```sh
python3 tools/android/audit_apk.py private/quest/vrchat/base.apk \
  --output private/quest/vrchat/audit
```

如有 split APK，把全部 APK 作为位置参数传入。工具使用已有 SDK 的原生 ARM64 `aapt2` 与 NDK 的 `llvm-readelf`，不需要额外 Python 包。输出包含包哈希、Manifest、ABI、原生库、动态依赖与 XR/平台导入；静态字符串只是候选，不证明实际调用。

APK 签名检查也在 Ubuntu 中进行：

```sh
"$ANDROID_HOME/build-tools/37.0.0/apksigner" verify private/quest/vrchat/base.apk
```

当前样本的 58 个 VrApi 导入名称比较：

```sh
python3 tools/android/compare_vrapi.py \
  private/quest/vrchat/audit/apk-audit.json \
  .cache/deps/venture/src/android_game/vrapi/exports.map \
  --output artifacts/vrchat-vrapi-names.json
```

上游 Venture 快照需与 [评估报告](../../docs/feasibility.md) 的固定提交一致。比较结果仅覆盖符号名称，未检查 ABI、符号版本或行为。空导入集合、缺失审计或原生符号检查失败会报错。

## 编码探针构建

在 Ubuntu 的项目目录运行；已有会话时在其中继续：

```sh
mkdir -p .cache
"$NDK_LLVM_HOME/bin/aarch64-linux-android28-clang++" \
  -std=c++17 -O2 -Wall -Wextra -Werror -static-libstdc++ \
  tools/android/codec_probe.cpp \
  -lmediandk -lEGL -lGLESv2 -landroid -llog \
  -o .cache/codec-probe-android
```

如果没有其他 Ubuntu 会话，可从 Termux 用 `ubuntu bash -lc '…'` 执行上述构建。不要在 Termux 安装编译依赖，也不要用 Ubuntu 的 glibc 编译器替代 Android NDK 编译器。

## 在 Android/Termux 执行

单路小分辨率诊断：

```sh
sh tools/android/run_codec_probe.sh \
  .cache/codec-probe-android artifacts/codec-avc-640 \
  video/avc 640 640 72 2 1
```

双眼 HEVC 诊断：

```sh
sh tools/android/run_codec_probe.sh \
  .cache/codec-probe-android artifacts/codec-hevc-1280-dual \
  video/hevc 1280 1280 72 6 2
```

包装脚本按实验时长设置额外 10 秒超时宽限，必要时再等 2 秒后强制结束；记录命令参数、设备/API/UID、统计、stderr、可取得的本 UID Android 日志和退出码。仅管理自己启动的日志进程，不占用手机前台。日志权限或 OEM 限制可能使 Android logcat 文件为空。

成功要求每路 `submitted == output`、`unmatched_pts == 0`、`eos == true`，且返回 0。返回 124 表示超时；有统计输出但返回 124 也不算通过。空样本延迟的 `-1` 表示未获得测量值。

该探针只从 GLES 合成简单图案到 MediaCodec Surface，统计提交时间到编码输出的间隔。它不测试游戏负载、AHardwareBuffer 跨进程共享、码流解码、WiVRn 协议或端到端显示；本轮也没有保存码流用于解码验证。完整 M1 需使用标准 Android 测试 APK 并增加内容解码验证。

## 初期 CLI 探针结果（历史）

2026-12-13：NDK 构建与实际 APK 名称比较通过。旧 CLI 编码探针阻塞；修订版在单路 AVC 640×640、72 Hz、2 秒下提交 144 帧，但输出为 0、无 EOS，清理阶段超时；root 对照同样失败。硬件编码基线未通过。

原包手机启动日志在 `private/quest/vrchat/phone-smoke/`：安装和 Activity 启动返回成功，进程随后信号 11 退出，无函数级 backtrace。重新进行前台测试时应使用有超时、退出清理的脚本，保留前一次结果；本次没有成功运行兼容层或完成游戏串流。

## Quest 游戏导入

「游戏库 → 从头显导入」只读取 Quest 上已安装 VR 应用的 APK 与标准 OBB。首次连接需在头显中明确授权 Android Debug Bridge。请在可信局域网使用，通常输入 `Quest IPv4:5555`。仅导入自己有权复制的应用。APK 签名和包名会再次验证，安装使用 Android 系统确认界面。手机 root 只用于补充标准 OBB。不会复制 Quest 私有存档或账号，也不直接调用 Quest Store 下载接口。更新游戏需先在 Quest 更新，再重新读取。

实际复制测试使用独立虚拟显示，保持 Quest 唤醒。先在手机 Termux 通过 ADB 连接自己的头显，再用已安装的调试版和测试包运行以下命令。将 QUEST_SERIAL 替换为局域网 IP 和端口。

```sh
su -c 'am instrument -w -r -e quest_copy QUEST_SERIAL org.pocketxr.test/org.pocketxr.OffscreenRunner'
```

该模式只读、校验并立即删除临时 APK，不调用安装器。

商店验证与上面的测试分开。标准离屏测试通过本地签名的测试 APK 和模拟下载源检查队列顺序、暂停后重建、续传、版本变化、账号变化、安装期间禁止移除、签名和文件长度。示例商店截图使用模拟数据。真实账号验收须由账号持有人登录并选定自有游戏。先在「游戏库 → 已购游戏」验证可读、版本、下载、暂停和继续，再经本人确认测试系统安装、补资源和更新。测试报告只记录步骤结果，不保存登录回调、授权地址或个人游戏目录。

### 商店查询回归

在 Ubuntu 中准备好固定版本的 Venture 与 nlohmann-json 后运行 `sh tools/android/test_store_catalog.sh`。此测试使用真实解析器和模拟响应，覆盖混合平台、游标停滞、部分列表、试用授权、限流和认证失败。

在手机安装同一构建的调试包与测试包后，仅在游戏、串流和下载均已退出时运行以下测试。Android instrumentation 会重启 PocketXR 进程。

```sh
su -c 'am instrument -w -r -e quest_store fixtures org.pocketxr.test/org.pocketxr.OffscreenRunner'
```

`fixtures` 使用离线数据。若账号持有人已登录并同意复测实际查询，可将参数改为 `-e quest_store listing`。该模式仅通过应用正常的商店接口查询已购库，不下载或安装，测试输出的 `catalog` 仅包含 complete、partial、empty、signed_out 或错误分类。不能用这个模式的结果推断具体游戏可下载。
