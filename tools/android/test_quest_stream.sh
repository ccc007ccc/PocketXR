#!/data/data/com.termux/files/usr/bin/sh
# Run in Termux with the Scene instrumentation already installed. Starts the selected receiver on the specified Quest.
set -eu
umask 077
cd "$(dirname "$0")/../.."
receiver=${RECEIVER:-pocketxr}
case "$receiver" in
    pocketxr) package=org.pocketxr.receiver ;;
    wivrn) package=org.meumeu.wivrn.github ;;
    *) echo "Expected RECEIVER=pocketxr or wivrn" >&2; exit 2 ;;
esac
image_check=false
peer=''
trial=quest
if [ "${1:-}" = --phone-sizes ]; then
    shift
    [ "$#" = 1 ] || { echo 'Expected --phone-sizes v4l2|mediacodec' >&2; exit 2; }
    case "$1" in v4l2|mediacodec) ;; *) exit 2 ;; esac
    peer=.cache/build/native-android/pocketxr_transport_probe
    test -x "$peer" || { echo "Build pocketxr_transport_probe first." >&2; exit 2; }
    receiver=pocketxr
    trial=phone-loopback
    set -- local 127.0.0.1 vrapi 150 72 200 25 hevc "$1"
fi
if [ "${1:-}" = --images ]; then image_check=true; shift; fi
if [ "$#" -lt 7 ] || [ "$#" -gt 9 ]; then
    echo "Usage: $0 [--images] adb-serial phone-ipv4 openxr|vrapi scale-percent hz mbps seconds [auto|hevc|avc|av1] [auto|mediacodec|v4l2]" >&2
    exit 2
fi
serial=$1; phone=$2; api=$3; scale=$4; hz=$5; mbps=$6; duration=$7
case "${8:-auto}" in auto) codec=0 ;; hevc) codec=1 ;; avc) codec=2 ;; av1) codec=4 ;; *) exit 2 ;; esac
case "${9:-auto}" in auto) encoder=0 ;; mediacodec) encoder=1 ;; v4l2) encoder=2 ;; *) exit 2 ;; esac
case "${SLOW_SOURCE:-false}" in true|false) ;; *) exit 2 ;; esac
case "${FFR_CHART:-false}" in false) ;; true) [ "$image_check" = true ] || exit 2 ;; *) exit 2 ;; esac
case "${COLOR_CHART:-false}" in false) ;; true) [ "$image_check" = true ] && [ "${FFR_CHART:-false}" = false ] || exit 2 ;; *) exit 2 ;; esac
case "${GAME_FFR:-0}:${LIVE_FFR:-false}" in
    [0-4]:false) ;;
    [0-4]:true) [ "$duration" -ge 15 ] || exit 2 ;;
    *) exit 2 ;;
esac
case "${AUTO_RATE:-false}" in true|start|false) ;; *) exit 2 ;; esac
case "${CHANGE_RATE:-false}" in true|false) ;; *) exit 2 ;; esac
case "${LIVE_SETTINGS:-false}" in true|false) ;; *) exit 2 ;; esac
case "${LIVE_SIZES:-false}" in true|false) ;; *) exit 2 ;; esac
case "${EXPECT_RECOVERY:-false}" in true|false) ;; *) exit 2 ;; esac
case "$phone" in ''|*[!0-9.]*) exit 2 ;; esac
case "$api" in openxr|vrapi) ;; *) exit 2 ;; esac
case "$hz" in 72|80|90|120) ;; *) exit 2 ;; esac
for n in "$scale" "$mbps" "$duration"; do case "$n" in ''|*[!0-9]*) exit 2 ;; esac; done
[ "$scale" -ge 50 ] && [ "$scale" -le 250 ] && [ "$mbps" -ge 10 ] && [ "$mbps" -le 200 ] &&
    [ "$duration" -ge 3 ] && [ "$duration" -le 120 ] || exit 2
mkdir -p .cache artifacts
exec 9>.cache/runtime-phone.lock
flock -n 9 || exit 75
if su -c 'pidof org.pocketxr.scene com.vrchat.oculus.quest org.pocketxr:codec' >/dev/null ||
   su -c 'dumpsys activity services org.pocketxr' | grep -Eq 'ServiceRecord.*(AudioCaptureService|ProbeService|StoreDownloadService)'; then
    echo 'A video producer, Scene, VRChat or a capture service is active.' >&2; exit 75
fi
if [ -n "$peer" ]; then LIVE_SIZES=phone
else [ "$(timeout 5 adb -s "$serial" get-state)" = device ]; fi
output=$(mktemp -d "artifacts/$trial-$api-$scale-$hz-$mbps-$(date -u +%Y%m%dT%H%M%S)-XXXX")
echo "$output"
profile_hash() {
    su -c "run-as org.pocketxr sh -c 'if test -s shared_prefs/stream_profiles.xml; then sha256sum shared_prefs/stream_profiles.xml; else echo empty; fi'"
}
profile_hash > "$output/profile-hashes.txt"
# ColorOS can freeze an idle broker. Keep a visible console and its unsaved
# edits alive. Scene supplies its own in-memory profile and telemetry.
if ! su -c 'dumpsys activity activities' | grep -E '(mResumedActivity:|topResumedActivity=).* org[.]pocketxr/' >/dev/null; then
    timeout 8 su -c 'am force-stop org.pocketxr'
fi
uri=content://org.khronos.openxr.runtime_broker/openxr/1/abi/arm64-v8a/runtimes/active
timeout 10 su -c "content query --uri $uri --projection package_name:so_filename" | grep -q 'package_name=org.pocketxr,'
# ColorOS may reject a second, cold provider lookup by the background
# instrumentation even if it is in the same process as the Khronos broker.
timeout 10 su -c 'content query --uri content://org.pocketxr.platform' >/dev/null
latest() {
    su -c "ls -td /data/user/0/org.pocketxr.scene/files/runs/offscreen-$api-* 2>/dev/null | head -1"
}
previous=$(latest)
args="-e stream $receiver -e slow_source ${SLOW_SOURCE:-false} -e live ${LIVE_SETTINGS:-false} -e sizes ${LIVE_SIZES:-false} -e codec $codec -e encoder $encoder -e change_rate ${CHANGE_RATE:-false} -e expect_recovery ${EXPECT_RECOVERY:-false} -e api $api -e render_scale $scale -e hz $hz -e mbps $mbps -e seconds $duration -e image_check $image_check"
args="$args -e game_ffr ${GAME_FFR:-0} -e live_ffr ${LIVE_FFR:-false} -e focus_chart ${FFR_CHART:-false} -e auto_rate ${AUTO_RATE:-false}"
args="$args -e color_chart ${COLOR_CHART:-false}"
timeout -k 3 "$((duration+70))" su -c "am instrument -w -r $args org.pocketxr.scene.test/org.pocketxr.test.OffscreenRunner" > "$output/checks.txt" 2>&1 &
runner=$!
peer_pid=''
cleanup_quest_trial() {
    status=$?
    if [ -n "$peer_pid" ]; then
        kill "$peer_pid" 2>/dev/null || :
        wait "$peer_pid" 2>/dev/null || :
    fi
    if kill -0 "$runner" 2>/dev/null; then
        su -c 'am force-stop org.pocketxr.scene' || :
        wait "$runner" || :
    fi
    if [ "$status" -ne 0 ]; then
        failed=$(latest || :)
        case "$failed" in ''|"$previous"|*[!a-zA-Z0-9_./-]*) ;;
            *)
                # Include partial journals and encoder summaries, never pairing data.
                mkdir -p "$output/partial"
                timeout 25 su -c "cd '$failed' && tar -cf - *.jsonl *-summary.json samples.json stream-profile.json active-backend.json 2>/dev/null" |
                    tar -xf - -C "$output/partial" || :
                ;;
        esac
        profile_hash >> "$output/profile-hashes.txt" || :
    fi
    return "$status"
}
trap cleanup_quest_trial EXIT
trap 'exit 130' INT TERM HUP
connected=false
while kill -0 "$runner" 2>/dev/null; do
    if [ "$connected" = false ]; then
        folder=$(latest)
        case "$folder" in ''|"$previous"|*[!a-zA-Z0-9_./-]*) sleep 0.3; continue ;; esac
        pin=$(su -c "cat '$folder/stream-info.json' 2>/dev/null" | sed -n 's/.*"pairing_pin":"\([0-9]\{6\}\)".*/\1/p')
        if [ -z "$pin" ]; then sleep 0.3; continue; fi
        if [ -n "$peer" ]; then
            printf '%s\n' "$pin" | timeout 50 "$peer" --scene-sizes > "$output/loopback.txt" &
            peer_pid=$!
        else
            timeout 20 adb -s "$serial" shell am start -W -a android.intent.action.VIEW \
                -n "$package/org.meumeu.wivrn.MainActivity" \
                -d "$receiver://pocketxr:$pin@$phone:9757" -f 0x20000000 >/dev/null 2>&1
        fi
        unset pin
        connected=true
    fi
    sleep 2
    if kill -0 "$runner" 2>/dev/null; then
        timeout 4 su -c 'am broadcast --user 0 --receiver-registered-only -a org.pocketxr.test.ACTIVE -p org.pocketxr.scene' >/dev/null || :
    fi
done
wait "$runner" || { cat "$output/checks.txt"; exit 1; }
if [ -n "$peer_pid" ]; then wait "$peer_pid"; peer_pid=''; fi
cat "$output/checks.txt"
grep -qx 'INSTRUMENTATION_CODE: -1' "$output/checks.txt"
su -c "run-as org.pocketxr.scene tar -cf - -C cache/offscreen-ui/$api ." | tar -xf - -C "$output"
trap - EXIT INT TERM HUP
profile_hash >> "$output/profile-hashes.txt"
[ "$(head -1 "$output/profile-hashes.txt")" = "$(tail -1 "$output/profile-hashes.txt")" ]
cat "$output/run-summary.json" "$output/compositor-summary.json" "$output/transport-summary.json"
