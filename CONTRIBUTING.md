# Contributing · 参与开发

Issues and pull requests are welcome in English or Chinese. For sensitive reports see [Security](SECURITY.md).

1. Start with the [Scene build](docs/build.md). No private inputs or headset are needed for the host checks.
2. Keep changes focused. For UI changes, edit both `values/strings.xml` and `values-zh/strings.xml` in the relevant module. Keep numbered format arguments aligned. Update both guides when a workflow changes.
3. Stage new files and run `sh tools/check.sh` from the repository root. This needs Git, a C++23 compiler, Python 3.12+, NumPy and Pillow. For Android or native changes also follow the build guide. State what ran, including any device, client and protocol used, and what remains untested.
4. Review `git diff --cached` before committing. Keep private files, local build paths, recordings, account information, device identifiers and raw logs out of issues, commits and screenshots. Preserve upstream notices and document new dependencies in [third_party](third_party/README.md).

For bug reports, include a minimal reproduction, expected and actual results, commit, phone model and Android version. Distinguish offline Scene, local loopback and a real headset connection.

## 中文

欢迎用中文或英文提交 Issue 和 PR。敏感问题请看[安全说明](SECURITY.md)。

1. 从 [Scene 默认版](docs/build.zh-CN.md)开始。宿主检查不需要私有文件或头显。
2. 一次处理一个问题。界面改动要同步对应模块的 `values/strings.xml` 与 `values-zh/strings.xml`，保留占位符编号和类型。流程有变动时同步中英文教程。
3. 暂存新增文件，在项目根目录运行 `sh tools/check.sh`，需要 Git、C++23 编译器、Python 3.12 及以上、NumPy 和 Pillow。Android 和原生改动还需按构建说明验证。请注明已测与未测范围，以及使用的设备、客户端和协议。
4. 提交前查看 `git diff --cached`。不要在提交、反馈或截图中包含私有文件、本机路径、录屏、账号、设备标识或原始日志。保留上游声明，并在[第三方说明](third_party/README.md)登记新增依赖。

反馈问题请附最小复现步骤、预期和实际表现、提交号、机型与 Android 版本，并说明是离线场景、本机回环还是真实头显串流。
