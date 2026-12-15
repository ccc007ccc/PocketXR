# Using PocketXR

[简体中文](usage.zh-CN.md) · [Home](../README.md) · [Build from source](build.md)

## Install and test

Use an ARM64 phone running Android 10 or later with Vulkan, OpenGL ES 3 and hardware HEVC encoding. Start with Scene. It needs no game files, account or root.

1. Build `app-debug.apk` and `scene-debug.apk` and install **both on the phone**, not on the headset. Use matching builds signed with the same key. If an installed version has a different signature, stop before uninstalling anything, especially with direct launch enabled.
2. Open **PocketXR** first so Android can discover the runtime. Select **PocketXR Scene** in the profile menu. Choose **Tools → OpenXR → Offline 6 s**.
3. Look for **Scene test passed** and a nonzero frame count. Go back and repeat with **VrApi**. This checks local rendering and encoding with simulated tracking, not a headset connection. Phone preview is off by default.

Both apps follow the system language. On Android 13+ devices with per-app language settings, choose English or Simplified Chinese separately under each app's system **App info → Language**. Other languages fall back to English.

## Connect a headset

Use the same trusted LAN without client isolation. Install a compatible client **on the headset**. These links point to the tested upstream versions.

| Client | Connection |
| --- | --- |
| [WiVRn v26.11](https://github.com/WiVRn/WiVRn/releases/tag/v26.11) | On the headset, connect to the **phone** address shown on screen, port `9757`. Enter the pairing code shown on the phone on first use. |
| [ALVR v20.14.1](https://github.com/alvr-org/ALVR/releases/tag/v20.14.1) or [ALXR nightly](https://github.com/korejan/ALXR-nightly/releases/tag/v0.85.0%2Bnightly.2026.12.13) | Open the client and wait for discovery. If it fails, enter the **headset** IPv4 address in **Stream**, save and restart Scene. |

1. Select **Stream → Auto** or a specific protocol and save changes. Auto accepts the first ready client.
2. Choose **Tools → OpenXR → Stream 60 s**. Open the client while Scene waits for up to 90 seconds. The 60-second test starts after connection.
3. Check the connected status, per-eye resolution and frame rate. Look around and move the controllers in the scene. **Stop and return** ends the session early. A disconnect at the time limit is expected.

## Tune video and audio

Start with **Balanced**: 75% render scale, 72 Hz, 30 Mbps total and phone preview off. Select **Save** after editing. The globe changes video defaults. Editing video per game creates an override; enable **Use video defaults** and save to inherit again.

- **Live changes:** total bitrate and phone preview. Right eye uses less power than side by side. The 24 fps preview limit is not the headset rate.
- **Restart the game or scene:** scale (50% to 250%), refresh rate, protocol and other options. High render resolutions may be downscaled before encoding. Check the stream dimensions per eye.
- **Input:** game audio and the headset microphone are independent. Only try **Tools → Share game audio** if direct audio is missing. Select **Stop sharing** when done.

## Optional direct launch

Requires a [direct build](build.md), root access and your own installed Quest VRChat `2026.4.2p3` (`1016070`). The APK, original libraries and system AAudio library must match the tested hashes. Adding another package only saves settings.

1. Back up important data and fully exit the game. Select **VRChat → Home → Enable direct launch**. Review the prompt and grant root. The helper backs up and switches installed native libraries, leaving the APK and saves intact. Wait for **Direct launch enabled**.
2. If platform authorization is needed, use **Tools → Quest account** to sign in through a browser with the Meta account that owns the game. Return and refresh. In-game sign-in is separate.
3. Start from the game icon or **Launch** and connect the headset as above.
4. **Before updating the game or uninstalling PocketXR**, close the game and select **VRChat → Home → Restore**. Confirm the status returns to **Direct launch off**. If verification fails, stop and retain the installation, backups and data. Do not delete libraries manually. Sign out on shared devices.

## Troubleshooting

| Symptom | First check |
| --- | --- |
| Scene or runtime unavailable | Install both matching APKs under the same Android user. Open PocketXR first and retry offline. |
| Waiting for headset | Confirm client version, address direction and LAN isolation. Close other clients and select one protocol. Never forward ports to the internet. |
| Heat, dropped frames or encoder failure | Disable preview, try 50% or 75% at 72 Hz, then **Tools → Run encoder test**. |
| No direct launch button | Verify build type and game version. The default build is for Scene. Do not bypass checks. |

For reports include phone model, Android version, protocol, client version and reproduction steps. Remove accounts, pairing codes, LAN addresses, APKs and raw logs.
