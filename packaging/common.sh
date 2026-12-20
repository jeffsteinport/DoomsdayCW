# Shared helpers for DoomsdayCW packaging scripts.
# shellcheck shell=bash

dcw_root() {
  local here
  here=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
  printf '%s\n' "$here"
}

dcw_version() {
  local root=$1
  sed -n 's/^project(DoomsdayCW VERSION \([^ ]*\).*/\1/p' "$root/CMakeLists.txt" | head -n1
}

dcw_deb_arch() {
  dpkg --print-architecture
}

dcw_appimage_arch() {
  case "$(uname -m)" in
    x86_64|amd64) printf 'x86_64\n' ;;
    aarch64|arm64) printf 'aarch64\n' ;;
    *) uname -m ;;
  esac
}

dcw_nproc() {
  if command -v nproc >/dev/null 2>&1; then
    nproc
  else
    echo 2
  fi
}
