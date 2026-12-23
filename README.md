# PocketXR

English · [简体中文](README.zh-CN.md)

Run the Quest version of VRChat on an Android phone and play in your headset. No PC needed.

**Requirements:** a rooted ARM64 phone running Android 10+ with your own copy of Quest VRChat `2026.4.2p3` (`1016070`) installed. Tested on a Snapdragon 8 Elite phone and Quest 3. The game and phone audio library must match the tested builds.

## Get started

[Download the phone app](https://github.com/ccc007ccc/PocketXR/releases/latest/download/PocketXR.apk) · [Download the Quest receiver](https://github.com/ccc007ccc/PocketXR/releases/latest/download/PocketXR-Receiver.apk)

1. Install `PocketXR.apk` on the phone and the matching `PocketXR-Receiver.apk` on the headset. Join the same Wi-Fi.
2. Back up your data and close the game. Open PocketXR → VRChat → Home → **Enable direct launch**. Grant root access.
3. Tap **Launch**. In PocketXR Receiver, connect to the address on your phone and enter the pairing code on first use.

Next time, tap the VRChat icon on your phone. **Before updating the game or uninstalling PocketXR, close the game and tap Home → Manage game (…) → Restore.**

Use **Video** to set game and stream resolution. Set the bitrate under **Stream**. Automatic bitrate is optional and has a configurable target and limit. Save combinations under **Home → My presets → New**. To keep using WiVRn, ALVR or ALXR, enable compatibility under **Stream**, save and restart the game.

[Help](docs/usage.md) · [Releases](https://github.com/ccc007ccc/PocketXR/releases) · [How it works (Chinese)](docs/how-it-works.md)

<details>
<summary>Development and licensing</summary>

[Build](docs/build.md) · [Validation (Chinese)](docs/validation.zh-CN.md) · [Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) · [Third-party notices](third_party/README.md) · [GPL-3.0-or-later](LICENSE)

Development builds offer experimental direct launch for other ARM64 OpenXR and VrApi titles in Library. See [usage and limitations](docs/usage.md). You can import a game from an authorized Quest. The store option is experimental. Check game compatibility before updating.

PocketXR is unaffiliated with Meta, VRChat or the upstream projects. No games or accounts are included.

</details>
