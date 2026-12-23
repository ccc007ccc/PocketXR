#!/bin/sh
# Offline host checks. No Android SDK, headset or private files required.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for script in tools/check.sh tools/android/*.sh tools/build/*.sh; do
    sh -n "$script"
done
"${PYTHON:-python3}" -B tools/check_project.py
"${PYTHON:-python3}" -B tools/android/test_verify_preview_loopback.py
"${PYTHON:-python3}" -B tools/android/test_report_benchmark.py
for test in notification resolution foveation auto_bitrate wake_margin link_quality wivrn_timing stereo_frames video_codec v4l2_channel; do
    "${CXX:-c++}" -std=c++23 -Wall -Wextra -Werror "tools/android/test_$test.cpp" -o "$tmp/$test"
    "$tmp/$test"
done
