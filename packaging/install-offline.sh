#!/bin/sh
# Install DoomsdayCW from an offline bundle. No internet is used.
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
ARCH=$(dpkg --print-architecture 2>/dev/null || true)

echo "DoomsdayCW offline install"
echo "This script installs the Debian packages in this folder."
echo "It does not use the internet."
echo

if [ "$(id -u)" -ne 0 ]; then
  echo "Please run this script as root, for example:"
  echo "  sudo $0"
  exit 1
fi

if [ ! -d "$HERE/packages" ]; then
  echo "Cannot find the packages directory next to this script."
  exit 1
fi

# Two passes so packages can be unpacked before they are configured.
# shellcheck disable=SC2086
if ! dpkg -i "$HERE/packages/"*.deb; then
  echo "First install pass reported missing pieces; trying again..."
  dpkg -i "$HERE/packages/"*.deb
fi
dpkg --configure -a

if [ -d "$HERE/models" ]; then
  found=0
  for f in "$HERE/models/"*.gguf; do
    [ -f "$f" ] || continue
    found=1
    mkdir -p /usr/share/doomsdaycw/models
    cp "$f" /usr/share/doomsdaycw/models/
    echo "Installed optional model file: $(basename "$f")"
  done
  if [ "$found" -eq 0 ]; then
    echo "No language model file is in this bundle."
    echo "The station still works: raw CW and the plain-English reading do not need a model."
  fi
else
  echo "No language model directory is in this bundle."
  echo "The station still works: raw CW and the plain-English reading do not need a model."
fi

echo
echo "Install finished."
echo
echo "Start the station with the built-in demo (no radio needed):"
echo "  dcw-station --demo"
echo
echo "Then open this page in a browser on the same computer:"
echo "  http://localhost:8073/"
echo
echo "From a phone or tablet on the same local network, open:"
echo "  http://<this computer's address>:8073/"
echo
echo "To listen to a radio later:"
echo "  dcw-station --alsa default"
echo
echo "Sending stays off unless you start dcw-station with --enable-tx."
echo "Architecture of this machine: ${ARCH:-unknown}"
