#!/data/data/com.termux/files/usr/bin/sh
# Explicit foreground test on the phone. Leaves the installation and library selection intact.
set -eu
cd "$(dirname "$0")/../.."
umask 077
mkdir -p artifacts/direct .cache
exec 9>.cache/runtime-phone.lock
flock -n 9 || exit 75
game=com.vrchat.oculus.quest
if su -c "pidof $game org.pocketxr.scene org.pocketxr:codec" >/dev/null; then
    echo 'Game or test already active' >&2
    exit 75
fi
su -c 'apk=$(pm path com.vrchat.oculus.quest | cut -d: -f2); test -f "${apk%/*}/lib/arm64/.pocketxr-v1"' || {
    echo 'Enable direct launch in PocketXR first' >&2; exit 2; }
uid=$(su -c "cmd package list packages -U $game"|sed -n "s/^package:$game uid:\([0-9]*\)$/\1/p")
case "$uid" in ''|*[!0-9]*) exit 2 ;; esac
out=artifacts/direct/start-$(date -u +%Y%m%dT%H%M%S)
mkdir "$out"
pid=''
cleanup_game() {
    if test -n "$pid" && test "$(su -c "pidof -s $game" || true)" = "$pid"; then
        timeout 6 su -c "am force-stop $game" || true
    fi
}
trap cleanup_game EXIT
trap 'exit 130' INT TERM HUP
if su -c 'pidof org.pocketxr' >/dev/null; then echo warm; else echo cold; fi > "$out/broker.txt"
cat "$out/broker.txt"
start=$(date "+%m-%d %H:%M:%S.000")
timeout 8 su -c "am start -a android.intent.action.MAIN -c android.intent.category.LAUNCHER -n $game/com.unity3d.player.UnityPlayerActivity" |tee "$out/launch.txt"
for step in $(seq 1 26); do
    sleep 0.5
    current=$(su -c "pidof -s $game" || true)
    if test -z "$pid"; then pid=$current; fi
    if test -z "$pid"; then continue; fi
    if test "$pid" != "$current"; then break; fi
    su -c "awk -v uid=$uid '\$8==uid && ((\$2~/:261D$/ && \$4==\"0A\") || \$2~/:26D7$/) {print \$2,\$4,\$8,\$10}' /proc/net/tcp /proc/net/tcp6 /proc/net/udp /proc/net/udp6" > "$out/sockets.txt"
    if grep -q ':261D ' "$out/sockets.txt" && grep -q ':26D7 ' "$out/sockets.txt"; then
        sleep 2
        break
    fi
done
test -n "$pid" || exit 1
su -c "logcat -d -T '$start' --pid=$pid -v threadtime -s PocketXRCompat PocketXRProfile PocketXRRuntime PocketXRUnity PocketXRPreview OpenXR-Loader OpenXR_Loader OpenXRLoader" |grep -v 'Forwarding original' > "$out/stream.txt" || :
tail -24 "$out/stream.txt" > "$out/loader.txt"
cat "$out/loader.txt"
cat "$out/sockets.txt"
test "$(su -c "pidof -s $game" || true)" = "$pid" || exit 1
su -c "cat /proc/$pid/maps" | awk '/lib(pocketxr_openxr|vrapi|pxaud0|OculusXRPlugin|ovrplatformloader|pocketxr_original_oculusxr)\.so$/ {sub(/^.*\//,"",$NF); print $NF}' |sort -u > "$out/libraries.txt"
cat "$out/libraries.txt"
grep -q '^libpocketxr_openxr.so$' "$out/libraries.txt"
grep -q ':261D ' "$out/sockets.txt"
grep -q ':26D7 ' "$out/sockets.txt"
grep -q 'Waiting panel visible' "$out/stream.txt"
echo "PASS $out"
