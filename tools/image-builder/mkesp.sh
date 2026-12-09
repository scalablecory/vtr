#!/bin/sh
# Build a FAT EFI system partition image holding one application as the removable-media
# boot file: EFI/BOOT/BOOTX64.EFI, or BOOTAA64.EFI when the third argument is aarch64.
# usage: mkesp.sh app.efi esp.img [x86_64|aarch64]
set -eu
efi=$1; img=$2; arch=${3:-x86_64}
case "$arch" in
  x86_64) name=BOOTX64.EFI ;;
  aarch64) name=BOOTAA64.EFI ;;
  *) echo "mkesp.sh: unknown architecture $arch" >&2; exit 2 ;;
esac
rm -f "$img"
mkfs.fat -C -n VTR "$img" 8192 >/dev/null
mmd -i "$img" ::/EFI ::/EFI/BOOT
mcopy -i "$img" "$efi" ::/EFI/BOOT/$name
