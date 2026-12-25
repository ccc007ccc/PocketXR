# First game

[简体中文](usage.zh-CN.md) · [Home](../README.md)

You need a rooted ARM64 phone running Android 10+ and a Quest headset. Install your own **Quest** copy of VRChat `2026.4.2p3` (`1016070`) on the phone, not the mobile edition.

From v0.4.0, the phone accepts PocketXR Receiver by default. To use WiVRn, ALVR or ALXR, enable **Stream → Allow other streaming protocols**, save and restart the game. Other clients may stutter, add latency or lack features.

1. **Install** PocketXR on the phone and the matching **PocketXR Receiver** APK on the headset. Join the same Wi-Fi network.
2. **Enable**: back up your data and close the game. Open PocketXR → VRChat → Home → **Enable direct launch**. Grant root and wait for **Direct launch enabled**.
3. **Play**: tap **Launch**. Open PocketXR Receiver on the headset and connect to the address shown on the phone. Enter the pairing code on first use. Next time, tap the VRChat icon on your phone.

Open **Video** to set game and stream resolution separately. Restart the game to change its render target. By default the phone downsamples a 150% render to 100% before encoding and sends a 75% render at 75%. Turn off **Limit stream to headset resolution** to adjust the ceiling manually. Select **Quest** to send as much of the original image as the encoder allows and let the headset scale it. Saving changes during a PocketXR or WiVRn session may briefly pause the picture. **Fixed foveated rendering** can reduce peripheral shading in supported Qualcomm GLES games.

If distant text looks soft, keep the game at 150%, choose **Phone**, turn off the automatic stream limit, set the stream ceiling to 120% and save. Compare the target, submitted eye size and stream size while connected. Extra bitrate cannot restore detail lost when resizing. Fixed foveated rendering works without eye tracking.

**Bitrate** starts in manual mode. Enable **Stream → Automatic bitrate** to set a target and a stereo limit, initially 100 and 200 Mbps. For a higher starting point, set the target to 150 Mbps and leave the limit at 200. Save during play to apply. The encoder target can drop below your preference during congestion. Turning automatic bitrate off restores your manual value.

**Using the phone hotspot** can trigger a thermal upload cap on some ColorOS phones. The primary phone user can try **Settings → ColorOS hotspot → Lift thermal speed limits while streaming**. This is off by default. Confirm the warning and grant root access. PocketXR remembers the choice across games and applies it without a restart. Streams through a separate router are unaffected.

PocketXR lifts the cap only when the headset is streaming over the phone hotspot and the system reports a matching thermal limit. Check Settings for the current status. The change affects every hotspot client and may increase heat and battery use. Turning the switch off, disconnecting, losing contact with the game or reaching a critical thermal threshold returns control to the system. If recovery cannot be confirmed, turn the phone hotspot off and on again. Tests used an isolated network. Streaming on a hot phone still needs validation.

**My presets** lets you reuse video settings across games. Adjust the settings, tap **New** and enter a name. Select a preset and tap **Save** at the top to apply it to a game. Use the menu next to a preset to update, rename or delete it. Deleting a preset leaves saved game settings intact.

**To choose a codec**, connect with PocketXR Receiver once and open **Stream → Video codec**. Auto prefers H.265. The list shows compatible formats for this phone and the last headset. AV1 requires hardware support at both ends. PocketXR and WiVRn support live codec and backend changes.

**To choose an encoder backend**, open **Stream → Encoder backend**. Auto uses MediaCodec. To try **V4L2 (beta)**, select it and save. Start with PocketXR Receiver and H.265. H.264 also works. This option requires root access for PocketXR and has been tested with KernelSU on a OnePlus PJZ110 and Quest 3. AV1, ALVR, ALXR and unavailable drivers fall back to MediaCodec. Check the active backend on the same page while connected. Video defaults apply to games that follow them. Custom profiles retain their own settings.

In development builds, V4L2 checks each eye’s GPU fence separately, so the first eye can start encoding while the GPU finishes the second. Each eye normally allows three frames in flight. Sustained slow output lowers that limit to two until the encoder catches up. If either eye is full, the phone skips the next stereo pair. **Video queue limit** controls the separate network send queue.

PocketXR Receiver defaults to smooth selection. It can show two consecutive pairs from a burst on successive refreshes without waiting for more frames. [Timing comparisons (Chinese)](../tools/android/README.md#编码与-quest-显示分段计时) can test the latest pair, a short wait, a different display refresh rate or a higher Qualcomm encoder operating rate independently. Compare distinct source frames per second alongside latency. The timing report separates network transfer and ends at the predicted display time.

**To adjust controller position**, open **Settings → Touch controllers → Grip position** for the current game. If the grips appear too far forward, try +5 mm, save and check the result in the headset. The range is −100 to +100 mm. Zero restores the original position. The adjustment moves both grips together and leaves aim rays and bare hands in place.

**To check gestures**, rest your thumb on the stick or a face button, then lift it. For bare hands, enable hand tracking on Quest and in the receiver, put the controllers down and hold your hands in view. Gestures and hand tracking depend on game support.

**To mirror notifications**, open **Settings → Phone notifications**, grant Android notification access and enable mirroring for the selected game. Only enable this for a game you trust. Its process relays the notifications you allow. Use matching versions on the phone and Quest, then restart the game from PocketXR.

- Under **Manage notification apps**, choose **Blocklist** to exclude selected apps or **Allowlist** to receive only their notifications. The lists are saved separately. An empty allowlist blocks everything. Search by app or package name, then select individual apps or all results. If Android hides an app, enter its full package name.
- Under **Notification appearance**, adjust size (60–120%), background opacity (10–100%) and display time (1–10 seconds). Cards default to 80% size and three seconds. Background opacity defaults to 50% in v0.7.1 and 19% in development builds. Updates keep your saved opacity. Turn off **Show message text** or **Show app icon** to keep that data on the phone. Titles still pass through the game. Tap **Save** to apply changes to new notifications.
- Matching development builds enable **Liquid glass** by default for new settings. **Material** controls blur, refraction, dispersion, corners and tint. **Light** controls reflections and highlights. **Shadows** adjusts inner shading and the cast shadow. Turning glass off or setting opacity to 100% skips the effect and keeps your adjustments. **Reset** restores all appearance defaults, including the icon and message text switches, without changing app lists. Setting blur to zero keeps refraction. Tap the preview to replay the entrance. Cards rise into view, settle with a small bounce and gently follow head turns. Android 13+ can preview the material on a synthetic background. Quest renders the actual game separately for each eye and overlays sharp text and icons. The v0.7.1 receiver uses its legacy blur.

**To update PocketXR**, install the new direct launch build signed with the same key. PocketXR automatically refreshes the bundled adapters for the supported VRChat build with direct launch enabled. It keeps the original backup and defers changes while the game is running. Some phones block the update broadcast. To use the new libraries on the first run, tap **Launch** in PocketXR. Starting from the game icon may use the previous libraries once. PocketXR checks again when the game process exits.

**Before updating the game or removing PocketXR**, close the game, tap **Home → Manage game (…) → Restore** and confirm. If it fails, keep the app and backups. Do not delete files manually.

## Trying other Quest apps in development builds

In builds after v0.4.0, open **Library** and select a locally installed title labeled **Experimental**. Close the app, back up your data, review the detected components under **Home → Enable direct launch** and grant root. Always use **Launch** in PocketXR for these apps so the runtime is visible and the adapters are checked before startup. Restore the original libraries before updating the app or removing PocketXR.

The detector recognizes extracted ARM64 OpenXR and VrApi libraries, including libraries in split APKs. It switches existing VRIntegration and Platform SDK components as needed. For apps without a platform library, PocketXR adds one for the Horizon Java client and removes it on restore. At initialization the adapters supply selected missing Meta Java classes while preserving the app's own classes, APK, signature and saves.

The experimental label indicates eligibility for testing. Startup, audio, sign-in, playback and purchases can still fail. Limitations include ARM32, native libraries loaded directly from inside an APK and apps that need missing Java classes before the adapters initialize. The verified-version filter excludes experimental entries.

Generic account services require an installation verified and registered through the PocketXR owned-game Store workflow and a matching signed-in account. Manual installs and headset imports receive no automatic account access. VRChat keeps its dedicated version checks. After SDK initialization, apps can query their installed version and local CloudStorage2 save directory. PocketXR does not sync saves to the cloud.

Development builds register required base assets during Store installation. Existing installations from an older PocketXR build are reconciled when selected, after the current Store build, version and signer are checked. Games can query the resource list, file status, installed language pack, local CloudStorage and Venture-style device-side room, party and matchmaking states. In-game downloads, deletion, language-pack switching and paid add-ons remain unsupported.

## Importing a Quest game

Open **Library** to find installed games by name or package. Choose **From headset** to copy APKs and standard OBB files over authorized LAN ADB. Enter the headset IPv4 address (port 5555 by default), approve debugging in the headset and keep the page open. To update, refresh the list after updating the headset copy.

**Owned games** opens the experimental Quest Store integration. Sign in to your Meta account, return to the library and tap **Check library and updates**. Review the game version, compatibility and resource list. Downloads run in order in the background. Notifications are optional. Pause or resume in **Quest downloads**. If the process stops, use the original account to resume. Each file requires a fresh ownership and version check. Remove stale tasks when a build changes. Downloading does not start installation.

If the library is marked partial, refresh later to check for missing titles. Reading a signed-in account’s library, checking Store builds and reconciling existing Store installations have been verified in the development build. Roblox, 4XVR and GILLA were downloaded through PocketXR Store according to the user’s device history. Network resume after process death and a fresh system installation still need a separate selected-game test.

Tap **Install** and follow the Android confirmation prompt. PocketXR checks the package, version and signer. Restore direct launch before updating. PocketXR blocks replacing the supported VRChat build with a newer unsupported version. Root adds missing standard OBB files and required base assets from a complete store manifest, leaving existing files intact. Optional content, paid extras and private saves are excluded.

## Troubleshooting

- **Mismatch**: the game or system audio library is unsupported. Do not replace it manually.
- **Platform login required**: sign in with your Meta account under **Settings → Quest account**.
- **Cannot connect**: use the same non-guest Wi-Fi network and enter the phone address manually, port `9757`.
- **Stuttering** can have several causes. Compare game and headset frame rates on Home. Try automatic bitrate for network congestion or a lower stream limit for long encode times. Lower game render scale and restart if the game itself is slow.
- **Coming from a developer build**: the signing keys differ. Restore the game in the old app and back up your settings before uninstalling it.
