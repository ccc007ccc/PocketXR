#!/bin/sh
# Build the two wire adapters; no SteamVR, desktop audio, or desktop server.
set -eu
cd "$(dirname "$0")/../.."
python3 tools/build/fetch_sources.py --only alvr20 alxr18
# alvr_session generates its public property enum from the pinned OpenVR header.
git -C .cache/deps/alvr20 submodule update --init --depth 1 openvr
git -C .cache/deps/alxr18 submodule update --init --depth 1 alvr/server/cpp/ALVR-common/nanors
test "$(git -C .cache/deps/alvr20/openvr rev-parse HEAD)" = 4c85abcb7f7f1f02adaf3812018c99fc593bc341
test "$(git -C .cache/deps/alxr18/alvr/server/cpp/ALVR-common/nanors rev-parse HEAD)" = 09275f1efec8a7bac36aadd35d2fcbc43d7b7f34
python3 tools/build/prepare_streaming_wires.py
sh tools/build/bootstrap_streaming_rust.sh
export RUSTUP_HOME="$PWD/.cache/rustup"
export CARGO_HOME="$PWD/.cache/cargo"
export CARGO_TARGET_DIR="$PWD/.cache/build/alvr-rust"
export CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER="$NDK_LLVM_HOME/bin/aarch64-linux-android29-clang"
export CC_aarch64_linux_android="$CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER"
export AR_aarch64_linux_android="$NDK_LLVM_HOME/bin/llvm-ar"
case "${1:-}" in
    '') set -- --lib ;;
    --with-probe) set -- --lib --bin wire_peer ;;
    *) echo "Usage: $0 [--with-probe]" >&2; exit 2 ;;
esac
"$CARGO_HOME/bin/cargo" +1.93.1 build --locked --manifest-path native/alvr/Cargo.toml \
    "$@" --release --target aarch64-linux-android -j8
