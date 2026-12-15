#!/bin/sh
# Install a project-local glibc Rust toolchain inside Linux only.
set -eu
cd "$(dirname "$0")/../.."
export RUSTUP_HOME="$PWD/.cache/rustup"
export CARGO_HOME="$PWD/.cache/cargo"
if [ ! -x "$CARGO_HOME/bin/rustup" ]; then
    mkdir -p .cache/toolchains
    base=https://static.rust-lang.org/rustup/dist/$(uname -m)-unknown-linux-gnu
    curl --fail --location --retry 2 "$base/rustup-init" -o .cache/toolchains/rustup-init
    curl --fail --location --retry 2 "$base/rustup-init.sha256" -o .cache/toolchains/rustup-init.sha256
    (cd .cache/toolchains && sha256sum -c rustup-init.sha256)
    chmod +x .cache/toolchains/rustup-init
    .cache/toolchains/rustup-init -y --no-modify-path --profile minimal --default-toolchain 1.93.1
fi
if ! "$CARGO_HOME/bin/rustup" run 1.93.1 rustc --version >/dev/null 2>&1; then
    "$CARGO_HOME/bin/rustup" toolchain install 1.93.1 --profile minimal --no-self-update
fi
if ! "$CARGO_HOME/bin/rustup" target list --installed --toolchain 1.93.1 | grep -qx aarch64-linux-android; then
    "$CARGO_HOME/bin/rustup" target add --toolchain 1.93.1 aarch64-linux-android
fi
