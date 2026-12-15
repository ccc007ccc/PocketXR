#!/data/data/com.termux/files/usr/bin/sh
# A bounded phone diagnostic using the installed game's extracted native library.
# The original APK and game data are retained; the library is restored on exit.
set -eu
cd "$(dirname "$0")/../.."
pocketxr_seconds=${1:-20}
pocketxr_offline=${2:-true}
pocketxr_traces=${3:-false}
pocketxr_unity=${4:-false}
pocketxr_platform=${5:-false}
pocketxr_profile=${6:-false}
pocketxr_input_test=${7:-false}
pocketxr_direct_audio=${8:-false}
case "$pocketxr_seconds" in ''|*[!0-9]*) exit 2 ;; esac
[ "$pocketxr_seconds" -ge 1 ] && [ "$pocketxr_seconds" -le 1800 ] || exit 2
case "$pocketxr_offline" in true|false) ;; *) exit 2 ;; esac
case "$pocketxr_traces" in true|false) ;; *) exit 2 ;; esac
case "$pocketxr_unity" in true|false) ;; *) exit 2 ;; esac
case "$pocketxr_platform" in true|false) ;; *) exit 2 ;; esac
case "$pocketxr_profile" in true|false) ;; *) exit 2 ;; esac
case "$pocketxr_input_test" in true|false) ;; *) exit 2 ;; esac
case "$pocketxr_direct_audio" in true|false) ;; *) exit 2 ;; esac
if [ "$pocketxr_input_test" = true ] && [ "$pocketxr_offline" != true ]; then exit 2; fi
mkdir -p .cache
exec 9>.cache/runtime-phone.lock
flock -n 9 || exit 75
pocketxr_run="native-$(date -u +%Y%m%dT%H%M%S)"
pocketxr_output="private/quest/vrchat/$pocketxr_run"
mkdir -p "$pocketxr_output"
pocketxr_absolute="$PWD/$pocketxr_output"
pocketxr_replacement="$PWD/.cache/build/compat-android/libvrapi.so"
pocketxr_source="/data/user/0/com.vrchat.oculus.quest/files/pocketxr-runs/$pocketxr_run"
pocketxr_replaced=0
pocketxr_launched=0
pocketxr_logger=''
pocketxr_metrics_logger=''
pocketxr_target=''
pocketxr_unity_replaced=0
pocketxr_alias_created=0
pocketxr_platform_replaced=0
pocketxr_audio_alias_created=0
pocketxr_audio_unity_replaced=0
pocketxr_previous=$(su -c '/system/bin/dumpsys activity activities' | sed -n 's/.*\(mResumedActivity:\|topResumedActivity=\).* \([^ ]*\/[^ ]*\) .*/\2/p' | head -n 1)
case "$pocketxr_previous" in *[!a-zA-Z0-9_./]*) pocketxr_previous='' ;; esac
cleanup() {
    pocketxr_exit=$?
    if [ "$pocketxr_launched" = 1 ]; then
        pocketxr_ours=$(su -c '/system/bin/dumpsys activity activities' | sed -n '/\(mResumedActivity:\|topResumedActivity=\).*com.vrchat.oculus.quest/p')
        if [ -n "$pocketxr_ours" ] && [ -n "$pocketxr_previous" ]; then
            su -c "/system/bin/am start -n $pocketxr_previous" >/dev/null 2>&1 || true
            sleep 1
        fi
        su -c '/system/bin/am force-stop com.vrchat.oculus.quest' >/dev/null 2>&1 || true
        if su -c "test -d '$pocketxr_source'"; then
            mkdir -p "$pocketxr_output/runtime"
            su -c "/system/bin/tar -cf - -C '$pocketxr_source' ." | tar -xf - -C "$pocketxr_output/runtime" || true
        fi
    fi
    if [ "$pocketxr_replaced" = 1 ]; then
        pocketxr_current_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_target'" 2>/dev/null || true)
        if [ "$pocketxr_current_inode" = "$pocketxr_inode" ]; then
            su -c "/system/bin/cat '$pocketxr_absolute/libvrapi-original.so' > '$pocketxr_target'" || true
        fi
        pocketxr_restored=$(su -c "/system/bin/sha256sum '$pocketxr_target'" | awk '{print $1}')
        printf '%s\n' "$pocketxr_restored" > "$pocketxr_output/restored-sha256.txt"
        if [ "$pocketxr_restored" != "$pocketxr_original_hash" ]; then
            printf 'Native library restore failed; backup: %s/libvrapi-original.so\n' "$pocketxr_output" >&2
            pocketxr_exit=1
        fi
    fi
    if [ "$pocketxr_unity_replaced" = 1 ]; then
        pocketxr_current_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_unity_target'" 2>/dev/null || true)
        if [ "$pocketxr_current_inode" = "$pocketxr_unity_inode" ]; then
            su -c "/system/bin/cat '$pocketxr_absolute/libOculusXRPlugin-original.so' > '$pocketxr_unity_target'" || true
        fi
        pocketxr_restored=$(su -c "/system/bin/sha256sum '$pocketxr_unity_target'" | awk '{print $1}')
        printf '%s\n' "$pocketxr_restored" > "$pocketxr_output/unity-restored-sha256.txt"
        if [ "$pocketxr_restored" != "$pocketxr_unity_original_hash" ]; then
            printf 'Unity XR library restore failed; backup: %s/libOculusXRPlugin-original.so\n' "$pocketxr_output" >&2
            pocketxr_exit=1
        fi
    fi
    if [ "$pocketxr_platform_replaced" = 1 ]; then
        pocketxr_current_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_platform_target'" 2>/dev/null || true)
        if [ "$pocketxr_current_inode" = "$pocketxr_platform_inode" ]; then
            su -c "/system/bin/cat '$pocketxr_absolute/libovrplatformloader-original.so' > '$pocketxr_platform_target'" || true
        fi
        pocketxr_restored=$(su -c "/system/bin/sha256sum '$pocketxr_platform_target'" | awk '{print $1}')
        printf '%s\n' "$pocketxr_restored" > "$pocketxr_output/platform-restored-sha256.txt"
        if [ "$pocketxr_restored" != "$pocketxr_platform_original_hash" ]; then
            printf 'Platform library restore failed; backup: %s/libovrplatformloader-original.so\n' "$pocketxr_output" >&2
            pocketxr_exit=1
        fi
    fi
    if [ "$pocketxr_alias_created" = 1 ]; then
        pocketxr_current_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_unity_alias'" 2>/dev/null || true)
        if [ "$pocketxr_current_inode" = "$pocketxr_alias_inode" ]; then
            su -c "/system/bin/rm '$pocketxr_unity_alias'" || true
        fi
    fi
    if [ "$pocketxr_audio_unity_replaced" = 1 ]; then
        pocketxr_current_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_audio_unity_target'" 2>/dev/null || true)
        if [ "$pocketxr_current_inode" = "$pocketxr_audio_unity_inode" ]; then
            su -c "/system/bin/cat '$pocketxr_absolute/libunity-original.so' > '$pocketxr_audio_unity_target'" || true
        fi
        pocketxr_restored=$(su -c "/system/bin/sha256sum '$pocketxr_audio_unity_target'" | awk '{print $1}')
        printf '%s\n' "$pocketxr_restored" > "$pocketxr_output/unity-engine-restored-sha256.txt"
        if [ "$pocketxr_restored" != "$pocketxr_audio_unity_original_hash" ]; then pocketxr_exit=1; fi
    fi
    if [ "$pocketxr_audio_alias_created" = 1 ]; then
        pocketxr_audio_removed=false
        pocketxr_current_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_audio_alias'" 2>/dev/null || true)
        if [ "$pocketxr_current_inode" = "$pocketxr_audio_alias_inode" ]; then
            su -c "/system/bin/rm '$pocketxr_audio_alias'" || pocketxr_exit=1
        else
            pocketxr_exit=1
        fi
        if su -c "test -e '$pocketxr_audio_alias'"; then pocketxr_exit=1; else pocketxr_audio_removed=true; fi
        pocketxr_audio_final_system=$(su -c '/system/bin/sha256sum /system/lib64/libaaudio.so' | awk '{print $1}')
        if [ "$pocketxr_audio_final_system" != "$pocketxr_audio_system" ]; then pocketxr_exit=1; fi
        printf '{"temporary_audio_library_removed":%s,"system_library_sha256":"%s"}\n' \
            "$pocketxr_audio_removed" "$pocketxr_audio_final_system" > "$pocketxr_output/audio-cleanup.json"
    fi
    if [ -f "$pocketxr_output/logger.pid" ]; then
        pocketxr_root_logger=$(cat "$pocketxr_output/logger.pid")
        case "$pocketxr_root_logger" in
            ''|*[!0-9]*) ;;
            *) su -c "if [ \"\$(/system/bin/readlink /proc/$pocketxr_root_logger/fd/1)\" = '$pocketxr_absolute/android-logcat.txt' ]; then /system/bin/kill $pocketxr_root_logger; fi" 2>/dev/null || true ;;
        esac
    fi
    if [ -n "$pocketxr_logger" ]; then kill "$pocketxr_logger" 2>/dev/null || true; wait "$pocketxr_logger" 2>/dev/null || true; fi
    if [ -f "$pocketxr_output/metrics.pid" ]; then
        pocketxr_metrics_pid=$(cat "$pocketxr_output/metrics.pid")
        case "$pocketxr_metrics_pid" in
            ''|*[!0-9]*) ;;
            *) su -c "if [ \"\$(/system/bin/readlink /proc/$pocketxr_metrics_pid/fd/1)\" = '$pocketxr_absolute/phone-metrics.jsonl' ]; then /system/bin/kill -TERM $pocketxr_metrics_pid; fi" 2>/dev/null || true ;;
        esac
    fi
    if [ -n "$pocketxr_metrics_logger" ]; then kill "$pocketxr_metrics_logger" 2>/dev/null || true; wait "$pocketxr_metrics_logger" 2>/dev/null || true; fi
    printf '%s\n' "$pocketxr_exit" > "$pocketxr_output/exit-code.txt"
    trap - EXIT
    exit "$pocketxr_exit"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
[ -f "$pocketxr_replacement" ] || exit 2
su -c '/system/bin/dumpsys package com.vrchat.oculus.quest' > "$pocketxr_output/package.txt"
pocketxr_code=$(sed -n 's/^[[:space:]]*codePath=\(.*\)/\1/p' "$pocketxr_output/package.txt" | head -n 1)
case "$pocketxr_code" in /data/app/*) ;; *) exit 2 ;; esac
case "$pocketxr_code" in *[!a-zA-Z0-9_./=+~-]*) exit 2 ;; esac
if su -c "test -f '$pocketxr_code/lib/arm64/.pocketxr-v1'"; then
    echo 'Direct launch enabled. Restore in PocketXR before running the temporary diagnostic.' >&2
    exit 75
fi
pocketxr_target="$pocketxr_code/lib/arm64/libvrapi.so"
if [ "$pocketxr_direct_audio" = true ]; then
    pocketxr_audio_alias="$pocketxr_code/lib/arm64/libpxaud0.so"
    pocketxr_audio_replacement="$PWD/.cache/build/native-android/libpxaud0.so"
    pocketxr_audio_unity_target="$pocketxr_code/lib/arm64/libunity.so"
    pocketxr_audio_unity_replacement="$PWD/.cache/stage/audio-proxy/libunity-audio.so"
    [ -f "$pocketxr_audio_replacement" ] || exit 2
    [ -f "$pocketxr_audio_unity_replacement" ] || exit 2
    su -c "test ! -e '$pocketxr_audio_alias'" || exit 2
    pocketxr_audio_expected=$(sed -n 's/.*"system_library_sha256": "\([0-9a-f]*\)".*/\1/p' .cache/stage/audio-proxy/metadata.json)
    pocketxr_audio_system=$(su -c '/system/bin/sha256sum /system/lib64/libaaudio.so' | awk '{print $1}')
    [ "$pocketxr_audio_expected" = "$pocketxr_audio_system" ] || exit 2
    pocketxr_audio_unity_expected=$(sed -n 's/.*"original_unity_sha256": "\([0-9a-f]*\)".*/\1/p' .cache/stage/audio-proxy/metadata.json)
    pocketxr_audio_unity_original_hash=$(su -c "/system/bin/sha256sum '$pocketxr_audio_unity_target'" | awk '{print $1}')
    [ "$pocketxr_audio_unity_expected" = "$pocketxr_audio_unity_original_hash" ] || exit 2
fi
su -c "test -f '$pocketxr_target'" || exit 2
if [ "$pocketxr_unity" = true ]; then
    pocketxr_unity_target="$pocketxr_code/lib/arm64/libOculusXRPlugin.so"
    pocketxr_unity_alias="$pocketxr_code/lib/arm64/libpocketxr_original_oculusxr.so"
    pocketxr_unity_replacement="$PWD/.cache/build/compat-android/libOculusXRPlugin.so"
    [ -f "$pocketxr_unity_replacement" ] || exit 2
    su -c "test -f '$pocketxr_unity_target' && test ! -e '$pocketxr_unity_alias'" || exit 2
    pocketxr_unity_expected=$(sed -n 's/.*"original_library_sha256": "\([0-9a-f]*\)".*/\1/p' .cache/stage/unity-proxy/metadata.json)
    pocketxr_unity_original_hash=$(su -c "/system/bin/sha256sum '$pocketxr_unity_target'" | awk '{print $1}')
    [ "$pocketxr_unity_expected" = "$pocketxr_unity_original_hash" ] || exit 2
fi
if [ "$pocketxr_platform" = true ]; then
    pocketxr_platform_target="$pocketxr_code/lib/arm64/libovrplatformloader.so"
    pocketxr_platform_replacement="$PWD/.cache/build/compat-android/libovrplatformloader.so"
    [ -f "$pocketxr_platform_replacement" ] || exit 2
    su -c "test -f '$pocketxr_platform_target'" || exit 2
    pocketxr_platform_expected=$(sed -n 's/.*"original_library_sha256": "\([0-9a-f]*\)".*/\1/p' .cache/stage/platform-src/metadata.json)
    pocketxr_platform_original_hash=$(su -c "/system/bin/sha256sum '$pocketxr_platform_target'" | awk '{print $1}')
    [ "$pocketxr_platform_expected" = "$pocketxr_platform_original_hash" ] || exit 2
fi
pocketxr_uid=$(su -c '/system/bin/cmd package list packages -U com.vrchat.oculus.quest' | sed -n 's/.*uid:\([0-9][0-9]*\).*/\1/p')
case "$pocketxr_uid" in ''|*[!0-9]*) exit 2 ;; esac
pocketxr_service_uid=$(su -c '/system/bin/cmd package list packages -U org.pocketxr' | sed -n 's/^package:org.pocketxr uid:\([0-9][0-9]*\).*/\1/p')
pocketxr_log_uids=$pocketxr_uid
case "$pocketxr_service_uid" in ''|*[!0-9]*) ;; *) pocketxr_log_uids="$pocketxr_uid,$pocketxr_service_uid" ;; esac
su -c '/system/bin/am force-stop com.vrchat.oculus.quest'
if [ "$pocketxr_direct_audio" = true ]; then
    su -c "/system/bin/cp -p '$pocketxr_audio_replacement' '$pocketxr_audio_alias'"
    pocketxr_audio_alias_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_audio_alias'")
    pocketxr_audio_alias_created=1
    su -c "/system/bin/chcon u:object_r:apk_data_file:s0 '$pocketxr_audio_alias'"
    sha256sum "$pocketxr_audio_replacement" | awk '{print $1}' > "$pocketxr_output/audio-replacement-sha256.txt"
    pocketxr_audio_actual=$(su -c "/system/bin/sha256sum '$pocketxr_audio_alias'" | awk '{print $1}')
    [ "$pocketxr_audio_actual" = "$(cat "$pocketxr_output/audio-replacement-sha256.txt")" ] || exit 2
    printf '%s\n' "$pocketxr_audio_system" > "$pocketxr_output/audio-system-sha256.txt"
    su -c "/system/bin/cat '$pocketxr_audio_unity_target'" > "$pocketxr_output/libunity-original.so"
    printf '%s\n' "$pocketxr_audio_unity_original_hash" > "$pocketxr_output/unity-engine-original-sha256.txt"
    sha256sum "$pocketxr_audio_unity_replacement" | awk '{print $1}' > "$pocketxr_output/unity-engine-replacement-sha256.txt"
    pocketxr_audio_unity_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_audio_unity_target'")
    pocketxr_audio_unity_replaced=1
    su -c "/system/bin/cat '$pocketxr_audio_unity_replacement' > '$pocketxr_audio_unity_target'"
    pocketxr_audio_actual=$(su -c "/system/bin/sha256sum '$pocketxr_audio_unity_target'" | awk '{print $1}')
    [ "$pocketxr_audio_actual" = "$(cat "$pocketxr_output/unity-engine-replacement-sha256.txt")" ] || exit 2
fi
if [ "$pocketxr_platform" = true ]; then
    su -c "/system/bin/cat '$pocketxr_platform_target'" > "$pocketxr_output/libovrplatformloader-original.so"
    printf '%s\n' "$pocketxr_platform_original_hash" > "$pocketxr_output/platform-original-sha256.txt"
    sha256sum "$pocketxr_platform_replacement" | awk '{print $1}' > "$pocketxr_output/platform-replacement-sha256.txt"
    pocketxr_platform_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_platform_target'")
    pocketxr_platform_replaced=1
    su -c "/system/bin/cat '$pocketxr_platform_replacement' > '$pocketxr_platform_target'"
    pocketxr_actual=$(su -c "/system/bin/sha256sum '$pocketxr_platform_target'" | awk '{print $1}')
    [ "$pocketxr_actual" = "$(cat "$pocketxr_output/platform-replacement-sha256.txt")" ] || exit 2
fi
if [ "$pocketxr_unity" = true ]; then
    su -c "/system/bin/cat '$pocketxr_unity_target'" > "$pocketxr_output/libOculusXRPlugin-original.so"
    printf '%s\n' "$pocketxr_unity_original_hash" > "$pocketxr_output/unity-original-sha256.txt"
    sha256sum "$pocketxr_unity_replacement" | awk '{print $1}' > "$pocketxr_output/unity-replacement-sha256.txt"
    pocketxr_unity_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_unity_target'")
    su -c "/system/bin/cp -p '$pocketxr_unity_target' '$pocketxr_unity_alias'; /system/bin/chcon u:object_r:apk_data_file:s0 '$pocketxr_unity_alias'"
    pocketxr_alias_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_unity_alias'")
    pocketxr_alias_created=1
    pocketxr_unity_replaced=1
    su -c "/system/bin/cat '$pocketxr_unity_replacement' > '$pocketxr_unity_target'"
fi
su -c "/system/bin/cat '$pocketxr_target'" > "$pocketxr_output/libvrapi-original.so"
pocketxr_original_hash=$(sha256sum "$pocketxr_output/libvrapi-original.so" | awk '{print $1}')
pocketxr_replacement_hash=$(sha256sum "$pocketxr_replacement" | awk '{print $1}')
pocketxr_inode=$(su -c "/system/bin/stat -c '%d:%i' '$pocketxr_target'")
printf '%s\n' "$pocketxr_original_hash" > "$pocketxr_output/original-sha256.txt"
printf '%s\n' "$pocketxr_replacement_hash" > "$pocketxr_output/replacement-sha256.txt"
printf '%s\n' "$pocketxr_target" > "$pocketxr_output/native-library-path.txt"
pocketxr_replaced=1
su -c "/system/bin/cat '$pocketxr_replacement' > '$pocketxr_target'"
pocketxr_actual=$(su -c "/system/bin/sha256sum '$pocketxr_target'" | awk '{print $1}')
[ "$pocketxr_actual" = "$pocketxr_replacement_hash" ] || exit 2
su -c "printf '%s\n' \"\$\$\" > '$pocketxr_absolute/logger.pid'; exec /system/bin/logcat --uid=$pocketxr_log_uids -v threadtime -T 1" > "$pocketxr_output/android-logcat.txt" 2>&1 9>&- &
pocketxr_logger=$!
if [ -x .cache/build/native-android/pocketxr_phone_metrics ]; then
    su -c "printf '%s\n' \"\$\$\" > '$pocketxr_absolute/metrics.pid'; exec '$PWD/.cache/build/native-android/pocketxr_phone_metrics' '$pocketxr_seconds'" > "$pocketxr_output/phone-metrics.jsonl" 2> "$pocketxr_output/metrics-errors.txt" 9>&- &
    pocketxr_metrics_logger=$!
fi
pocketxr_launched=1
su -c '/system/bin/am start -W -n org.pocketxr/.MainActivity' > "$pocketxr_output/runtime-start.txt" 2>&1
su -c "/system/bin/am start -n com.vrchat.oculus.quest/com.unity3d.player.UnityPlayerActivity --ez pocketxr_diagnostics true --ez pocketxr_offline_test $pocketxr_offline --ez pocketxr_profile $pocketxr_profile --ez pocketxr_input_test $pocketxr_input_test --ez pocketxr_audio_test $pocketxr_direct_audio --es pocketxr_run $pocketxr_run" > "$pocketxr_output/start.txt" 2>&1
pocketxr_pid=''
pocketxr_attempt=0
while [ "$pocketxr_attempt" -lt 30 ]; do
    pocketxr_pid=$(su -c '/system/bin/pidof -s com.vrchat.oculus.quest' || true)
    [ -z "$pocketxr_pid" ] || break
    sleep 0.1
    pocketxr_attempt=$((pocketxr_attempt+1))
done
case "$pocketxr_pid" in ''|*[!0-9]*) pocketxr_pid=0 ;; esac
printf '%s\n' "$pocketxr_pid" > "$pocketxr_output/pid.txt"
pocketxr_elapsed=0
pocketxr_alive=false
pocketxr_pin_reported=0
while [ "$pocketxr_pid" -gt 0 ] && [ "$pocketxr_elapsed" -lt "$pocketxr_seconds" ] && [ ! -f "$pocketxr_output/stop-observation" ]; do
    if ! su -c "/system/bin/kill -0 $pocketxr_pid" 2>/dev/null; then break; fi
    if [ "$pocketxr_elapsed" = 0 ]; then su -c "/system/bin/cat /proc/$pocketxr_pid/maps" > "$pocketxr_output/initial-maps.txt" || true; fi
    if [ "$pocketxr_offline" = false ] && [ "$pocketxr_pin_reported" = 0 ]; then
        if su -c "test -f '$pocketxr_source/stream-info.json'"; then
            su -c "/system/bin/cat '$pocketxr_source/stream-info.json'" > "$pocketxr_output/stream-info.json"
            printf 'WiVRn listener is ready: '
            cat "$pocketxr_output/stream-info.json"
            pocketxr_pin_reported=1
        fi
    fi
    if [ "$pocketxr_elapsed" -gt 0 ] && [ "$((pocketxr_elapsed % 30))" -eq 0 ]; then
        printf 'Phone game observation: %s/%s seconds\n' "$pocketxr_elapsed" "$pocketxr_seconds"
    fi
    if [ "$pocketxr_traces" = true ] && [ "$pocketxr_elapsed" = 2 ]; then
        su -c "/data/data/com.termux/files/usr/bin/timeout -k 1 4 /system/bin/debuggerd -j $pocketxr_pid" > "$pocketxr_output/java-traces.txt" 2>&1 || true
        su -c "/data/data/com.termux/files/usr/bin/timeout -k 1 4 /system/bin/debuggerd -b $pocketxr_pid" > "$pocketxr_output/native-traces.txt" 2>&1 || true
    fi
    sleep 1
    pocketxr_elapsed=$((pocketxr_elapsed+1))
done
if [ "$pocketxr_pid" -gt 0 ] && su -c "/system/bin/kill -0 $pocketxr_pid" 2>/dev/null; then
    pocketxr_alive=true
    su -c "/system/bin/cat /proc/$pocketxr_pid/maps" > "$pocketxr_output/final-maps.txt" || true
    pocketxr_ours=$(su -c '/system/bin/dumpsys activity activities' | sed -n '/\(mResumedActivity:\|topResumedActivity=\).*com.vrchat.oculus.quest/p')
    if [ -n "$pocketxr_ours" ]; then su -c '/system/bin/screencap -p' > "$pocketxr_output/phone.png"; fi
fi
su -c '/system/bin/dumpsys activity exit-info com.vrchat.oculus.quest' > "$pocketxr_output/exit-info.txt"
printf '{"diagnostic_only":true,"package":"com.vrchat.oculus.quest","offline_test":%s,"unity_adapter":%s,"platform_adapter":%s,"frame_profile":%s,"offline_input_test":%s,"direct_audio":%s,"pid":%s,"process_survived":%s,"observation_seconds":%s,"requested_observation_seconds":%s}\n' \
    "$pocketxr_offline" "$pocketxr_unity" "$pocketxr_platform" "$pocketxr_profile" "$pocketxr_input_test" "$pocketxr_direct_audio" "$pocketxr_pid" "$pocketxr_alive" "$pocketxr_elapsed" "$pocketxr_seconds" > "$pocketxr_output/run-summary.json"
cat "$pocketxr_output/run-summary.json"
printf 'Phone game diagnostic: %s\n' "$pocketxr_output"
[ "$pocketxr_alive" = true ]
