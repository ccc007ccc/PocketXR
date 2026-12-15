#!/system/bin/sh
set -eu
printf '%s\n' "$$" > "$1/log-pid.txt"
exec /system/bin/logcat --uid="$2" -v threadtime -T 1
