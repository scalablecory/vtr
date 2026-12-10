# rp2350-riscv: the RP2350's RISC-V cores

- Status: active
- Started: 2026-12-10, from f8ee796
- Worktree: ~/.worktrees/vtr/rp2350-riscv

## Request
2026-12-10, the owner: "in a worktree, add to supported hardware: the RP2350's RISCV
cores".

## Scope
The RP2350 has two Arm Cortex-M33 cores and two Hazard3 RISC-V cores (RV32IMAC with
Zicsr, Zifencei, Zba, Zbb, Zbs, Zbkb, Zcb, Zcmp; machine and user modes; the Xh3irq
interrupt controller extension instead of a PLIC; a 64-bit `mtime` in SIO). The roadmap
names the RP2350 (README's microcontroller row, `platforms/README.md`, phase 15's
"RP2350: the phase 8 constrained profile on the real chip") but only through the
Cortex-M33 profile (`qemu-cortex-m`, decision 0038).

Per the owner's direction (hardware last, QEMU first), the branch will:
- add an RV32 constrained profile: toolchain file, `qemu-riscv32` preset, a QEMU
  platform (`virt`, rv32, the Hazard3 ISA subset), trap entry and a machine timer
  in `hal/riscv/`, and the constrained-profile tests the Cortex-M preset runs;
- extend decision 0038's feature-probe matrix with the RV32 column (no `__int128`,
  64-bit atomics not lock-free: the same rules as Cortex-M);
- record the RP2350-specific parts that QEMU cannot model (Xh3irq, SIO `mtime`, boot
  image `IMAGE_DEF` block) as phase 15 hardware assumptions.

It will not touch the chip (phase 15) or edit `PLAN.md` and the phase files. Overlap:
phase 15's RP2350 item gains a RISC-V half; the owner decides at merge.

## Work items
- [ ] RISC-V C++ toolchain on the dev machine (blocked: see open questions).
- [ ] Toolchain file and `qemu-riscv32` preset; freestanding link probe passes.
- [ ] `hal/riscv`: trap entry, CSR access, machine timer; `platforms/qemu-riscv32`.
- [ ] Constrained-profile QEMU tests (boot, timer, frames, stack overflow) pass.
- [ ] Decision 0038 matrix column; README, `platforms/README.md`, `hal/README.md`.

## Decisions
None yet.

## Changes to shared rules
None yet.

## Open questions
- Toolchain. The machine has no RISC-V C++ toolchain with standard headers:
  `riscv64-unknown-elf-gcc` 13.2 (Ubuntu) ships no libstdc++, and Clang 20 cannot use
  the host's libstdc++ for a 32-bit target (as found for Arm in 0038). Downloading the
  xPack `riscv-none-elf-gcc` 15.2 (GCC with libstdc++ and rv32imac multilibs) into
  `~/.local/opt` was refused by the session's permission check. The fallback that needs
  no download, Clang 20 with devkitARM's freestanding libstdc++ 16 and newlib headers,
  compiles the allowed headers but borrows an Arm toolchain's headers for RISC-V.

## Log
- 2026-12-10: branch started. Toolchain survey: QEMU 8.2 `qemu-system-riscv32` (`virt`)
  is installed; no usable RISC-V libstdc++ headers. Work paused on the toolchain question.
