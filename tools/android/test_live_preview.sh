#!/data/data/com.termux/files/usr/bin/sh
# Arm only after the player enters a stable scene. Never launch or stop the game.
set -eu
umask 077
cd "$(dirname "$0")/../.."
mkdir -p .cache artifacts/preview-live
exec 9>.cache/runtime-phone.lock
flock -n 9 || exit 75
game=com.vrchat.oculus.quest
folder=cache/preview-trial-$game
out=artifacts/preview-live/$(date -u +%Y%m%dT%H%M%S)
mkdir "$out"
app_command() {
    timeout 6 su -c "run-as org.pocketxr sh -c 'cd $folder && $1'"
}
profile_hash() {
    timeout 6 su -c 'run-as org.pocketxr sha256sum shared_prefs/stream_profiles.xml'
}
su -c "pidof $game" > "$out/game-pids.txt"
su -c "dumpsys package $game" | grep -m1 versionCode > "$out/game-version.txt"
su -c 'sha256sum $(pm path org.pocketxr | cut -d: -f2)' | cut -d' ' -f1 > "$out/apk.sha256"
test "$(cat "$out/apk.sha256")" = "$(sha256sum android/app/build/outputs/apk/debug/app-debug.apk | cut -d' ' -f1)"
profile_hash > "$out/profile-hashes.txt"
su -c "run-as org.pocketxr mkdir -p $folder"
app_command 'test ! -e request && test ! -e active' || { echo 'Another comparison is armed.' >&2; exit 75; }
cleanup_trial() {
    app_command 'rm -f request active' || :
}
trap cleanup_trial EXIT
trap 'exit 130' INT TERM HUP
app_command 'rm -f done samples.jsonl && touch request'
echo "Recording $out"
for step in $(seq 1 40); do
    sleep 2
    state=$(app_command 'if test -f done; then echo done; elif test -f active; then echo active; elif test -f request; then echo waiting; else echo ended; fi')
    if test "$state" = waiting && test "$step" -gt 6; then break; fi
    if test "$state" = done || test "$state" = ended; then break; fi
done
app_command 'cat samples.jsonl' > "$out/samples.jsonl"
profile_hash >> "$out/profile-hashes.txt"
test "$state" = done || { echo "Incomplete trial ($state)" >&2; exit 1; }
test "$(head -1 "$out/profile-hashes.txt")" = "$(tail -1 "$out/profile-hashes.txt")"
test "$(cat "$out/game-pids.txt")" = "$(su -c "pidof $game")"
echo "Collected $out"
