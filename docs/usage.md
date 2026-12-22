# First game

[简体中文](usage.zh-CN.md) · [Home](../README.md)

You need a rooted ARM64 phone running Android 10+ and a Quest headset. Install your own **Quest** copy of VRChat `2026.4.2p3` (`1016070`) on the phone, not the mobile edition.

From v0.4.0, the phone accepts PocketXR Receiver by default. To use WiVRn, ALVR or ALXR, enable **Stream → Allow other streaming protocols**, save and restart the game. Other clients may stutter, add latency or lack features.

1. **Install** PocketXR on the phone and the matching **PocketXR Receiver** APK on the headset. Join the same Wi-Fi network.
2. **Enable**: back up your data and close the game. Open PocketXR → VRChat → Home → **Enable direct launch**. Grant root and wait for **Direct launch enabled**.
3. **Play**: tap **Launch**. Open PocketXR Receiver on the headset and connect to the address shown on the phone. Enter the pairing code on first use. Next time, tap the VRChat icon on your phone.

Open **Video** to set game and stream resolution separately. Restart the game to change its render target. By default the phone downsamples a 150% render to 100% before encoding and sends a 75% render at 75%. Turn off **Limit stream to headset resolution** to adjust the ceiling manually. Select **Quest** to send as much of the original image as the encoder allows and let the headset scale it. Saving changes during a PocketXR or WiVRn session may briefly pause the picture. **Fixed foveated rendering** can reduce peripheral shading in supported Qualcomm GLES games.

**Bitrate** starts in manual mode. Enable **Video → Automatic bitrate** to set a target and a stereo limit, initially 100 and 200 Mbps. For a higher starting point, set the target to 150 Mbps and leave the limit at 200. Save during play to apply. The encoder target can drop below your preference during congestion. Turning automatic bitrate off restores your manual value.

**My presets** lets you reuse video settings across games. Adjust the settings, tap **New** and enter a name. Select a preset and tap **Save** at the top to apply it to a game. Use the menu next to a preset to update, rename or delete it. Deleting a preset leaves saved game settings intact.

**To choose a codec**, connect with PocketXR Receiver once and open **Stream → Video codec**. Auto prefers H.265. The list shows compatible formats for this phone and the last headset. AV1 requires hardware support at both ends. PocketXR and WiVRn support live codec and backend changes.

**To choose an encoder backend**, open **Stream → Encoder backend**. Auto uses MediaCodec. To try **V4L2 (beta)**, select it and save. Start with PocketXR Receiver and H.265. H.264 also works. This option requires root access for PocketXR and has been tested with KernelSU on a OnePlus PJZ110 and Quest 3. AV1, ALVR, ALXR and unavailable drivers fall back to MediaCodec. Check the active backend on the same page while connected. Video defaults apply to games that follow them. Custom profiles retain their own settings.

**To update PocketXR**, install the new direct launch build signed with the same key. PocketXR automatically refreshes the bundled adapters for games with direct launch enabled. It keeps the original backup and defers changes while the game is running. Some phones block the update broadcast. To use the new libraries on the first run, tap **Launch** in PocketXR. Starting from the game icon may use the previous libraries once. PocketXR checks again when the game process exits.

**Before updating the game or removing PocketXR**, close the game, tap **Home → Restore** and confirm. If it fails, keep the app and backups. Do not delete files manually.

## Importing a Quest game

Open **Tools → Import game from Quest**. Pick **From headset** to copy the installed APK and standard OBB over authorized LAN ADB. Enter the headset LAN IPv4 address (port 5555 by default) and approve debugging in the headset. Keep the page open. For updates, update the headset copy and refresh the list. Pick the experimental **Quest Store** option to sign in to the Meta account that owns the game, review the current Quest build and fetch its APK and standard OBB. Android displays an installation confirmation. PocketXR checks package, version and APK signer. Store downloads use Venture to check ownership and are pending live validation. Missing standard OBB files require root. Existing files stay in place. It does not transfer private saves or the remaining Store asset catalog. A game with required extra assets may not launch until they are supported. Restore VRChat direct-launch libraries before updating it.

## Troubleshooting

- **Mismatch**: the game or system audio library is unsupported. Do not replace it manually.
- **Platform login required**: sign in with your Meta account under **Tools → Quest account**.
- **Cannot connect**: use the same non-guest Wi-Fi network and enter the phone address manually, port `9757`.
- **Stuttering** can have several causes. Compare game and headset frame rates on Home. Try automatic bitrate for network congestion or a lower stream limit for long encode times. Lower game render scale and restart if the game itself is slow.
- **Coming from a developer build**: the signing keys differ. Restore the game in the old app and back up your settings before uninstalling it.
