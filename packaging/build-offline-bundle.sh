#!/bin/bash
# Build an offline install tarball for the current architecture.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=common.sh
. "$HERE/common.sh"

ROOT=$(dcw_root)
VERSION=$(dcw_version "$ROOT")
ARCH=$(dcw_deb_arch)
APP_ARCH=$(dcw_appimage_arch)
OUT_DIR=${DCW_DIST_DIR:-"$ROOT/dist"}
DEB="$OUT_DIR/doomsdaycw_${VERSION}_${ARCH}.deb"
APPIMAGE="$OUT_DIR/doomsdaycw-${VERSION}-${APP_ARCH}.AppImage"
BUNDLE_NAME="doomsdaycw-${VERSION}-offline-${ARCH}"
STAGE="$ROOT/packaging/out/$BUNDLE_NAME"
MODEL_FILE=${DCW_MODEL_FILE:-}

if [ ! -f "$DEB" ]; then
  echo "Debian package not found: $DEB" >&2
  exit 1
fi

rm -rf "$STAGE"
mkdir -p "$STAGE/packages" "$STAGE/models" "$OUT_DIR"

# Collect the package and every runtime dependency that a normal Debian
# system might not already have. Essential packages stay with the base OS.
resolve_pkg() {
  local pkg=$1
  # A real package has a download candidate. Virtual names such as
  # debconf-2.0 are replaced by the first package that provides them.
  # Do not use grep -q here: with pipefail, grep closing the pipe early
  # makes apt-cache look like it failed.
  if apt-cache show "$pkg" 2>/dev/null | grep '^Package: ' >/dev/null; then
    printf '%s\n' "$pkg"
    return 0
  fi
  local provider
  provider=$(apt-cache showpkg "$pkg" 2>/dev/null | awk '
    /^Reverse Provides:/ {p=1; next}
    p && NF {print $1; exit}
  ')
  if [ -n "$provider" ]; then
    printf '%s\n' "$provider"
    return 0
  fi
  return 1
}

download_pkg() {
  local pkg=$1
  local dest=$2
  if ls "$dest/${pkg}_"*"_${ARCH}.deb" >/dev/null 2>&1; then
    return 0
  fi
  if ls "$dest/${pkg}_"*"_all.deb" >/dev/null 2>&1; then
    return 0
  fi
  (cd "$dest" && apt-get -o APT::Sandbox::User=root download "$pkg")
}

is_essential() {
  local pkg=$1
  local ess
  ess=$(apt-cache show "$pkg" 2>/dev/null | awk -F': ' '/^Essential: / {print $2; exit}')
  [ "$ess" = "yes" ]
}

declare -A SEEN=()
queue=(doomsdaycw)

# Read Depends from the built .deb, then walk the Debian package graph.
mapfile -t DIRECT < <(dpkg-deb -f "$DEB" Depends | tr ',' '\n' | sed 's/|.*//; s/(.*)//; s/^ *//; s/ *$//; /^$/d')

cp "$DEB" "$STAGE/packages/"

for pkg in "${DIRECT[@]}"; do
  queue+=("$pkg")
done
# Named time zones need the zoneinfo data.
queue+=(tzdata)

while [ ${#queue[@]} -gt 0 ]; do
  pkg=${queue[0]}
  queue=("${queue[@]:1}")
  [ -n "$pkg" ] || continue
  [ "$pkg" = "doomsdaycw" ] && continue
  if ! pkg=$(resolve_pkg "$pkg"); then
    echo "skipping unresolved package name" >&2
    continue
  fi
  if [ -n "${SEEN[$pkg]:-}" ]; then
    continue
  fi
  SEEN[$pkg]=1
  if is_essential "$pkg"; then
    continue
  fi
  echo "collecting $pkg"
  download_pkg "$pkg" "$STAGE/packages"
  mapfile -t MORE < <(apt-cache depends --no-recommends --no-suggests --no-conflicts \
      --no-breaks --no-replaces --no-enhances "$pkg" 2>/dev/null \
      | awk '/Depends:|PreDepends:/ {print $2}' | sed 's/[<>]//g')
  for dep in "${MORE[@]}"; do
    [ -n "$dep" ] || continue
    queue+=("$dep")
  done
done

# Optional AppImage, if it was built.
if [ -f "$APPIMAGE" ]; then
  cp "$APPIMAGE" "$STAGE/"
fi

install -m 755 "$HERE/install-offline.sh" "$STAGE/install.sh"
install -m 644 "$ROOT/README.md" "$STAGE/README.md"
install -m 644 "$ROOT/LICENSE" "$STAGE/LICENSE"

# Include a model file when one is available. The station works without it.
copied_model=0
if [ -n "$MODEL_FILE" ] && [ -f "$MODEL_FILE" ]; then
  cp "$MODEL_FILE" "$STAGE/models/"
  copied_model=1
elif [ -d "$ROOT/models" ]; then
  for f in "$ROOT/models/"*.gguf; do
    [ -f "$f" ] || continue
    cp "$f" "$STAGE/models/"
    copied_model=1
  done
fi
if [ "$copied_model" -eq 0 ]; then
  cat > "$STAGE/models/README.txt" <<'EOF'
No language model file is included in this bundle.

The station still works fully without a model. Decoded CW is shown as
received, and the plain-English reading comes from a fixed abbreviation
table in the program.

If you later obtain a GGUF model, copy it to:
  /usr/share/doomsdaycw/models/
or
  ~/.local/share/doomsdaycw/models/
EOF
fi

cat > "$STAGE/INSTALL.txt" <<EOF
DoomsdayCW $VERSION offline install ($ARCH)

This folder is for a Debian 13 or Raspberry Pi OS (64-bit) computer that
has no internet. Copy the whole folder to that computer, then:

  sudo ./install.sh

The script installs DoomsdayCW and the runtime libraries it needs.
It does not use the internet.

After it finishes:

  dcw-station --demo

Then open http://localhost:8073/ in a browser.

Sending stays off unless you start dcw-station with --enable-tx.
EOF

TAR="$OUT_DIR/${BUNDLE_NAME}.tar.gz"
tar -C "$ROOT/packaging/out" -czf "$TAR" "$BUNDLE_NAME"
echo "wrote $TAR"
