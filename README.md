# PocketXR

English · [简体中文](README.zh-CN.md) · [User guide](docs/usage.md) · [Build](docs/build.md)

PocketXR is an experimental Android ARM64 XR runtime. A **phone** runs the app, renders both eyes and encodes HEVC. A **Quest headset** supplies tracking and input, decodes video and plays audio. No PC is needed during streaming.

## Try it

1. [Build both APKs](docs/build.md) with `sh tools/build/build_android.sh`. The default build needs no game files. Install **PocketXR** and **PocketXR Scene** on the phone, then open PocketXR first.
2. Select **PocketXR Scene → Tools → OpenXR → Offline 6 s**. Expect **Scene test passed**. Repeat with **VrApi**. No root, account or headset is needed for these checks.
3. For a live test, put both devices on the same trusted LAN. Select **Stream 60 s**, open a compatible headset client and [connect](docs/usage.md#connect-a-headset).

## Scope

| Path | Requirements | Evidence |
| --- | --- | --- |
| Scene | ARM64 Android 10+, compatible graphics and HEVC hardware | OpenXR and VrApi stereo checks; Quest 3 streaming tests |
| Direct launch | Optional `--direct` build, root, matching system audio library and your own supported game | Quest VRChat `2026.4.2p3` (`1016070`) with WiVRn; **not** arbitrary APKs |

Tested clients: WiVRn `v26.11`, ALVR `v20.14.1`, ALXR `v0.85.0+nightly.2026.12.13`. Short runs on a Snapdragon 8 Elite phone are not a compatibility or sustained performance guarantee. English and Simplified Chinese are available in both Android apps.

**Before uninstalling PocketXR or updating an adapted game, close the game and use Restore.** Direct launch switches installed native libraries. Read the [limitations and recovery steps](docs/usage.md#optional-direct-launch) first. This repository contains source, not games, account data or signed releases.

## Development

| Directory | Contents |
| --- | --- |
| `android/app`, `scene`, `shared` | Runtime broker and console, test application, shared theme and test harness |
| `native/runtime`, `compat`, `platform`, `alvr` | OpenXR compositor, VrApi adapters, platform bridge, Rust transports |
| `tools/build`, `android`, `quest` | Dependency preparation, builds, device checks and headset utilities |
| `third_party`, `docs` | [Pinned sources](third_party/sources.json), [notices](third_party/README.md), guides and [historical validation (Chinese)](docs/validation.zh-CN.md) |

[Contributing](CONTRIBUTING.md) · [Security and privacy](SECURITY.md) · [GPL-3.0-or-later](LICENSE). Third-party files retain their own licenses. PocketXR is independent of Meta, VRChat and the upstream projects.
