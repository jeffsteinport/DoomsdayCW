#!/bin/bash
# Build DoomsdayCW packages for the current machine.
# Run this on Debian 13 (trixie) amd64 or arm64.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=common.sh
. "$HERE/common.sh"

ROOT=$(dcw_root)
VERSION=$(dcw_version "$ROOT")
ARCH=$(dcw_deb_arch)
OUT_DIR=${DCW_DIST_DIR:-"$ROOT/dist"}
LLAMA_VERSION=$(tr -d '[:space:]' < "$HERE/llama-cpp.version")
LLAMA_DIR=${DCW_LLAMA_DIR:-}

usage() {
  cat <<EOF
Build DoomsdayCW $VERSION packages.

Usage: packaging/build.sh [--llama DIR] [--model FILE] [--skip-tests]

Environment:
  DCW_LLAMA_DIR     llama.cpp source checkout (default: ../llama.cpp or ./llama.cpp)
  DCW_MODEL_FILE    optional GGUF file to put in the offline bundle
  DCW_DIST_DIR      output directory (default: dist/)

This builds:
  dist/doomsdaycw_${VERSION}_<deb-arch>.deb
  dist/doomsdaycw-${VERSION}-<appimage-arch>.AppImage
  dist/doomsdaycw-${VERSION}-offline-<deb-arch>.tar.gz
EOF
}

SKIP_TESTS=0
while [ $# -gt 0 ]; do
  case "$1" in
    --llama) LLAMA_DIR=$2; shift 2 ;;
    --model) export DCW_MODEL_FILE=$2; shift 2 ;;
    --skip-tests) SKIP_TESTS=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "unknown option $1" >&2; usage; exit 2 ;;
  esac
done

if [ -z "$LLAMA_DIR" ]; then
  if [ -d "$ROOT/llama.cpp" ]; then
    LLAMA_DIR="$ROOT/llama.cpp"
  elif [ -d "$ROOT/../llama.cpp" ]; then
    LLAMA_DIR="$ROOT/../llama.cpp"
  fi
fi
if [ -z "$LLAMA_DIR" ] || [ ! -f "$LLAMA_DIR/CMakeLists.txt" ]; then
  echo "llama.cpp source not found. Clone the pinned version:" >&2
  echo "  git clone --depth 1 --branch $LLAMA_VERSION https://github.com/ggml-org/llama.cpp" >&2
  echo "Then re-run with --llama /path/to/llama.cpp" >&2
  exit 1
fi
export DCW_LLAMA_DIR=$LLAMA_DIR

need() {
  command -v "$1" >/dev/null 2>&1 || {
    echo "missing build tool: $1" >&2
    exit 1
  }
}
need cmake
need g++
need dpkg-deb
need dpkg-shlibdeps
need mksquashfs
need curl
need tar

mkdir -p "$OUT_DIR"

echo "==> Building Debian package"
"$HERE/build-deb.sh"

if [ "$SKIP_TESTS" -eq 0 ]; then
  echo "==> Running the test suite"
  ctest --test-dir "${DCW_BUILD_DIR:-"$ROOT/build-pkg-$ARCH"}" --output-on-failure
fi

echo "==> Building AppImage"
"$HERE/build-appimage.sh"

echo "==> Building offline bundle"
"$HERE/build-offline-bundle.sh"

echo "==> Checksums"
(cd "$OUT_DIR" && sha256sum doomsdaycw_"${VERSION}"_*.deb doomsdaycw-"${VERSION}"-*.AppImage \
  doomsdaycw-"${VERSION}"-offline-*.tar.gz 2>/dev/null | tee SHA256SUMS)

echo "Packages are in $OUT_DIR"
ls -lh "$OUT_DIR"
