# 0041: The RV32 constrained profile (the RP2350's Hazard3 cores)

- Status: auto-accepted (decided on the ad-hoc branch `rp2350-riscv` under the owner's
  delegation, 2026-12-10: "add to supported hardware: the RP2350's RISCV cores")
- Date: 2026-12-10
- Phase: ad hoc (overlaps phase 15b's RP2350 item, phase 15's until 2026-12-17)
- Governs: `hal/riscv/`, `platforms/riscv32-virt/`, `tools/check.py`, `tools/ci.sh`,
  `tools/ci/setup-github.sh`, `tools/test-runner/`, `tools/test-runner/qemu_run.py`

## Context
The RP2350 has two Arm Cortex-M33 cores and two Hazard3 RISC-V cores; the boot image
picks the architecture. The roadmap's RP2350 item (phase 15) covers only the Cortex-M33
side, through the constrained profile of decision 0038 (`qemu-cortex-m`). The owner asked
for the RISC-V cores too. The owner's rule is QEMU first and hardware last, so the profile
must be brought up and tested on QEMU before the chip.

Hazard3 on the RP2350 (datasheet 3.8.1) implements RV32IMAC with Zicsr, Zifencei, Zba,
Zbb, Zbs, Zbkb, Zcb and Zcmp. It runs in machine and user modes, has PMP, and has no
floating point. Its timer is the SIO's `mtime`, and its external interrupts come through
the custom Xh3irq CSRs, not a PLIC. QEMU 8.2 has no Hazard3 or RP2350 model. Its riscv32
`virt` board takes a CPU with those extensions (`-cpu rv32,zba=true,...,f=false,d=false`),
a CLINT (`mtime`, `mtimecmp`, `msip`), an NS16550 UART and a PLIC.

The development machine had no RISC-V C++ toolchain with standard headers. Ubuntu's
`riscv64-unknown-elf-gcc` 13.2 ships no libstdc++. Clang 20 cannot use the host's
libstdc++ for a 32-bit target (the glibc headers assume the host), as 0038 found for Arm.

## Alternatives
1. **Toolchain:**
   - (a) xPack `riscv-none-elf-gcc` 15.2, a GCC with freestanding libstdc++ headers, newlib
     headers and rv32 multilibs, installed per user (the owner's go-ahead, 2026-12-10).
   - (b) Clang 20 with devkitARM's freestanding libstdc++ 16 and newlib headers. They
     compile, but they are an Arm toolchain's headers used for RISC-V.
   - (c) Build libc++ for riscv32: a large build to maintain for one profile (0038's
     option 1).
2. **Board on QEMU:**
   - (a) `virt` with the Hazard3 ISA. Its CPU, PMP, machine timer and software interrupt
     are what Hazard3 has. Its UART, interrupt controller and boot differ from the chip.
   - (b) `sifive_e` (the E31 core) is a fixed core with a different ISA and memory map,
     and is no closer to the RP2350.
3. **Interrupt lines:** the run loop's sink needs lines that software can raise, as the
   Cortex-M profile raises its own through the NVIC's STIR.
   - (a) The machine software interrupt and a pending word. It is standard RISC-V, and
     both QEMU and the RP2350 have it.
   - (b) PLIC sources, which software cannot make pending on QEMU, and which the RP2350
     does not have.
4. **Stack overflow:**
   - (a) A locked PMP entry with no permissions below the stack. Machine mode honours
     locked entries; Hazard3 and QEMU both have PMP.
   - (b) A stack canary checked by software: late and partial.

## Decision
1(a), 2(a), 3(a) and 4(a):

- **Toolchain:** `cmake/toolchains/riscv32-freestanding.cmake` uses the GCC at
  `VTR_RISCV_NONE_ELF` (default `~/.local/opt/xpack/xpack-riscv-none-elf-gcc-15.2.0-1`)
  with `-march=rv32imac_zicsr_zifencei_zba_zbb_zbs_zbkb_zcb_zcmp -mabi=ilp32
  -mcmodel=medany`. libgcc comes from the rv32imc multilib, the closest one the toolchain
  has, whose code runs unchanged on the larger ISA. xPack GCC is a third-party dev tool:
  only its compiler, its headers and libgcc's integer and soft-float helpers are used, as
  with devkitARM in 0038.
- **Preset and platform:** `qemu-riscv32` builds `hal/riscv` (the machine) and
  `platforms/riscv32-virt` (the composition root) for QEMU's `virt` with the Hazard3 ISA
  (`tools/test-runner/qemu_run.py --arch riscv32`). RAM is limited to 512 KiB, within
  the RP2350's 520 KiB. The tests are those of the Cortex-M profile: the constrained
  demo, stack overflow, frame exhaustion, a runtime benchmark, a footprint gate and the
  freestanding link probe.
- **0038's rules apply unchanged**, and its feature-probe matrix gains this column
  (verified 2026-12-10 by the freestanding probe and link probe on `qemu-riscv32`):

| Header / facility | RV32 (GCC 15.2, libstdc++ 15 freestanding) |
|---|---|
| `<cstdint>`, `<cstddef>`, `<limits>`, `<type_traits>`, `<concepts>`, `<utility>` | yes |
| `<coroutine>` | yes |
| `<expected>`, `<optional>`, `<span>`, `<array>`, `<string_view>` | yes |
| `<atomic>`, `<bit>`, `<new>` (placement) | yes; 32-bit atomics inline (A extension); 64-bit ones are not lock-free and are not linked |
| `<algorithm>` (non-allocating) | yes |
| `<cstring>` | declarations; the platform defines the functions |
| `unsigned __int128` | no: `tick_scale` uses its 32-bit-half product |

## Consequences
- A fourth native toolchain to keep working. `ci.sh all` builds and tests `qemu-riscv32`
  and fails on a machine without the toolchain. clang-tidy checks `hal/riscv/src` against
  the cross compile database, with `--target=riscv32-unknown-elf` added, because Clang does
  not take the target from a `riscv-none-elf` driver's name.
- The machine layer is written against standard RISC-V (privileged architecture 1.12:
  `mtvec`, `mscratch`, `mie`, PMP, `mtime`/`mtimecmp`, `msip`). The RP2350-specific parts
  are listed in `hal/riscv/README.md` for phase 15: the SIO timer and soft-IRQ register
  layouts, Xh3irq, the PL011 console, the `IMAGE_DEF` boot block, and XIP flash at
  0x10000000. None of them is modelled here.
- Device interrupts go through the PLIC on QEMU (`plic.hpp`, 2026-12-10); Xh3irq on the
  chip waits for a CSR model in phase 13b.
- QEMU's rv32 CPU has extensions Hazard3 lacks (it cannot disable all of them). The
  images are compiled for Hazard3's ISA alone, so they do not use the extras, but QEMU
  would not fault if a hand-written instruction did.
- Revisit when QEMU models the RP2350, or when a Clang-compatible RV32 libc++ or
  libstdc++ is available.

## Evidence
- 2026-12-10: `riscv-none-elf-g++` 15.2 compiles `tests/freestanding/probe.cpp`'s headers
  for the Hazard3 ISA; `freestanding_link_probe` links every portable library and driver
  against the platform runtime and boots (`freestanding_link_probe_qemu`).
- The demo image uses Zcmp (`cm.push` 52 times, `cm.popret` 40), Zba (`sh2add`) and Zbb
  (`zext.h`, `maxu`, `ctz`, ...), and QEMU runs them.
- `rv_constrained_qemu`, `rv_overflow_qemu`, `rv_frames_qemu` and
  `rv_runtime_bench_qemu` pass. Mutations of the guard, the software interrupt's clear
  and the idle wait's sleep and deadline are killed (`hal/riscv/README.md`). The review
  of 2026-12-10 found the idle wait's mask, the guard's extent and its load fault
  untested (RV-3, RV-4, RV-6); each has a test now, its mutation killed.
