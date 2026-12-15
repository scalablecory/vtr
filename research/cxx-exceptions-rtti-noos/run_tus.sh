#!/bin/sh
# The translation-unit measurements of research/cxx-exceptions-rtti-noos.md: each TU of a
# configured no-OS preset compiled four ways (measure_tu.py). Needs the presets configured
# in B (default: the main checkout's build/); it compiles single objects, no tree build.
set -e
B=${B:-$(dirname "$(git -C "$(dirname "$0")" rev-parse --path-format=absolute --git-common-dir)")/build}
M="python3 $(dirname "$0")/measure_tu.py"
for p in kvm-x86_64 qemu-aarch64 qemu-aarch64-kernel qemu-cortex-m qemu-riscv32; do
  for tu in tcp/src/tcp_input http/src/parser; do
    echo "== $p $tu"; $M "$B/$p" "$tu" --show-undefined
  done
done
echo "== kvm-x86_64 web-app/uefi (M1 composition)"; $M "$B/kvm-x86_64" web-app/uefi --show-undefined
echo "== qemu-aarch64 web-app/uefi"; $M "$B/qemu-aarch64" web-app/uefi --show-undefined
echo "== qemu-aarch64-kernel web-app/kernel"; $M "$B/qemu-aarch64-kernel" web-app/kernel --show-undefined
echo "== qemu-cortex-m constrained_demo"; $M "$B/qemu-cortex-m" constrained_demo --show-undefined
echo "== qemu-riscv32 constrained_demo"; $M "$B/qemu-riscv32" constrained_demo --show-undefined
