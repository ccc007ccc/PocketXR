# First game

[简体中文](usage.zh-CN.md) · [Home](../README.md)

You need a rooted ARM64 phone running Android 10+ and a Quest headset. Install your own **Quest** copy of VRChat `2026.4.2p3` (`1016070`) on the phone, not the mobile edition.

1. **Install** [PocketXR](https://github.com/ccc007ccc/PocketXR/releases/latest/download/PocketXR.apk) on the phone and [WiVRn](https://github.com/WiVRn/WiVRn/releases/download/v26.11/WiVRn-release.apk) on the headset. Join the same Wi-Fi network.
2. **Enable**: back up your data and close the game. Open PocketXR → VRChat → Home → **Enable direct launch**. Grant root and wait for **Direct launch enabled**.
3. **Play**: tap **Launch**. Open WiVRn on the headset and connect to the address shown on the phone. Enter the pairing code on first use. Next time, tap the VRChat icon on your phone.

**Before updating the game or removing PocketXR**, close the game, tap **Home → Restore** and confirm. If it fails, keep the app and backups. Do not delete files manually.

## Troubleshooting

- **Mismatch**: the game or system audio library is unsupported. Do not replace it manually.
- **Platform login required**: sign in with your Meta account under **Tools → Quest account**.
- **Cannot connect**: use the same non-guest Wi-Fi network and enter the phone address manually, port `9757`.
- **Stuttering**: try 50% and 72 Hz under **Video**, save and restart the game.
- **Coming from a developer build**: the signing keys differ. Restore the game in the old app and back up your settings before uninstalling it.
