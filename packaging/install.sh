#!/bin/bash
# Installs Atrium and everything it needs, on Ubuntu 26.04:
#   curl -fsSL https://atrium.institute/install.sh | bash
# or, with the package in the same folder:  bash install.sh
# Options: --no-ai (only the desktop), --yes (no questions)
# All of it runs from main at the end, so a broken download does nothing.
set -euo pipefail
VERSION=0.1.0
URL=${ATRIUM_URL:-https://github.com/nexus-vr/atrium/releases/download/v$VERSION}
DEB=atrium_${VERSION}_amd64.deb

say() { printf '\n\033[1m%s\033[0m\n' "$*"; }
stop() { printf '\n%s\n' "$*" >&2; exit 1; }

main() {
  local yes= here= arg
  for arg in "$@"; do case "$arg" in
    --yes) yes=1 ;; --no-ai) ;;
    *) stop "Unknown option: $arg. There are --no-ai and --yes." ;;
  esac; done
  # the terminal, also when this script itself comes in through a pipe
  if [ -z "$yes" ]; then { : < /dev/tty; } 2>/dev/null || stop "Run this in a terminal, or add --yes."; fi

  [ "$(id -u)" != 0 ] || stop "Run this as yourself, without sudo. It asks for your password when it needs it."
  [ "$(dpkg --print-architecture 2>/dev/null)" = amd64 ] || stop "Atrium needs Ubuntu on a 64-bit Intel or AMD PC."
  . /etc/os-release
  [ "$ID $VERSION_ID" = "ubuntu 26.04" ] || stop "Atrium $VERSION needs Ubuntu 26.04. This is $PRETTY_NAME."

  say "Atrium $VERSION"
  echo "This adds Atrium to your login screen. Your normal desktop stays as it is."
  if [ -z "$yes" ]; then
    read -r -p "Press Enter to start, or Ctrl+C to stop. " _ < /dev/tty
  fi

  TMP=$(mktemp -d); trap 'rm -rf "${TMP:?}"' EXIT; chmod 755 "$TMP"
  [ -f "${BASH_SOURCE[0]:-}" ] && here=$(dirname "$(realpath "${BASH_SOURCE[0]}")")
  if [ -n "$here" ] && [ -f "$here/$DEB" ]; then
    cp "$here/$DEB" "$TMP/"
  else
    say "Downloading Atrium"
    fetch "$URL/$DEB" "$TMP/$DEB"; fetch "$URL/SHA256SUMS" "$TMP/SHA256SUMS"
    (cd "$TMP" && grep " $DEB\$" SHA256SUMS | sha256sum -c --quiet -) || stop "The download is damaged. Please try again."
  fi
  chmod 644 "$TMP/$DEB"

  say "Installing. Ubuntu asks for your password"
  sudo apt-get update -qq || echo "Couldn't refresh the package lists; trying anyway."
  sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -q "$TMP/$DEB" || stop "Ubuntu couldn't install the package. Its message is above."

  if [ -n "$yes" ]; then atrium-setup "$@"; else atrium-setup "$@" < /dev/tty; fi
}
fetch() {
  if command -v curl >/dev/null; then curl -fL --retry 3 --progress-bar -o "$2" "$1"; else wget -q --show-progress -O "$2" "$1"; fi ||
    stop "Couldn't download $1"
}
main "$@"
