#!/data/data/com.termux/files/usr/bin/sh
# Run only Android targets. No Activity, ADB, game library, or real headset is used.
set -eu
cd "$(dirname "$0")/../.."
exec 9>.cache/runtime-phone.lock
flock -n 9 || exit 75
output=artifacts/streaming-loopback
mkdir -p "$output"
peer=.cache/build/alvr-rust/aarch64-linux-android/release/wire_peer
probe=.cache/build/native-android
peer_pid=''
cleanup() {
    if [ -n "$peer_pid" ]; then
        kill "$peer_pid" 2>/dev/null || true
        wait "$peer_pid" 2>/dev/null || true
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
timeout 10 .cache/build/runtime-android/pocketxr_input_probe > "$output/input.log"
timeout 10 .cache/build/runtime-android/pocketxr_recenter_probe > "$output/recenter.json"
timeout 15 "$probe/pocketxr_transport_probe" "$output" > "$output/wivrn.json"
timeout 20 "$peer" > "$output/peer.log" 2>&1 &
peer_pid=$!
timeout 20 "$probe/pocketxr_auto_probe" "$output" > "$output/auto.json"
wait "$peer_pid"
peer_pid=''
cat "$output/peer.log" "$output/auto.json"
