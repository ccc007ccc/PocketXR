# Venture Platform SDK 覆盖清单

固定对照源码位于本机忽略目录 `.cache/deps/venture/src/runtime/hle/ovrplatform`。该目录是构建输入，不属于可提交源码。API 名称、参数和结果类型以 Venture 生成文件为准。此表区分符号存在、请求有处理器、服务端可用和设备验证，不能把导出符号数量当作功能完成率。

## 当前覆盖

| 功能组 | Venture 请求数 | PocketXR 当前证据 | 状态 |
| --- | ---: | --- | --- |
| Platform 总请求 | 240 | 固定版本导出表与 Android ABI 已接入。Session 现在接入 Venture 的本地 emulated handlers、social/progression handlers、CloudStorage 和账号 Broker 图请求路由。资源异步队列仍单独限制。 | 入口全部接入，按服务组区分本地语义、在线账号语义和明确不支持 |
| 身份、商品与购买读取 | 7 个 IAP 请求，另有用户身份接口 | 24 个受限读取入口通过离线回归，Java 与原生请求共享会话。 | 模拟服务已测，真实账号服务待测 |
| 好友、目的地与邀请读取 | 30 个 User 请求及社交入口 | Venture 社交处理器已注册，在线请求经账号 Broker 的受限 Graph 路由。 | 离线测试已过，真实社交账号结果待测 |
| 排行榜与成就读取 | 9 个 Leaderboard 请求、9 个 Achievements 请求 | 读取、分页、写入和解锁处理器已注册。在线请求经账号 Broker，写入仍受已登记账号和应用身份保护。 | 解析和错误码离线通过，真实写入待测 |
| 资源和语言包 | 13 个 AssetFile 请求、2 个 LanguagePack 请求 | 15 个入口均已注册。列表、状态、按 ID/名称查询和当前语言包已实现，其余入口返回稳定的 `unsupported` 结果，等待手机队列接入。 | 5 个读取入口已测，10 个操作明确不支持 |
| 应用生命周期与启动参数 | 3 个 ApplicationLifecycle 请求，另有 GroupPresence 和 Application 启动接口 | Venture Session 本地生命周期、GroupPresence 状态和启动详情处理器已接入。跨应用启动仍按 PocketXR 安全边界处理。 | 本地语义已接入，深层链接现场验收待测 |
| 云存档 | CloudStorage2 与 CloudStorage v1 | CloudStorage v1 使用游戏外部文件目录持久化。CloudStorage2 返回同一安全目录。 | 离线和本地路径已测 |
| 其他服务 | 房间、派对、匹配、挑战、UserDataStore、系统对话、直播、设备和 NetSync | Venture 本地 emulated handlers 已接入，网络和真实头显服务缺失时返回设备侧定义的空状态或本地结果。 | 处理器已接入，逐项行为回归待补 |

## 资源接口逐项状态

| 请求 | Venture 行为 | PocketXR 状态 |
| --- | --- | --- |
| `ovr_AssetFile_GetList` | 返回资源详情数组 | 已实现并在手机离屏测试 |
| `ovr_AssetFile_Status`、`StatusById`、`StatusByName` | 按 ID 或名称查询状态 | 已实现，手机测试覆盖 ID、名称后缀及文件大小检查 |
| `ovr_AssetFile_Download`、`DownloadById`、`DownloadByName` | 异步下载并发送进度通知 | 已注册，当前返回 `unsupported`。已有商店队列只处理 UI 安装任务，尚未接游戏进程请求和 SDK 通知 |
| `ovr_AssetFile_DownloadCancel` 及两个别名 | 取消进行中的资源下载 | 已注册，当前返回 `unsupported` |
| `ovr_AssetFile_Delete` 及两个别名 | 删除资源并返回结果模型 | 已注册，当前返回 `unsupported` |
| `ovr_LanguagePack_GetCurrent` | 选择并返回已安装的当前语言包 | 已实现。完整标签优先于主语言标签 |
| `ovr_LanguagePack_SetCurrent` | 下载或选定语言包，完成后保存语言状态 | 已注册，当前返回 `unsupported` |

Venture 的 `AssetService` 可复用的部分是模型、参数校验、别名映射、进度字段、结果语义和语言匹配规则。它的下载执行器依赖 Venture `Manager`、启动器 Binder/IPC、安装目录计划文件、OBB 同步和应用内购买授权。PocketXR 目前仍未把游戏进程资源请求接入商店队列，因此下载、取消、删除和语言切换继续返回明确的 `unsupported`，避免伪装成和 Venture 相同的交付能力。

## 下一组工作顺序

1. 先让剩余资源请求以准确的错误码和正确结果模型响应，补齐请求别名与模型测试，避免空句柄被误认为“实现”。
2. 设计带调用身份校验的资源队列 Binder 操作。复用现有商店下载校验和续传机制，但队列任务必须绑定已登记应用、账号、构建、资源 ID 与文件名。
3. 接入游戏 OBB 目录安全写入、原子完成、取消清理和安装状态检查，再实现进度通知及语言选择。
4. 每个步骤先跑 Ubuntu 离线测试和 Debug 构建，再用独立测试应用在手机验收。真实商业资源只在明确选定的自有应用上验证。

## 工作区管理

本轮开始时工作区有 64 个已修改跟踪文件和 26 个未跟踪路径，跨 UI、串流、直启、平台服务和文档，无法从 Git 状态可靠区分这些内容的原始批次。此前无暂存改动。没有将它们混成一个提交，也没有重置或覆盖任何内容。`.cache/` 与 `artifacts/` 已由 `.gitignore` 排除，包含大量依赖、构建结果和测试证据；当前磁盘余量约 16 GiB，未删除证据或构建目录。

后续提交应按依赖闭合的功能切片逐个暂存，先审阅该切片的 staged diff，再运行对应构建和检查。已有跨模块改动需要先经用户与历史变更记录确认归属，再拆分提交。新增构建日志和设备结果继续放在忽略目录，只有可复现步骤与汇总进入文档。
