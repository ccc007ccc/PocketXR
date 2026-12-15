#!/data/data/com.termux/files/usr/bin/sh
# Only the phone game is launched. The Quest foreground is untouched.
set -eu
cd "$(dirname "$0")/../.."
umask 077
mkdir -p .cache
exec 9>.cache/runtime-phone.lock
flock -n 9 || exit 75
pocketxr_output="private/quest/vrchat/live-$(date -u +%Y%m%dT%H%M%S)"
mkdir -p "$pocketxr_output"
pocketxr_absolute="$PWD/$pocketxr_output"
pocketxr_uid=$(su -c '/system/bin/cmd package list packages -U com.vrchat.oculus.quest' | sed -n 's/.*uid:\([0-9][0-9]*\).*/\1/p')
case "$pocketxr_uid" in ''|*[!0-9]*) exit 2 ;; esac
pocketxr_launched=0
pocketxr_logger=''
cleanup() {
    if [ -f "$pocketxr_output/log-pid.txt" ]; then
        pocketxr_logger=$(cat "$pocketxr_output/log-pid.txt")
        case "$pocketxr_logger" in ''|*[!0-9]*) ;; *) su -c "/system/bin/kill $pocketxr_logger" >/dev/null 2>&1 || true ;; esac
    fi
    if [ "$pocketxr_launched" = 1 ]; then
        su -c '/system/bin/am force-stop com.vrchat.oculus.quest' >/dev/null 2>&1 || true
        su -c '/system/bin/am start -n com.termux/com.termux.app.TermuxActivity' >/dev/null 2>&1 || true
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
su -c "/system/bin/sh '$PWD/tools/android/game-live-logger.sh' '$pocketxr_absolute' '$pocketxr_uid'" > "$pocketxr_output/live-logcat.txt" 2>&1 9>&- &
pocketxr_launched=1
su -c '/system/bin/am start -W -n com.vrchat.oculus.quest/com.unity3d.player.UnityPlayerActivity' > "$pocketxr_output/start.txt" 2>&1
sleep 8
su -c '/system/bin/dumpsys activity exit-info com.vrchat.oculus.quest' > "$pocketxr_output/exit-info.txt"
su -c '/system/bin/pidof com.vrchat.oculus.quest' > "$pocketxr_output/pid.txt" || true
printf 'Phone-only trace: %s\n' "$pocketxr_output"
