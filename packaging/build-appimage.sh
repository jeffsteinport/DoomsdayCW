#!/bin/bash
# Build an AppImage for the current architecture.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=common.sh
. "$HERE/common.sh"

ROOT=$(dcw_root)
VERSION=$(dcw_version "$ROOT")
ARCH=$(dcw_deb_arch)
APP_ARCH=$(dcw_appimage_arch)
BUILD_DIR=${DCW_BUILD_DIR:-"$ROOT/build-pkg-$ARCH"}
APPDIR="$ROOT/packaging/out/AppDir-$APP_ARCH"
OUT_DIR=${DCW_DIST_DIR:-"$ROOT/dist"}
RUNTIME_DIR=${DCW_APPIMAGE_RUNTIME_DIR:-"$ROOT/packaging/out/runtime"}

if [ ! -x "$BUILD_DIR/dcw-station" ]; then
  echo "Build the programs first (packaging/build-deb.sh or cmake)." >&2
  exit 1
fi

rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr" "$OUT_DIR" "$RUNTIME_DIR"
DESTDIR="$APPDIR" cmake --install "$BUILD_DIR"
# cmake --install with prefix /usr puts files in AppDir/usr
install -d "$APPDIR/usr/share/doomsdaycw/models"
install -m 644 "$HERE/models.README" "$APPDIR/usr/share/doomsdaycw/models/README"
install -m 644 "$ROOT/LICENSE" "$APPDIR/usr/share/doc/doomsdaycw/LICENSE"
install -m 755 "$HERE/AppRun" "$APPDIR/AppRun"
install -m 644 "$HERE/doomsdaycw.desktop" "$APPDIR/doomsdaycw.desktop"
install -d "$APPDIR/usr/share/applications"
install -m 644 "$HERE/doomsdaycw.desktop" "$APPDIR/usr/share/applications/doomsdaycw.desktop"
install -d "$APPDIR/usr/share/icons/hicolor/128x128/apps"
install -m 644 "$HERE/icons/doomsdaycw.png" "$APPDIR/doomsdaycw.png"
install -m 644 "$HERE/icons/doomsdaycw.png" "$APPDIR/.DirIcon"
install -m 644 "$HERE/icons/doomsdaycw.png" "$APPDIR/usr/share/icons/hicolor/128x128/apps/doomsdaycw.png"

# Bundle shared libraries the programs need, except the C library and loader.
# Those stay with the host so the AppImage can start on Debian.
is_excluded() {
  local base=$1
  case "$base" in
    linux-vdso.so.*|ld-linux*.so.*|ld-linux-*.so.*|libc.so.*|libm.so.*|libdl.so.*|\
    libpthread.so.*|librt.so.*|libresolv.so.*|libanl.so.*|libutil.so.*|libBrokenLocale.so.*|\
    libnss_*.so.*)
      return 0
      ;;
  esac
  return 1
}

copy_lib() {
  local src=$1
  local base dest
  base=$(basename "$src")
  dest="$APPDIR/usr/lib/$base"
  if [ -e "$dest" ]; then
    return 0
  fi
  mkdir -p "$APPDIR/usr/lib"
  cp -L "$src" "$dest"
  chmod 644 "$dest"
}

collect_libs() {
  local file=$1
  local lib path
  # ldd prints "name => /path" or "/path"
  while read -r lib; do
    [ -n "$lib" ] || continue
    path=$lib
    if is_excluded "$(basename "$path")"; then
      continue
    fi
    if [ -f "$path" ]; then
      copy_lib "$path"
      collect_libs "$path"
    fi
  done < <(ldd "$file" | awk '/=>/ {print $3} /^\// {print $1}' | grep -E '^/' || true)
}

mkdir -p "$APPDIR/usr/lib"
for prog in dcw-gen dcw-decode dcw-station dcw-rig; do
  collect_libs "$APPDIR/usr/bin/$prog"
done
# Hamlib and ALSA may load extra plugins later; copy their usual companions if present.
for extra in /usr/lib/*/libhamlib.so.* /usr/lib/libhamlib.so.* \
             /usr/lib/*/libasound.so.* /usr/lib/libasound.so.*; do
  [ -e "$extra" ] || continue
  collect_libs "$extra"
done

# ALSA configuration data, if the host package is installed.
if [ -d /usr/share/alsa ]; then
  mkdir -p "$APPDIR/usr/share"
  cp -a /usr/share/alsa "$APPDIR/usr/share/"
fi

# Patch RPATH so bundled libraries are preferred.
if command -v patchelf >/dev/null 2>&1; then
  for f in "$APPDIR/usr/bin/"* "$APPDIR/usr/lib/"*; do
    [ -f "$f" ] || continue
    patchelf --set-rpath '$ORIGIN/../lib:$ORIGIN' "$f" 2>/dev/null || true
  done
fi

RUNTIME="$RUNTIME_DIR/runtime-$APP_ARCH"
if [ ! -f "$RUNTIME" ]; then
  echo "Downloading AppImage runtime for $APP_ARCH (build machine only)..."
  curl -fsSL -o "$RUNTIME" \
    "https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-$APP_ARCH"
fi

SQUASH="$ROOT/packaging/out/doomsdaycw-$APP_ARCH.squashfs"
rm -f "$SQUASH"
# gzip is the compression the AppImage runtime can always read.
mksquashfs "$APPDIR" "$SQUASH" -root-owned -noappend -comp gzip -quiet

APPIMAGE="$OUT_DIR/doomsdaycw-${VERSION}-${APP_ARCH}.AppImage"
cat "$RUNTIME" "$SQUASH" > "$APPIMAGE"
chmod 755 "$APPIMAGE"
echo "wrote $APPIMAGE"
