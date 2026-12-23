# Toolchains and emulators for the non-x86 targets

Per-target detail moved out of `CLAUDE.md` (navigability review 2026-12-11,
recommendation 7), which keeps the host compilers, the x86-64 UEFI build and a pointer to
each section here. Read the section for the target a task builds or boots; the general
rules (the llvm-mos trap, compilers pinned by absolute path) are in `CLAUDE.md`.

## AArch64 UEFI images

Build: `cmake/toolchains/aarch64-freestanding.cmake` compiles for `aarch64-linux-gnu`
with the same host libstdc++ 14 headers as the x86-64 UEFI build, with
`-mno-outline-atomics` (no libgcc `__aarch64_*` helpers). Where x86-64 compiles its ISR
file with `-mgeneral-regs-only`, AArch64 saves the SIMD registers on exception entry
instead.

Boot (decision 0036, preset `qemu-aarch64`): `tools/test-runner/qemu_run.py --arch
aarch64 --image X.img` builds the command (`-machine virt,acpi=off,gic-version=2 -cpu
max`, AAVMF pflash, `-semihosting-config enable=on,target=native`: the image exits with
semihosting, 33 success and 35 failure as on x86). `-cpu max` is needed for FEAT_RNG.
The ESP holds `EFI/BOOT/BOOTAA64.EFI` (`mkesp.sh ... aarch64`). AAVMF grows QEMU's device
tree past its header's original size: read the size from the header.

## AArch64 boards without UEFI (arm64 kernel Images, QEMU 11)

Decisions 0049, 0050; preset `qemu-aarch64-kernel`. QEMU 11.1.4 is built from source in
`~/.local/opt/qemu-11.1.4` (the system QEMU is 8.2, without `raspi4b`). `qemu_run.py
--arch aarch64-kernel --machine raspi3b|raspi4b|virt|xlnx-zcu102 --dtb D --image X.img`
boots an arm64 Image with `-kernel`:
- `--serial 1`: the Pi's mini UART;
- `VTR_QEMU_PREFIX=/usr` runs the system QEMU;
- `--input TEXT --input-after REGEX` types on the console.

The QEMU build has pixman from headers unpacked in `~/.local/opt/pixman-0.42.2-dev`
(decision 0049), so xlnx-zcu102 runs on it too. QEMU makes no device tree for the raspi
and zcu102 machines: ours are `platforms/aarch64-kernel/dts/`, compiled by
`tools/image-builder/dts2dtb.py` (there is no `dtc`). With the MMU off, memory is Device
memory and an unaligned access faults (QEMU 11 enforces it, 8.2 did not): the profile
builds with `-mstrict-align`.

## Cortex-M (the constrained profile)

Decision 0038, `cmake/toolchains/cortex-m33-freestanding.cmake`, preset
`qemu-cortex-m` (QEMU `mps2-an505`, `--arch cortex-m`). The compiler is devkitARM's
`arm-none-eabi-g++` 16.1 in `/opt/devkitpro/devkitARM/bin` (not on PATH), with its own
freestanding libstdc++ headers and libgcc from the `thumb/v6-m/nofp` multilib. The
32-bit rules:
- `uint32_t` is `unsigned long`, so `std::min(size_t, uint32_t)` does not compile;
- there is no `__int128`;
- 64-bit atomics are not lock-free (they fail to link).

Every object built with `-funwind-tables` names `__aeabi_unwind_cpp_pr0` in its index
entries. `vtr::unwind` defines the three EHABI personality routines (its Arm
`src/ehabi_abi.cpp`); the platform runtimes keep weak, panicking ones for an image that
does not link it, so libgcc's unwinder (which needs `abort`) is never linked. Images link with
`--no-merge-exidx-entries`, so the post-link check sees each function's own entry.

## RV32 (the RP2350's Hazard3 cores)

Decision 0041, `cmake/toolchains/riscv32-freestanding.cmake`, preset `qemu-riscv32` (QEMU
riscv32 `virt`, `--arch riscv32`; `--machine sifive_u` for its flash test). The compiler
is xPack's `riscv-none-elf-g++` 15.2 in
`~/.local/opt/xpack/xpack-riscv-none-elf-gcc-15.2.0-1/bin` (not on PATH; Ubuntu's
`riscv64-unknown-elf-gcc` has no libstdc++), with libgcc from the `rv32imc` multilib. The
same 32-bit rules as Cortex-M apply. clang-tidy needs `--target=riscv32-unknown-elf`
(`check.py` adds it). Images link with `ld.lld-20`
(`-fuse-ld=lld -B/usr/lib/llvm-20/bin/`): the bare-metal GNU ld has no `--eh-frame-hdr`,
and the unwinder needs the sorted search table (decision 0096).

## The network namespace lab

`tools/netns/m1_lab.py` does all of this; the `debug-network` skill covers its use and
the traps. By hand, network tests run without root in `unshare -Urn`:
- create `tap0`, add an address and `ip route add 224.0.0.0/4 dev tap0` (needed for
  mDNS);
- run dnsmasq with `--user=root --group=root --port=0 --conf-file=/dev/null` and
  `LD_PRELOAD` of the `tools/netns/nosetgroups.c` shim (setgroups is denied in the
  namespace);
- attach QEMU with `-netdev tap,ifname=tap0,script=no,downscript=no`; the tap has no
  carrier until QEMU attaches;
- use `tcpdump -Z root` inside the namespace.

`dig -p 5353 @224.0.0.251 <name>.local` does not work (dig connects its socket to the
group, so the responder's unicast reply is dropped): query from an unconnected socket (as
`examples/web-app/tests/m1_test.py` does) or use `dig -p 5353 @<responder address>`. The
host runs avahi-daemon on port 5353, so mDNS tests belong in a namespace.
