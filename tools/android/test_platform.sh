#!/data/data/com.termux/files/usr/bin/sh
# Bounded phone test of the vault and the actual ContentProvider caller boundary.
set -eu
cd "$(dirname "$0")/../.."
mkdir -p .cache
exec 9>.cache/runtime-phone.lock
flock -n 9 || exit 75
pocketxr_output="artifacts/platform-$(date -u +%Y%m%dT%H%M%S)"
mkdir -p "$pocketxr_output"
pocketxr_previous=$(su -c '/system/bin/dumpsys activity activities' | sed -n 's/.*\(mResumedActivity:\|topResumedActivity=\).* \([^ ]*\/[^ ]*\) .*/\2/p' | head -n 1)
case "$pocketxr_previous" in *[!a-zA-Z0-9_./]*) pocketxr_previous='' ;; esac
cleanup() {
    pocketxr_current=$(su -c '/system/bin/dumpsys activity activities' | sed -n '/\(mResumedActivity:\|topResumedActivity=\).*org.pocketxr\/.AccountActivity/p')
    if [ -n "$pocketxr_current" ] && [ -n "$pocketxr_previous" ]; then
        su -c "/system/bin/am start -n $pocketxr_previous" >/dev/null 2>&1 || true
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
su -c '/system/bin/rm -f /data/user/0/org.pocketxr/files/diagnostics/platform-self-test.json'
su -c '/system/bin/am start -W -n org.pocketxr/.AccountActivity --ez pocketxr_self_test true' > "$pocketxr_output/start.txt" 2>&1
pocketxr_attempt=0
while [ "$pocketxr_attempt" -lt 20 ]; do
    if su -c 'test -f /data/user/0/org.pocketxr/files/diagnostics/platform-self-test.json'; then break; fi
    sleep 0.5
    pocketxr_attempt=$((pocketxr_attempt+1))
done
su -c '/system/bin/cat /data/user/0/org.pocketxr/files/diagnostics/platform-self-test.json' > "$pocketxr_output/platform-self-test.json"
su -c '/system/bin/content call --uri content://org.pocketxr.platform --method sdk --extra request:s:unauthorized' > "$pocketxr_output/unauthorized-caller.txt" 2>&1 || true
cat "$pocketxr_output/platform-self-test.json"
printf '\nPlatform test output: %s\n' "$pocketxr_output"
rg -q '"success":true' "$pocketxr_output/platform-self-test.json"
rg -q 'SecurityException: Unregistered Platform SDK caller' "$pocketxr_output/unauthorized-caller.txt"
