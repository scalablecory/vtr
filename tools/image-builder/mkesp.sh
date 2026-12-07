#!/bin/sh
# Build a FAT EFI system partition image holding one application as EFI/BOOT/BOOTX64.EFI.
# usage: mkesp.sh app.efi esp.img
set -eu
efi=$1; img=$2
rm -f "$img"
mkfs.fat -C -n VTR "$img" 8192 >/dev/null
mmd -i "$img" ::/EFI ::/EFI/BOOT
mcopy -i "$img" "$efi" ::/EFI/BOOT/BOOTX64.EFI
