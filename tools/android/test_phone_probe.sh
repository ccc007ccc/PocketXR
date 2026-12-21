#!/data/data/com.termux/files/usr/bin/sh
# Bounded APK probe; invokes Android tools through the phone's su.
set -eu
pocketxr_mode=${1:-background}
case "$pocketxr_mode" in foreground|background) ;; *) exit 2 ;; esac
if su -c 'pidof com.vrchat.oculus.quest org.pocketxr.scene' >/dev/null ||
   su -c 'dumpsys activity services org.pocketxr' | grep -Eq 'ServiceRecord.*(AudioCaptureService|ProbeService)'; then
    echo 'Game or capture already active' >&2
    exit 75
fi
pocketxr_name="apk-${pocketxr_mode}-$(date -u +%Y%m%dT%H%M%S)"
pocketxr_output="artifacts/$pocketxr_name"
pocketxr_source="/data/user/0/org.pocketxr/files/runs/$pocketxr_name"
mkdir -p "$pocketxr_output"
pocketxr_foreground=0
pocketxr_finished=0
cleanup() {
    if [ "$pocketxr_finished" = 0 ]; then
        su -c '/system/bin/am force-stop org.pocketxr' >/dev/null 2>&1 || true
    fi
    if [ "$pocketxr_foreground" = 1 ]; then
        su -c '/system/bin/am start -n com.termux/com.termux.app.TermuxActivity' >/dev/null 2>&1 || true
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
if [ "$pocketxr_mode" = foreground ]; then
    pocketxr_foreground=1
    su -c '/system/bin/am start -W -n org.pocketxr/.MainActivity' > "$pocketxr_output/activity-start.txt" 2>&1
fi
su -c "/system/bin/am start-foreground-service -n org.pocketxr/.ProbeService --es run $pocketxr_name --ez capture true --es mime video/hevc --ei width 1280 --ei height 1280 --ei fps 72 --ei seconds 6 --ei streams 2" > "$pocketxr_output/service-start.txt" 2>&1
pocketxr_poll=0
while [ "$pocketxr_poll" -lt 40 ]; do
    if su -c "test -f $pocketxr_source/exit-code.txt"; then
        su -c "/system/bin/tar -cf - -C $pocketxr_source ." | tar -xf - -C "$pocketxr_output"
        pocketxr_finished=1
        pocketxr_status=$(cat "$pocketxr_output/exit-code.txt")
        printf 'APK probe exit=%s; output=%s\n' "$pocketxr_status" "$pocketxr_output"
        exit "$pocketxr_status"
    fi
    # ColorOS can freeze even the foreground diagnostic service after six
    # seconds. Query the running service itself while waiting for its result.
    if [ "$pocketxr_mode" = background ] && [ $((pocketxr_poll % 2)) = 1 ]; then
        timeout 2 su -c 'dumpsys activity service org.pocketxr/.ProbeService' >/dev/null 2>&1 || :
    fi
    sleep 0.5
    pocketxr_poll=$((pocketxr_poll + 1))
done
printf 'APK probe exceeded its deadline\n' >&2
exit 124
