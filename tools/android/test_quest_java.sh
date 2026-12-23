#!/data/data/com.termux/files/usr/bin/sh
# Phone only. No game launch, foreground activity or headset required.
set -eu
cd "$(dirname "$0")/../.."
exec 9>.cache/runtime-phone.lock
flock -n 9 || exit 75
pkg=org.venture_emu.testgame.pxrjava
apk=.cache/build/quest-fixture/java.apk
split=''
modes='xr sdk'
case "${1:-}" in
    --xr-only) apk=.cache/build/quest-fixture/java-xr.apk ;;
    --split) apk=.cache/build/quest-fixture/java-base.apk; split=.cache/build/quest-fixture/java-arm64.apk ;;
    '') modes='xr sdk reads' ;;
    *) exit 2 ;;
esac
if su -c "pm list packages -u $pkg" | grep -Fxq "package:$pkg"; then
    echo "Fixture package in use" >&2
    exit 75
fi
installed=false
session=''
cleanup() {
    if [ -n "$session" ]; then su -c "pm install-abandon $session" || true; fi
    if [ "$installed" = true ]; then su -c "pm uninstall --user 0 $pkg"; fi
}
trap cleanup EXIT
trap 'exit 130' HUP INT TERM
if [ -n "$split" ]; then
    result=$(timeout 15 su -c 'pm install-create --user 0 -t')
    session=$(printf '%s\n' "$result" | sed -n 's/^Success: .*\[\([0-9][0-9]*\)\]$/\1/p')
    test -n "$session"
    write_fixture() {
        timeout 20 su -c "pm install-write -S $(wc -c < "$1") $session $2 -" < "$1" | grep -q '^Success'
    }
    write_fixture "$apk" base.apk
    write_fixture "$split" split_config.arm64_v8a.apk
    timeout 40 su -c "pm install-commit $session" | grep -Fxq Success
    session=''
else
    timeout 40 su -c "pm install --user 0 -t -S $(wc -c < "$apk")" < "$apk" | grep -Fxq Success
fi
installed=true
setup() {
    result=$(timeout 48 su -c "am instrument -w -r -e quest_package $pkg -e quest_setup $1 org.pocketxr.test/org.pocketxr.OffscreenRunner")
    printf '%s\n' "$result"
    printf '%s\n' "$result" | grep -Fxq "INSTRUMENTATION_STATUS: openxr=$2"
    printf '%s\n' "$result" | grep -Fxq 'INSTRUMENTATION_CODE: -1'
}
if [ -n "${1:-}" ]; then
    paths=$(su -c "pm path $pkg")
    if [ -n "$split" ]; then
        test "$(printf '%s\n' "$paths" | grep -c '^package:')" = 2
        printf '%s\n' "$paths" | grep -q '/split_config.arm64_v8a.apk$'
        echo 'Android installed the base and the ARM64 configuration split'
    fi
    base=$(printf '%s\n' "$paths" | sed -n 's/^package:\(.*\/base.apk\)$/\1/p')
    test -n "$base"
    lib=$(dirname "$base")/lib/arm64
    originals=$(su -c "cd '$lib' && sha256sum *.so")
    su -c "test ! -e '$lib/libovrplatformloader.so'"
    setup check Trial
    setup enable Enabled
    setup update Enabled
    su -c "test -s '$lib/libovrplatformloader.so'"
fi
for mode in $modes; do
    result=$(timeout 25 su -c "am instrument -w -r -e mode $mode $pkg/org.pocketxr.fixture.Probe")
    printf '%s\n' "$result"
    printf '%s\n' "$result" | grep -q "$mode Java compatibility passed"
    printf '%s\n' "$result" | grep -Fxq 'INSTRUMENTATION_CODE: -1'
done
if [ -n "${1:-}" ]; then
    su -c "am force-stop $pkg"
    setup restore Trial
    test "$(su -c "cd '$lib' && sha256sum *.so")" = "$originals"
    echo 'All original files restored, supplemental library removed'
fi
