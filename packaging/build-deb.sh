#!/bin/bash
# Build a Debian package for the current architecture.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=common.sh
. "$HERE/common.sh"

ROOT=$(dcw_root)
VERSION=$(dcw_version "$ROOT")
ARCH=$(dcw_deb_arch)
BUILD_DIR=${DCW_BUILD_DIR:-"$ROOT/build-pkg-$ARCH"}
STAGE="$ROOT/packaging/out/deb-$ARCH"
OUT_DIR=${DCW_DIST_DIR:-"$ROOT/dist"}
LLAMA_DIR=${DCW_LLAMA_DIR:-}

if [ -z "$LLAMA_DIR" ]; then
  echo "Set DCW_LLAMA_DIR to a llama.cpp source checkout (see packaging/README.md)." >&2
  exit 1
fi

cmake -S "$ROOT" -B "$BUILD_DIR" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/usr \
  -DCMAKE_INSTALL_DOCDIR=share/doc/doomsdaycw \
  -DDCW_LLAMA_DIR="$LLAMA_DIR" \
  -DDCW_FULL_BUILD=ON \
  -DGGML_NATIVE=OFF
cmake --build "$BUILD_DIR" -j"$(dcw_nproc)"

rm -rf "$STAGE"
mkdir -p "$STAGE/DEBIAN" "$OUT_DIR"
DESTDIR="$STAGE" cmake --install "$BUILD_DIR"

# Runtime data and Debian metadata.
install -d "$STAGE/usr/share/doomsdaycw/models"
install -m 644 "$HERE/models.README" "$STAGE/usr/share/doomsdaycw/models/README"
install -m 644 "$ROOT/LICENSE" "$STAGE/usr/share/doc/doomsdaycw/LICENSE"
install -m 644 "$HERE/debian/copyright" "$STAGE/usr/share/doc/doomsdaycw/copyright"
gzip -9n -c "$HERE/debian/changelog" > "$STAGE/usr/share/doc/doomsdaycw/changelog.Debian.gz"
for man in dcw-gen dcw-decode dcw-station dcw-rig; do
  if [ -f "$STAGE/usr/share/man/man1/$man.1" ]; then
    gzip -9n "$STAGE/usr/share/man/man1/$man.1"
  fi
done

# Shared library dependencies for this Debian release.
mkdir -p "$STAGE/debian"
cat > "$STAGE/debian/control" <<EOF
Source: doomsdaycw
Section: hamradio
Priority: optional
Maintainer: Jeff Steinport <jeffsteinport@users.noreply.github.com>

Package: doomsdaycw
Architecture: $ARCH
Depends: \${shlibs:Depends}, \${misc:Depends}
Description: Offline CW (Morse code) station for ham radio
EOF
SHLIBS=$(cd "$STAGE" && dpkg-shlibdeps -O \
  usr/bin/dcw-gen usr/bin/dcw-decode usr/bin/dcw-station usr/bin/dcw-rig \
  | sed -n 's/^shlibs:Depends=//p')
rm -rf "$STAGE/debian"

# tzdata is data, not a linked library. The station uses it for named time zones.
DEPENDS="$SHLIBS"
case ", $DEPENDS," in
  *tzdata*) ;;
  *) DEPENDS="$DEPENDS, tzdata" ;;
esac

INSTALLED_KB=$(du -sk "$STAGE" | awk '{print $1}')

cat > "$STAGE/DEBIAN/control" <<EOF
Package: doomsdaycw
Version: $VERSION
Section: hamradio
Priority: optional
Architecture: $ARCH
Maintainer: Jeff Steinport <jeffsteinport@users.noreply.github.com>
Installed-Size: $INSTALLED_KB
Depends: $DEPENDS
Homepage: https://github.com/jeffsteinport/DoomsdayCW
Description: Offline CW (Morse code) station for ham radio
 DoomsdayCW is offline Linux software for ham radio Morse code (CW).
 This package installs:
  dcw-gen     - synthetic CW audio (WAV) generator
  dcw-decode  - multi-channel, adaptive-speed CW decoder for WAV files
  dcw-station - live decoder, SQLite log, optional local model, and web UI
  dcw-rig     - Hamlib radio control and keyboard CW sending
 .
 Sending is off unless a program is started with --enable-tx.
 The hard transmit lockout refuses every send while it is on.
EOF

DEB="$OUT_DIR/doomsdaycw_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group --build "$STAGE" "$DEB"
echo "wrote $DEB"
