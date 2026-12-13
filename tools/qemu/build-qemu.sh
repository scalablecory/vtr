#!/bin/sh
# Build the pinned QEMU (decision 0049) from its release tarball and install it into
# ~/.local/opt/qemu-<version>, where tools/test-runner/qemu_run.py looks for it. Used by
# the CI workflow (which caches the result) and on a new development machine.
#
# The tarball is checked against the sha256 recorded in decision 0049 (whose GPG
# signature was verified when the version was chosen). Needs ninja, a C compiler, Python,
# glib, pixman and slirp development files (on Ubuntu: libglib2.0-dev libpixman-1-dev
# libslirp-dev; the development machine has pixman's headers in the user directory
# instead, decision 0049's amendment: set PKG_CONFIG_PATH to them).
#
# usage: tools/qemu/build-qemu.sh            build and install, if not installed already
# Environment: VTR_QEMU_PREFIX (install prefix), VTR_QEMU_SRC (source directory),
# JOBS (parallel jobs; the build runs at nice 19 so other work keeps the machine).
set -eu
VER=11.1.4
SHA256=2ec793f6eb71425797906837e05f7539df2ba580810d5bcfcbb06f2dc9b07458
TARGETS=aarch64-softmmu,arm-softmmu,x86_64-softmmu,riscv32-softmmu
PREFIX=${VTR_QEMU_PREFIX:-$HOME/.local/opt/qemu-$VER}
SRC=${VTR_QEMU_SRC:-$HOME/.local/src/qemu-$VER}

installed=1
for t in aarch64 arm x86_64 riscv32; do
  [ -x "$PREFIX/bin/qemu-system-$t" ] || installed=0
done
if [ "$installed" = 1 ]; then
  echo "build-qemu: $("$PREFIX/bin/qemu-system-aarch64" --version | head -1) in $PREFIX"
  exit 0
fi

if [ ! -f "$SRC/configure" ]; then
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  curl -fsSL -o "$tmp/qemu.tar.xz" "https://download.qemu.org/qemu-$VER.tar.xz"
  echo "$SHA256  $tmp/qemu.tar.xz" | sha256sum -c -
  mkdir -p "$(dirname "$SRC")"
  tar -xJf "$tmp/qemu.tar.xz" -C "$(dirname "$SRC")"
fi

cd "$SRC"
mkdir -p build
cd build
if [ ! -f build.ninja ]; then
  ../configure --prefix="$PREFIX" --target-list="$TARGETS" --disable-docs --disable-werror \
    --enable-slirp --enable-pixman
fi
nice -n 19 ninja -j"${JOBS:-$(nproc)}"
ninja install
echo "build-qemu: $("$PREFIX/bin/qemu-system-aarch64" --version | head -1) in $PREFIX"
