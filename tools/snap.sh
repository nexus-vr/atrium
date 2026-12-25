#!/bin/sh
# Takes a screenshot of the monitor and of the headset view.
# Usage: snap.sh <label>
#          -> Pictures/Atrium/<time>-<label>-{monitor.png,headset.jpg}
OUT="$(xdg-user-dir PICTURES 2>/dev/null || echo "$HOME/Pictures")/Atrium"
mkdir -p "$OUT"
stamp="$(date +%H%M%S)-${1:-shot}"

# Monitor: needs the fork's Zen (screencopy support) to be running.
if grim "$OUT/$stamp-monitor.png" 2>/dev/null; then
  echo "$OUT/$stamp-monitor.png"
else
  echo "monitor: screenshot failed" >&2
fi

# Headset: ask the Quest's own capture service, then copy the newest picture.
if [ "$(adb get-state 2>/dev/null)" = device ]; then
  before="$(adb shell ls -t /sdcard/Oculus/Screenshots 2>/dev/null | head -1 | tr -d '\r')"
  adb shell am startservice -n com.oculus.metacam/.capture.CaptureService \
    -a TAKE_SCREENSHOT >/dev/null 2>&1
  for _ in 1 2 3 4 5 6 7 8 9 10; do
    sleep 1
    newest="$(adb shell ls -t /sdcard/Oculus/Screenshots 2>/dev/null | head -1 | tr -d '\r')"
    if [ -n "$newest" ] && [ "$newest" != "$before" ]; then
      sleep 1  # let the file finish writing
      adb pull "/sdcard/Oculus/Screenshots/$newest" "$OUT/$stamp-headset.jpg" >/dev/null &&
        echo "$OUT/$stamp-headset.jpg"
      exit 0
    fi
  done
  echo "headset: no new screenshot (asleep, or capture service refused)" >&2
else
  echo "headset: not connected" >&2
fi
