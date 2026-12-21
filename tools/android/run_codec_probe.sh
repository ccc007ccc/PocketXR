#!/data/data/com.termux/files/usr/bin/sh
# Run the Android/Bionic probe on the phone; compilation belongs in Ubuntu.
set -u

if [ "$#" -ne 2 ] && [ "$#" -ne 8 ] && [ "$#" -ne 9 ]; then
    printf 'Usage: sh run_codec_probe.sh PROBE OUTPUT_DIR [MIME WIDTH HEIGHT FPS SECONDS STREAMS [TOTAL_MBPS]]\n' >&2
    exit 2
fi
if [ ! -x /system/bin/getprop ]; then
    printf 'Run this script in Android/Termux. Build the probe in Ubuntu.\n' >&2
    exit 2
fi
pocketxr_probe=$1
pocketxr_output=$2
shift 2
if [ ! -x "$pocketxr_probe" ]; then
    printf 'Missing executable probe: %s\n' "$pocketxr_probe" >&2
    exit 2
fi
pocketxr_seconds=6
if [ "$#" -ge 6 ]; then pocketxr_seconds=$5; fi
case "$pocketxr_seconds" in ''|*[!0-9]*) exit 2 ;; esac
if [ "$pocketxr_seconds" -lt 1 ] || [ "$pocketxr_seconds" -gt 30 ]; then exit 2; fi
pocketxr_limit=$(expr "$pocketxr_seconds" + 10)
mkdir -p "$pocketxr_output" || exit 2
printf '%s\n' "$pocketxr_probe" "$@" > "$pocketxr_output/arguments.txt"
{
    date -u '+UTC=%Y-%m-%dT%H:%M:%SZ'
    /system/bin/getprop ro.product.model
    /system/bin/getprop ro.soc.model
    /system/bin/getprop ro.build.version.sdk
    id -u
} > "$pocketxr_output/device.txt"
pocketxr_log_pid=''
cleanup() {
    pocketxr_status=$?
    if [ -n "$pocketxr_log_pid" ]; then
        kill "$pocketxr_log_pid" 2>/dev/null || true
        wait "$pocketxr_log_pid" 2>/dev/null || true
    fi
    printf '%s\n' "$pocketxr_status" > "$pocketxr_output/exit-code.txt"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
/system/bin/logcat --uid="$(id -u)" -v threadtime -T 1 \
    > "$pocketxr_output/android-logcat.txt" 2>&1 &
pocketxr_log_pid=$!
POCKETXR_CODEC_OUTPUT_DIR="$pocketxr_output" timeout --kill-after=2s "${pocketxr_limit}s" "$pocketxr_probe" "$@" \
    > "$pocketxr_output/output.jsonl" 2> "$pocketxr_output/stderr.txt"
pocketxr_status=$?
printf 'Codec probe exit=%s; output=%s\n' "$pocketxr_status" "$pocketxr_output"
exit "$pocketxr_status"
