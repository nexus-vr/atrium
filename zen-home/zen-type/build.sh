#!/bin/sh
# Builds zen-type next to this script.
set -e
cd "$(dirname "$0")"
wayland-scanner client-header virtual-keyboard-unstable-v1.xml virtual-keyboard-unstable-v1-client-protocol.h
wayland-scanner private-code virtual-keyboard-unstable-v1.xml virtual-keyboard-unstable-v1-protocol.c
cc -O2 -Wall -Wextra -o zen-type zen-type.c virtual-keyboard-unstable-v1-protocol.c \
  $(pkg-config --cflags --libs wayland-client xkbcommon)
