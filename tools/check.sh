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
"${PYTHON:-python3}" -B tools/android/test_report_pipeline.py
for test in notification resolution foveation auto_bitrate wake_margin source_timing link_quality wivrn_timing stream_traffic stereo_frames video_codec v4l2_channel hotspot_limit; do
    "${CXX:-c++}" -std=c++23 -Wall -Wextra -Werror "tools/android/test_$test.cpp" -o "$tmp/$test"
    "$tmp/$test"
done
# The receiver build caches the same GLM and OpenXR headers used on Quest.
archives=.cache/receiver/archives
if test -f "$archives/glm-src/glm/glm.hpp" && test -f "$archives/openxr_loader-src/include/openxr/openxr.h"; then
    "${CXX:-c++}" -std=c++23 -Wall -Wextra -Werror -isystem "$archives/glm-src" \
        -isystem "$archives/openxr_loader-src/include" -Inative tools/android/test_notification_blur.cpp -o "$tmp/notification-blur"
    "$tmp/notification-blur"
fi
