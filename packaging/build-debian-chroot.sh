#!/bin/bash
# Create or reuse a Debian 13 chroot and build packages inside it.
# Useful when the host is not Debian 13.
#
#   sudo packaging/build-debian-chroot.sh amd64
#   sudo packaging/build-debian-chroot.sh arm64
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=common.sh
. "$HERE/common.sh"

ROOT=$(dcw_root)
DEB_ARCH=${1:-}
if [ "$DEB_ARCH" != "amd64" ] && [ "$DEB_ARCH" != "arm64" ]; then
  echo "usage: $0 amd64|arm64" >&2
  exit 2
fi

CHROOT=${DCW_CHROOT_DIR:-"/opt/dcw-chroot-$DEB_ARCH"}
MIRROR=${DCW_DEBIAN_MIRROR:-"http://deb.debian.org/debian"}
LLAMA_VERSION=$(tr -d '[:space:]' < "$HERE/llama-cpp.version")
HOST_LLAMA=${DCW_LLAMA_DIR:-}

if [ "$(id -u)" -ne 0 ]; then
  echo "run as root: sudo $0 $DEB_ARCH" >&2
  exit 1
fi

need() { command -v "$1" >/dev/null 2>&1 || { echo "missing $1" >&2; exit 1; }; }
need debootstrap

if [ ! -d "$CHROOT/etc" ]; then
  echo "==> Creating Debian 13 ($DEB_ARCH) chroot at $CHROOT"
  if [ "$DEB_ARCH" = "arm64" ] && [ "$(uname -m)" != "aarch64" ]; then
    debootstrap --arch=arm64 --foreign --variant=minbase trixie "$CHROOT" "$MIRROR"
    if [ -x /usr/bin/qemu-aarch64-static ]; then
      cp /usr/bin/qemu-aarch64-static "$CHROOT/usr/bin/"
    fi
    chroot "$CHROOT" /debootstrap/debootstrap --second-stage
  else
    debootstrap --arch="$DEB_ARCH" --variant=minbase trixie "$CHROOT" "$MIRROR"
  fi
fi

mountpoint -q "$CHROOT/proc" || mount -t proc proc "$CHROOT/proc"
mountpoint -q "$CHROOT/sys" || mount -t sysfs sys "$CHROOT/sys"
mountpoint -q "$CHROOT/dev" || mount --bind /dev "$CHROOT/dev"
cp /etc/resolv.conf "$CHROOT/etc/resolv.conf"

mkdir -p "$CHROOT/src" "$CHROOT/llama.cpp" "$CHROOT/dist"
mountpoint -q "$CHROOT/src" || mount --bind "$ROOT" "$CHROOT/src"

if [ -z "$HOST_LLAMA" ]; then
  if [ -d "$ROOT/../llama.cpp" ]; then
    HOST_LLAMA="$ROOT/../llama.cpp"
  elif [ -d /opt/src/llama.cpp ]; then
    HOST_LLAMA=/opt/src/llama.cpp
  fi
fi
if [ -z "$HOST_LLAMA" ] || [ ! -f "$HOST_LLAMA/CMakeLists.txt" ]; then
  echo "==> Cloning llama.cpp $LLAMA_VERSION"
  HOST_LLAMA="/opt/src/llama.cpp"
  mkdir -p /opt/src
  if [ ! -d "$HOST_LLAMA/.git" ]; then
    git clone --depth 1 --branch "$LLAMA_VERSION" https://github.com/ggml-org/llama.cpp "$HOST_LLAMA"
  fi
fi
mountpoint -q "$CHROOT/llama.cpp" || mount --bind "$HOST_LLAMA" "$CHROOT/llama.cpp"

echo "==> Installing build packages in the chroot"
chroot "$CHROOT" bash -lc '
  export DEBIAN_FRONTEND=noninteractive
  apt-get update
  apt-get install -y --no-install-recommends \
    build-essential cmake git ca-certificates pkg-config \
    libsqlite3-dev libasound2-dev libhamlib-dev \
    dpkg-dev fakeroot file squashfs-tools wget curl xz-utils \
    python3 rsync patchelf
'

echo "==> Building packages in the chroot"
chroot "$CHROOT" bash -lc '
  set -e
  export DCW_LLAMA_DIR=/llama.cpp
  export DCW_DIST_DIR=/src/dist
  cd /src
  packaging/build.sh --llama /llama.cpp
'

echo "Packages for $DEB_ARCH are in $ROOT/dist"
ls -lh "$ROOT/dist"
