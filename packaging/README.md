# Packaging DoomsdayCW

These scripts rebuild the Debian packages, AppImages and offline install
bundles. They are meant to run on Debian 13 (trixie), which is also the
base of current 64-bit Raspberry Pi OS.

## What you need on the build machine

```sh
sudo apt install build-essential cmake libsqlite3-dev libasound2-dev \
    libhamlib-dev dpkg-dev squashfs-tools curl xz-utils patchelf
git clone --depth 1 --branch v1.2.0 https://github.com/ggml-org/llama.cpp
```

The llama.cpp tag is recorded in `packaging/llama-cpp.version`.

## Build

```sh
packaging/build.sh --llama "$PWD/llama.cpp"
```

If a GGUF model file is available, pass it so the offline bundle can
include it:

```sh
packaging/build.sh --llama "$PWD/llama.cpp" \
    --model models/qwen2.5-0.5b-instruct-q4_k_m.gguf
```

The station works fully without that file. The plain-English reading of
decoded CW comes from the fixed abbreviation table.

Outputs go to `dist/`:

- `doomsdaycw_0.5.1_amd64.deb` or `doomsdaycw_0.5.1_arm64.deb`
- `doomsdaycw-0.5.1-x86_64.AppImage` or `doomsdaycw-0.5.1-aarch64.AppImage`
- `doomsdaycw-0.5.1-offline-amd64.tar.gz` or `doomsdaycw-0.5.1-offline-arm64.tar.gz`

## Build from another Linux host

If the host is not Debian 13, build inside a chroot:

```sh
sudo apt install debootstrap debian-archive-keyring qemu-user-static
sudo packaging/build-debian-chroot.sh amd64
sudo packaging/build-debian-chroot.sh arm64
```

The arm64 chroot uses qemu when the host is x86_64.

## What the packages contain

- `dcw-gen`, `dcw-decode`, `dcw-station` (web UI embedded) and `dcw-rig`
- documentation, man pages, an example config, and an example systemd unit
- an empty models directory; a model file is optional

The systemd example is installed as documentation. It is not enabled, and
it does not turn sending on.

## Offline bundle

The tarball holds the `.deb`, the runtime library packages the program
needs, an install script, and the AppImage when it was built. On a
machine with no internet:

```sh
tar -xzf doomsdaycw-0.5.1-offline-amd64.tar.gz
cd doomsdaycw-0.5.1-offline-amd64
sudo ./install.sh
```
