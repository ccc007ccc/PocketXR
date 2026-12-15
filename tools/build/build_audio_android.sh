#!/bin/sh
# Run in the Ubuntu chroot after reading the phone's original AAudio library.
set -eu
cd "$(dirname "$0")/../.."
python3 tools/build/prepare_audio_proxy.py
sh tools/build/build_native_android.sh
