#!/data/data/com.termux/files/usr/bin/sh
# Run the Android targets from Termux. No main-display tasks, input injection or headset.
set -eu
umask 077
cd "$(dirname "$0")/../.."
mkdir -p .cache artifacts
exec 9>.cache/runtime-phone.lock
flock -n 9 || { echo 'Another phone test is active.' >&2; exit 75; }
mode=${1:-standard}
api=${2:-openxr}
case "$api" in openxr|vrapi) ;; *) echo 'Expected openxr or vrapi' >&2; exit 2 ;; esac
peer=.cache/build/alvr-rust/aarch64-linux-android/release/wire_peer
case "$mode" in
    standard|--pacing|--scale-250) ;;
    --preview-loopback|--preview-cost) test -x "$peer" || { echo 'Build the streaming probes first.' >&2; exit 2; } ;;
    *) echo "Usage: $0 [--scale-250|--preview-loopback|--preview-cost|--pacing [openxr|vrapi]]" >&2; exit 2 ;;
esac

app=android/app/build/outputs/apk
scene=android/scene/build/outputs/apk
set -- "$app/debug/app-debug.apk" "$app/androidTest/debug/app-debug-androidTest.apk" \
    "$scene/debug/scene-debug.apk" "$scene/androidTest/debug/scene-debug-androidTest.apk"
for apk do
    test -s "$apk" || { echo "Missing $apk" >&2; exit 2; }
done
# Instrumentation restarts its target. Avoid disrupting a visible controller, game or audio service.
check_idle() {
    if su -c 'pidof org.pocketxr.scene org.pocketxr:codec com.vrchat.oculus.quest' >/dev/null ||
       su -c 'dumpsys activity activities' | grep -Eq '(mResumedActivity:|topResumedActivity=).* org\.pocketxr[./]' ||
       su -c 'dumpsys activity services org.pocketxr' | grep -Eq 'ServiceRecord.*(AudioCaptureService|ProbeService|StoreDownloadService)'; then
        echo 'PocketXR, a scene, VRChat or a capture service is in use.' >&2
        exit 75
    fi
}
check_idle
stage=$(mktemp -d artifacts/.control-test.XXXXXXXX)
peer_pid=''
cleanup() {
    if test -n "$peer_pid"; then
        kill "$peer_pid" 2>/dev/null || :
        wait "$peer_pid" 2>/dev/null || :
    fi
    rm -rf "$stage"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM HUP
# Use the same debug builds for the runners and the applications. Keep installed data.
for apk do
    printf 'Installing %s\n' "$apk"
    timeout 60 su -c "/system/bin/pm install -r -t -S $(wc -c < "$apk")" < "$apk"
done

profile_hash() {
    su -c "run-as org.pocketxr sh -c 'if test -s shared_prefs/stream_profiles.xml; then sha256sum shared_prefs/stream_profiles.xml; else echo empty; fi'"
}
before=$(profile_hash)
test -n "$before"
run_checks() {
    package=$1
    runner=$2
    output=$3
    mkdir "$stage/$output"
    log="$stage/$output/checks.txt"
    # ColorOS may freeze a long background instrumentation between codec
    # samples. Send a heartbeat only to the test receiver, which exists
    # for this instrumentation session. No persistent battery policy changes.
    timeout -k 3 110 su -c "/system/bin/am instrument -w -r ${4:-} $package.test/$runner" >"$log" 2>&1 &
    runner_pid=$!
    while kill -0 "$runner_pid" 2>/dev/null; do
        sleep 3
        kill -0 "$runner_pid" 2>/dev/null || break
        timeout -k 1 4 su -c "am broadcast --user 0 --receiver-registered-only -a org.pocketxr.test.ACTIVE -p $package" >/dev/null || :
    done
    if ! wait "$runner_pid" ||
       ! grep -qx 'INSTRUMENTATION_CODE: -1' "$log" ||
       ! grep -qx 'INSTRUMENTATION_RESULT: stream=PocketXR offscreen checks passed' "$log"; then
        cat "$log" >&2
        exit 1
    fi
    cat "$log"
    su -c "run-as $package tar -cf - -C cache/offscreen-ui ." > "$stage/results.tar"
    tar -xf "$stage/results.tar" -C "$stage/$output"
    rm "$stage/results.tar"
}

if test "$mode" = standard; then
    run_checks org.pocketxr org.pocketxr.OffscreenRunner control-ui
    for name in overview global library picture network controls tools landscape roomy live-sample live-details account import-headset import-store import-signed-out; do
        test -s "$stage/control-ui/$name.png"
    done
fi
# ColorOS may decline a cold start from a background client. Query the public
# Khronos broker from the Android shell, then the Scene runner holds a client.
uri=content://org.khronos.openxr.runtime_broker/openxr/1/abi/arm64-v8a/runtimes/active
prepare_broker() {
    timeout 10 su -c "content query --uri $uri --projection package_name:so_filename" > "$stage/broker.txt"
    grep -q 'package_name=org.pocketxr, so_filename=libpocketxr_openxr.so' "$stage/broker.txt" ||
        { echo 'PocketXR runtime broker did not resolve.' >&2; exit 1; }
}
if test "$mode" = --pacing || test "$mode" = --scale-250; then
    prepare_broker
    if test "$mode" = --scale-250; then
        destination=artifacts/render-scale-250
        arguments='-e render_scale 250'
    else
        destination=artifacts/pacing-$api
        arguments="-e pacing compare -e api $api"
    fi
    run_checks org.pocketxr.scene org.pocketxr.test.OffscreenRunner comparison "$arguments"
    after=$(profile_hash)
    test "$before" = "$after" || { echo 'Saved profiles changed during comparison.' >&2; exit 1; }
    printf '%s\n%s\n' "$before" "$after" > "$stage/comparison/profile-hashes.txt"
    sha256sum "$@" > "$stage/comparison/apks.sha256"
    if test -d "$destination"; then mv "$destination" "$stage/previous"; fi
    mv "$stage/comparison" "$destination"
    echo "Offscreen results saved to $destination"
    exit 0
fi
run_preview() {
    # Each instrumentation exits and releases its provider, including between rotations.
    prepare_broker
    mkdir "$stage/received"
    timeout -k 2 35 "$peer" "$stage/received" > "$stage/received/peer.json" &
    peer_pid=$!
    run_checks org.pocketxr.scene org.pocketxr.test.OffscreenRunner preview-loopback "-e preview $1 -e api $api"
    wait "$peer_pid"
    peer_pid=''
    out=$stage/preview-loopback
    mv "$stage/received" "$out/"
    cat "$out/received/config.bin" "$out/received/video.bin" > "$out/received/stereo.hevc"
    rm "$out/received/config.bin" "$out/received/video.bin"
    after=$(profile_hash)
    test "$before" = "$after" || { echo 'Saved profiles changed during loopback.' >&2; exit 1; }
    printf '%s\n%s\n' "$before" "$after" > "$out/profile-hashes.txt"
    shift
    sha256sum "$@" "$peer" > "$out/apks.sha256"
    cat "$out/received/peer.json"
}
if test "$mode" = --preview-loopback || test "$mode" = --preview-cost; then
    if test "$mode" = --preview-cost; then
        mkdir "$stage/comparison"
        for rotation in 0 1 2; do
            # ColorOS can leave the broker frozen after a client exits. A fresh
            # process makes the next shell discovery work like the first one.
            if test "$rotation" != 0; then
                check_idle
                timeout 8 su -c 'am force-stop org.pocketxr'
            fi
            run_preview "cost -e rotation $rotation" "$@"
            mv "$out" "$stage/comparison/round-$rotation"
        done
        out=$stage/comparison
        destination=artifacts/preview-cost-$api
    else
        run_preview loopback "$@"
        destination=artifacts/preview-loopback
        if test "$api" = vrapi; then destination=$destination-vrapi; fi
    fi
    if test -d "$destination"; then mv "$destination" "$stage/previous"; fi
    mv "$out" "$destination"
    exit 0
fi
prepare_broker
run_checks org.pocketxr.scene org.pocketxr.test.OffscreenRunner control-scene-ui
out=$stage/control-scene-ui
mv "$stage/broker.txt" "$out/"
test -s "$out/scene.png" && test -s "$out/scene-live-sample.png" || exit 1
for api in openxr vrapi no-capture; do
    grep -q '"success":true' "$out/$api/run-summary.json"
    cat "$out/$api/run-summary.json"
    printf '\n'
done
for api in openxr vrapi; do
    test -s "$out/$api/eye-0.hevc" && test -s "$out/$api/eye-1.hevc" || exit 1
done
after=$(profile_hash)
if [ "$before" != "$after" ]; then
    echo 'Saved profiles changed during the test.' >&2
    exit 1
fi
printf '%s\n%s\n' "$before" "$after" > "$stage/control-ui/profile-hashes.txt"
sha256sum "$@" > "$stage/control-ui/apks.sha256"
for output in control-ui control-scene-ui; do
    if test -d "artifacts/$output"; then mv "artifacts/$output" "$stage/previous-$output"; fi
    mv "$stage/$output" "artifacts/$output"
done
echo 'Offscreen UI, OpenXR and VrApi passed. See artifacts/control-ui/ and artifacts/control-scene-ui/.'
