#!/bin/sh
# Run in the Ubuntu chroot. The resulting probes run under Android/Bionic.
set -eu
cd "$(dirname "$0")/../.."
sh tools/build/build_alvr_android.sh --with-probe
sh tools/build/build_native_android.sh
cmake --build .cache/build/native-android --target pocketxr_auto_probe -j8
export RUSTUP_HOME="$PWD/.cache/rustup"
export CARGO_HOME="$PWD/.cache/cargo"
export CARGO_TARGET_DIR="$PWD/.cache/build/alvr-rust"
"$CARGO_HOME/bin/cargo" +1.93.1 test --locked --manifest-path native/alvr/Cargo.toml --lib -j8
