---
paths:
  - "cmake/toolchains/**"
  - "tools/image-builder/**"
  - "tools/test-runner/**"
  - "tools/qemu/**"
  - "platforms/**"
  - "hal/uefi/**"
  - "hal/x86_64/**"
  - "hal/aarch64/**"
  - "hal/cortex_m/**"
  - "hal/riscv/**"
---

# Toolchains, images and QEMU

The host compilers are in `CLAUDE.md` ("Toolchain"). `design/toolchains.md` has a section
per non-x86 target: read the one you build or boot. GCC TSan binaries run under `setarch
-R` (high ASLR entropy); clang-20 TSan runs as is.

## x86-64 UEFI images

UEFI builds (decision 0006): compile for `x86_64-linux-gnu` with `-ffreestanding` and the
host libstdc++ 14 headers, link a static PIE with `ld.lld-20` and
`tools/image-builder/uefi.ld`, convert with `tools/image-builder/elf2efi.py`, and build
the ESP with `tools/image-builder/mkesp.sh`. The Windows triple cannot use libstdc++
headers. Firmware entry points and calls need `__attribute__((ms_abi))`. Native code has
no compiler-rt: avoid 128-bit division (`__udivti3`). Clang rejects libstdc++ headers
under `-mgeneral-regs-only`, so the ISR file includes none.

Every UEFI image links with `-z dead-reloc-in-nonalloc=.debug_*=0xffffffffffffffff`
(`cmake/vtr-native.cmake`): without it the debug ranges of functions the linker dropped
sit at address 0, over the image's first function, and `llvm-symbolizer` names that
function from another file (the image's name table classes and `symbolize.py` read them).
It is part of every image's build id.

A change that reads or rewrites an image (its name table, a step in
`tools/image-builder/`) runs that step on an already-built image first, before the design
is built out: what an image holds (debug ranges, ccache objects naming another worktree's
files) shows only there. A change under `tools/image-builder/` rebuilds every image's
table, so it runs `hello_web_qemu` on kvm-x86_64 and qemu-aarch64 before the report.

## QEMU

Every QEMU run uses the build in `~/.local/opt/qemu-11.1.4` (decision 0049, built by
`tools/qemu/build-qemu.sh`), never the distribution's 8.2 on PATH (the owner,
2026-12-13). In code, take the binary from `qemu_run.qemu_binary('qemu-system-<arch>')`
(`VTR_QEMU_PREFIX` names another build; `tools/tests/test_qemu_binary.py` refuses a bare
`qemu-system-*` command). By hand, type the full path.

Boot by hand (`tools/check.py test -p kvm-x86_64 ...` and `qemu_run.py` do this for tests):

```sh
~/.local/opt/qemu-11.1.4/bin/qemu-system-x86_64 -machine q35,accel=kvm -cpu host -m 256 -display none -serial stdio \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -drive if=pflash,format=raw,file=<copy of OVMF_VARS_4M.fd> -drive format=raw,file=esp.img \
  -device isa-debug-exit,iobase=0xf4,iosize=0x04
```

Writing value `v` to port 0xf4 exits QEMU with status `(v << 1) | 1`; tests use this.

## Other targets

Each has a section of `design/toolchains.md`:

- **AArch64 UEFI** (`qemu-aarch64`): build flags, `qemu_run.py --arch aarch64`,
  semihosting exit codes, the ESP name, AAVMF's grown device tree. Test timeouts are three
  times the x86 ones (TCG).
- **AArch64 kernel boards** (`qemu-aarch64-kernel`): QEMU 11.1.4 in `~/.local/opt`,
  raspi3b/4b, virt, zcu102, our `dts/` and `dts2dtb.py`, `-mstrict-align`.
- **Cortex-M** (`qemu-cortex-m`): devkitARM's `arm-none-eabi-g++` 16.1, not on PATH;
  32-bit rules (`uint32_t` is `unsigned long`, no `__int128`, 64-bit atomics). GCC on
  Arm saves no callee-saved registers in a function that is `[[noreturn]]` and nothrow
  (`noexcept`, or a TU built without `-fexceptions`), which breaks unwinding through it.
  A function an exception propagates through is never declared both, and its TU gets
  `-fexceptions`. Checked: `check.py lint`'s `noreturn-nothrow` (in `unwind` and
  `cxxabi`; `// NOLINT(noreturn-nothrow)` marks one no exception leaves) and
  `cortex_m_propagating_saves` (`tools/footprint/propagating_saves.py` on the image).
- **RV32** (`qemu-riscv32`): xPack's `riscv-none-elf-g++` 15.2 in `~/.local/opt`, not on
  PATH; the Cortex-M rules; clang-tidy's `--target`.
- **Network namespace lab**: `tools/netns/m1_lab.py` and the `debug-network` skill; the
  manual recipe (`unshare -Urn`, tap, dnsmasq shim, mDNS traps) is in the design note.

## Freestanding runtime

A freestanding link error (`undefined symbol: memchr`) means the platform runtime lacks a
function a library needs: add it to `platforms/uefi-common/src/runtime.cpp`.
`freestanding_link_probe` catches these per library.

Never define `memcmp` inline in a forced header over `__builtin_memcmp`: Clang makes that
builtin a call of `memcmp`, so the function calls itself, and the comparisons are deleted
without a warning (hello_web 120 KB smaller, and a panic at boot). `-fbuiltin` after
`-ffreestanding` does nothing in Clang; hot code spells `__builtin_memcpy` (`code.md`),
and `plan/phase-12k-review-speed-findings.md`, item 3, has what the other ways cost.
