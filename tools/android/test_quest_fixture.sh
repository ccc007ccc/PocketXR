#!/data/data/com.termux/files/usr/bin/sh
# Termux. Installs only the disposable Venture test APK. The debug controller
# and instrumentation must already be installed. Never change an existing game.
set -eu
umask 077
cd "$(dirname "$0")/../.."
mode=offline_fixture
if [ "$#" = 2 ]; then
    serial=$1; phone=$2
    case "$phone" in ''|*[!0-9.]*) exit 2;; esac
    adb -s "$serial" shell pm path org.pocketxr.receiver | grep -q '^package:'
    mode=fixture
elif [ "$#" != 0 ]; then echo "Usage: $0 [quest-serial phone-ipv4]" >&2; exit 2; fi
exec 9>.cache/runtime-phone.lock
flock -n 9 || exit 75
pkg=org.venture_emu.testgame.pocketxr
apk=.cache/build/quest-fixture/fixture.apk
runner=org.pocketxr.test/org.pocketxr.OffscreenRunner
test -s "$apk"
if su -c "pm list packages -u $pkg" | grep -Fxq "package:$pkg" ||
    su -c 'pidof org.pocketxr:codec com.vrchat.oculus.quest cn.vr4p.oculus4xvrplayerov' >/dev/null ||
    su -c 'dumpsys activity services org.pocketxr' | grep -Eq 'ServiceRecord.*(AudioCaptureService|ProbeService|StoreDownloadService)'; then
    echo 'Test package already present or controller busy' >&2; exit 75
fi
stage=$(mktemp -d .cache/quest-test.XXXXXXXX)
installed=no
job=''
logger=''
cleanup() {
    if [ -n "$logger" ]; then kill "$logger" 2>/dev/null || :; wait "$logger" 2>/dev/null || :; fi
    if [ -n "$job" ]; then kill "$job" 2>/dev/null || :; wait "$job" 2>/dev/null || :; fi
    if [ "$installed" = yes ]; then su -c "am force-stop $pkg; pm uninstall --user 0 $pkg"; fi
    rm -rf "$stage"
}
trap cleanup EXIT
trap 'exit 130' HUP INT TERM
operation() {
    timeout -k 2 48 su -c "am instrument -w -r -e quest_package $pkg -e quest_setup $1 $runner" >"$stage/$1.log" || { tail -8 "$stage/$1.log" >&2; return 1; }
    grep -qx 'INSTRUMENTATION_CODE: -1' "$stage/$1.log" || { cat "$stage/$1.log" >&2; return 1; }
    grep -qx "INSTRUMENTATION_STATUS: openxr=$2" "$stage/$1.log"
}
timeout 60 su -c "pm install --user 0 -t -S $(wc -c < "$apk")" < "$apk" | grep -Fxq Success
installed=yes
base=$(su -c "pm path --user 0 $pkg" | cut -d: -f2)
lib=$(dirname "$base")/lib/arm64
folder=/data/user/0/$pkg/files/pocketxr-runs/fixture
hashes() { su -c "cd '$lib' && sha256sum *.so"; }
hashes > "$stage/original"
operation check Trial
operation enable Enabled
operation update Enabled
operation check Enabled
hashes > "$stage/active"
for name in libvrapi.so libovrplatformloader.so libovrplatform.so libvrintegrationloader.so; do
    grep -F "  $name" "$stage/original" | grep -Fxqv -f "$stage/active"
done
grep -F '  libtestgame.so' "$stage/original" | grep -Fxq -f "$stage/active"
su -c 'timeout -k 1 24 logcat -T 1 -s VentureTestGame:I' >"$stage/session" & logger=$!
operation "$mode" Enabled & job=$!
paired=false
for tick in $(seq 1 100); do
    kill -0 "$job" 2>/dev/null || break
    if [ "$mode" = fixture ] && [ "$paired" = false ]; then
        pin=$(su -c "cat '$folder/stream-info.json' 2>/dev/null" | sed -n 's/.*"pairing_pin":"\([0-9]\{6\}\)".*/\1/p')
        if [ -n "$pin" ]; then
            timeout 8 adb -s "$serial" shell am start -a android.intent.action.VIEW \
                -n org.pocketxr.receiver/org.meumeu.wivrn.MainActivity \
                -d "pocketxr://pocketxr:$pin@$phone:9757" -f 0x20000000 >/dev/null 2>&1
            unset pin
            paired=true
        fi
    fi
    if [ $((tick%4)) = 0 ]; then
        timeout -k 1 2 su -c 'am broadcast --user 0 --receiver-registered-only -a org.pocketxr.test.ACTIVE -p org.pocketxr' >/dev/null || :
    fi
    sleep 0.25
done
wait "$job" || { tail -4 "$stage/session"; exit 1; }
job=''
if [ "$mode" = fixture ]; then
    test "$paired" = true
    grep 'video=' "$stage/$mode.log"
    grep -Eq 'client_fps=[1-9][0-9]* ' "$stage/$mode.log"
fi
wait "$logger" || :
logger=''
grep 'VentureTestGame: stereo' "$stage/session"
grep -q 'VentureTestGame: frames passed' "$stage/session"
su -c "cat '$folder/compositor-summary.json'" >"$stage/summary"
grep -q '"encoder_completed":true' "$stage/summary"
su -c "am force-stop $pkg"
operation restore Trial
hashes > "$stage/restored"
cmp "$stage/original" "$stage/restored"
echo 'All original libraries restored'
