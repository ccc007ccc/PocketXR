#!/data/data/com.termux/files/usr/bin/sh
# Bounded phone-only test. This script never starts an activity on the Quest.
set -eu
cd "$(dirname "$0")/../.."
pocketxr_seconds=${1:-6}
pocketxr_array=${2:-true}
pocketxr_offline=${3:-true}
pocketxr_connection=${4:-90}
pocketxr_api=${5:-openxr}
pocketxr_repeat=${6:-false}
case "$pocketxr_seconds" in ''|*[!0-9]*) exit 2 ;; esac
[ "$pocketxr_seconds" -ge 1 ] && [ "$pocketxr_seconds" -le 600 ] || exit 2
case "$pocketxr_array" in true|false) ;; *) exit 2 ;; esac
case "$pocketxr_offline" in true|false) ;; *) exit 2 ;; esac
case "$pocketxr_repeat" in true|false) ;; *) exit 2 ;; esac
case "$pocketxr_api" in openxr) pocketxr_vrapi=false ;; vrapi) pocketxr_vrapi=true; [ "$pocketxr_array" = false ] || exit 2 ;; *) exit 2 ;; esac
case "$pocketxr_connection" in ''|*[!0-9]*) exit 2 ;; esac
[ "$pocketxr_connection" -ge 1 ] && [ "$pocketxr_connection" -le 90 ] || exit 2
mkdir -p .cache
exec 9>.cache/runtime-phone.lock
if ! flock -n 9; then
    printf 'Another phone runtime test is active.\n' >&2
    exit 75
fi
pocketxr_run="runtime-$(date -u +%Y%m%dT%H%M%S)-array-$pocketxr_array"
[ "$pocketxr_api" = openxr ] || pocketxr_run="vrapi-$(date -u +%Y%m%dT%H%M%S)-array-$pocketxr_array"
[ "$pocketxr_offline" = true ] || pocketxr_run="$pocketxr_run-remote"
[ "$pocketxr_repeat" = false ] || pocketxr_run="$pocketxr_run-reentry"
pocketxr_output="artifacts/$pocketxr_run"
pocketxr_source="/data/user/0/org.pocketxr.scene/files/runs/$pocketxr_run"
mkdir -p "$pocketxr_output"
pocketxr_log_file="$(pwd)/$pocketxr_output/android-logcat.txt"
pocketxr_log_pidfile="$(pwd)/$pocketxr_output/logger.pid"
pocketxr_previous=$(su -c '/system/bin/dumpsys activity activities' | sed -n 's/.*\(mResumedActivity:\|topResumedActivity=\).* \([^ ]*\/[^ ]*\) .*/\2/p' | head -n 1)
case "$pocketxr_previous" in *[!a-zA-Z0-9_./]*) pocketxr_previous='' ;; esac
pocketxr_log_pid=''
cleanup() {
    pocketxr_ours=$(su -c '/system/bin/dumpsys activity activities' | sed -n '/\(mResumedActivity:\|topResumedActivity=\).*org.pocketxr.scene/p')
    su -c '/system/bin/am force-stop org.pocketxr.scene' >/dev/null 2>&1 || true
    if [ -n "$pocketxr_ours" ]; then
        if [ -n "$pocketxr_previous" ]; then
            su -c "/system/bin/am start -n $pocketxr_previous" >/dev/null 2>&1 || true
        else
            su -c '/system/bin/am start -n com.termux/com.termux.app.TermuxActivity' >/dev/null 2>&1 || true
        fi
    fi
    if [ -f "$pocketxr_log_pidfile" ]; then
        pocketxr_root_log_pid=$(cat "$pocketxr_log_pidfile")
        case "$pocketxr_root_log_pid" in
            ''|*[!0-9]*) ;;
            *) su -c "if [ \"\$(/system/bin/readlink /proc/$pocketxr_root_log_pid/fd/1)\" = '$pocketxr_log_file' ]; then /system/bin/kill $pocketxr_root_log_pid; fi" 2>/dev/null || true ;;
        esac
    fi
    if [ -n "$pocketxr_log_pid" ]; then kill "$pocketxr_log_pid" 2>/dev/null || true; wait "$pocketxr_log_pid" 2>/dev/null || true; fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
su -c "printf '%s\n' \"\$\$\" > '$pocketxr_log_pidfile'; exec /system/bin/logcat -v threadtime -T 1" > "$pocketxr_log_file" 2>&1 9>&- &
pocketxr_log_pid=$!
su -c '/system/bin/am start -W -n org.pocketxr/.MainActivity' > "$pocketxr_output/runtime-start.txt" 2>&1
su -c "/system/bin/am force-stop org.pocketxr.scene; /system/bin/am start -W -n org.pocketxr.scene/.SceneActivity --es run $pocketxr_run --ez capture true --ei seconds $pocketxr_seconds --ez offline $pocketxr_offline --ez array $pocketxr_array --ei connection_seconds $pocketxr_connection --ez vrapi $pocketxr_vrapi --ez repeat $pocketxr_repeat" > "$pocketxr_output/start.txt" 2>&1
pocketxr_scene_pid=$(su -c '/system/bin/pidof org.pocketxr.scene' || true)
pocketxr_attempts=0
pocketxr_grace=35
[ "$pocketxr_offline" = true ] || pocketxr_grace=$((pocketxr_connection + 35))
pocketxr_duration=$pocketxr_seconds
[ "$pocketxr_repeat" = false ] || pocketxr_duration=$((pocketxr_seconds * 2))
while [ "$pocketxr_attempts" -lt "$(( (pocketxr_duration + pocketxr_grace) * 2 ))" ]; do
    if su -c "test -f $pocketxr_source/run-summary.json"; then
        su -c "/system/bin/tar -cf - -C $pocketxr_source ." | tar -xf - -C "$pocketxr_output"
        cat "$pocketxr_output/run-summary.json"
        printf 'Runtime test output: %s\n' "$pocketxr_output"
        case "$(cat "$pocketxr_output/run-summary.json")" in *'"success":true'*) exit 0 ;; *) exit 1 ;; esac
    fi
    case "$pocketxr_scene_pid" in
        ''|*[!0-9]*) pocketxr_gone=true ;;
        *) if su -c "kill -0 $pocketxr_scene_pid" 2>/dev/null; then pocketxr_gone=false; else pocketxr_gone=true; fi ;;
    esac
    if [ "$pocketxr_gone" = true ]; then
        su -c '/system/bin/dumpsys activity exit-info org.pocketxr.scene' > "$pocketxr_output/exit-info.txt" 2>&1 || true
        if su -c "test -d $pocketxr_source"; then
            su -c "/system/bin/tar -cf - -C $pocketxr_source ." | tar -xf - -C "$pocketxr_output"
        fi
        printf 'Runtime process exited before completion; output: %s\n' "$pocketxr_output" >&2
        exit 1
    fi
    sleep 0.5
    pocketxr_attempts=$((pocketxr_attempts+1))
done
su -c '/system/bin/dumpsys activity exit-info org.pocketxr.scene' > "$pocketxr_output/exit-info.txt" 2>&1 || true
printf 'Runtime test exceeded its deadline; output: %s\n' "$pocketxr_output" >&2
exit 124
