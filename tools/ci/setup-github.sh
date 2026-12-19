#!/bin/sh
# Install what the CI tiers need on a GitHub Ubuntu 24.04 runner. Not for the development
# machine, which has these in place (CLAUDE.md, design/toolchains.md).
#
# usage: tools/ci/setup-github.sh [--peers] [--ordinary] [--qemu11] [--cross]
#   --ordinary pinned h2spec and aioquic, OpenSSL and HTTP/2 curl (no QEMU build)
#   (always)  host compilers, ninja, cmake, ccache, clang-format, clang-tidy and Valgrind
#   --peers   QEMU x86-64 and OVMF, and the network peers the namespace tests run against
#             (dnsmasq, udhcpd, Avahi, wrk, chrony, ntpsec, curl); /dev/kvm and
#             unprivileged user namespaces opened
#   --qemu11  the pinned QEMU 11.1.4 (decision 0049) built into ~/.local/opt by
#             tools/qemu/build-qemu.sh (the workflow caches that directory), AAVMF, and
#             the AArch64 cross compiler and qemu-user for linux-aarch64
#   --cross   AArch64 headers plus Cortex-M and RV32 compilers: devkitARM from its image
#             into /opt/devkitpro, xPack's riscv-none-elf-gcc into ~/.local/opt/xpack
#             (checked against the sha256 its release publishes)
set -eu
cd "$(dirname "$0")/../.."
peers=0 ordinary=0 qemu11=0 cross=0
for a in "$@"; do
  case "$a" in
    --peers) peers=1 ;;
    --ordinary) ordinary=1 ;;
    --qemu11) qemu11=1 ;;
    --cross) cross=1 ;;
    *) echo "setup-github: unknown option $a" >&2; exit 2 ;;
  esac
done

pkgs="g++-14 clang-20 lld-20 llvm-20 clang-format-20 clang-tidy-20 ninja-build cmake ccache valgrind"
# Host assembly probes also cross-compile through Clang's AArch64 GCC discovery.
pkgs="$pkgs g++-aarch64-linux-gnu python3-numpy git python3-scipy"
[ "$peers" = 1 ] && pkgs="$pkgs qemu-system-x86 ovmf mtools dosfstools dnsmasq tcpdump bind9-dnsutils \
  curl wget chrony udhcpd avahi-daemon avahi-utils wrk iproute2 libbsd0 libssl3t64 libcap2"
[ "$qemu11" = 1 ] && pkgs="$pkgs qemu-efi-aarch64 g++-aarch64-linux-gnu qemu-user \
  libglib2.0-dev libpixman-1-dev libslirp-dev python3-venv flex bison"
[ "$ordinary" = 1 ] && pkgs="$pkgs curl openssl python3-venv"
sudo apt-get update
# shellcheck disable=SC2086
sudo apt-get install -y $pkgs
cmake -P tools/ci/check-python.cmake
sh tools/interop/fetch-hpack.sh
if [ "$ordinary" = 1 ]; then
  sh tools/interop/fetch-ordinary.sh
fi

if [ "$peers" = 1 ]; then
  # ntpsec conflicts with chrony as a package: fetched into build/ instead.
  tools/interop/fetch-ntpsec.sh
  sudo chmod 666 /dev/kvm
  # Ubuntu 24.04 restricts unprivileged user namespaces through AppArmor.
  sudo sysctl -w kernel.apparmor_restrict_unprivileged_userns=0
fi

if [ "$qemu11" = 1 ]; then
  tools/qemu/build-qemu.sh
fi

if [ "$cross" = 1 ]; then
  # devkitARM (decision 0038: GCC 16), from devkitPro's published image. devkitPro
  # publishes no checksums for it; the image's GCC major version is checked instead.
  id=$(docker create devkitpro/devkitarm:latest)
  sudo mkdir -p /opt/devkitpro
  sudo docker cp "$id:/opt/devkitpro/devkitARM" /opt/devkitpro/
  docker rm "$id" >/dev/null
  gcc_version=$(/opt/devkitpro/devkitARM/bin/arm-none-eabi-g++ -dumpversion)
  echo "devkitARM: arm-none-eabi-g++ $gcc_version"
  case "$gcc_version" in
    16.*) ;;
    *) echo "setup-github: devkitARM has GCC $gcc_version, decision 0038 names 16" >&2; exit 1 ;;
  esac
  # xPack riscv-none-elf-gcc 15.2.0-1 (decision 0041).
  v=15.2.0-1
  f=xpack-riscv-none-elf-gcc-$v-linux-x64.tar.gz
  url=https://github.com/xpack-dev-tools/riscv-none-elf-gcc-xpack/releases/download/v$v
  tmp=$(mktemp -d)
  curl -fsSL -o "$tmp/$f" "$url/$f"
  curl -fsSL -o "$tmp/$f.sha" "$url/$f.sha"
  (cd "$tmp" && sha256sum -c "$f.sha")
  mkdir -p "$HOME/.local/opt/xpack"
  tar -xzf "$tmp/$f" -C "$HOME/.local/opt/xpack"
  rm -rf "$tmp"
  "$HOME/.local/opt/xpack/xpack-riscv-none-elf-gcc-$v/bin/riscv-none-elf-g++" --version | head -1
fi
