# rp2350-riscv: the RP2350's RISC-V cores

- Status: merged (0258e7f)
- Started: 2026-12-10, from e1a04a9
- Worktree: ~/.worktrees/vtr/rp2350-riscv

## Request
2026-12-10, the owner: "in a worktree, add to supported hardware: the RP2350's RISCV
cores". On the toolchain: "you should be able to install the compiler for me. it's in my
user directory."

## Scope
The RP2350 has two Arm Cortex-M33 cores and two Hazard3 RISC-V cores (RV32IMAC with
Zicsr, Zifencei, Zba, Zbb, Zbs, Zbkb, Zcb, Zcmp; machine and user modes; PMP; Xh3irq
instead of a PLIC; a 64-bit `mtime` in the SIO). The roadmap names the RP2350 (README's
microcontroller row, `platforms/README.md`, phase 15's "RP2350: the phase 8 constrained
profile on the real chip"), but only through the Cortex-M33 profile (`qemu-cortex-m`,
decision 0038).

Following the owner's direction (QEMU first, hardware last), the branch:
- adds an RV32 constrained profile: a toolchain file, the `qemu-riscv32` preset, the
  `hal/riscv` machine, and the `platforms/riscv32-virt` composition root on QEMU `virt`
  with the Hazard3 ISA. It runs the constrained-profile tests the Cortex-M preset runs;
- extends decision 0038's feature-probe matrix with an RV32 column (decision 0041);
- records the RP2350-specific parts that QEMU cannot model as phase 15 assumptions
  (`hal/riscv/README.md`).

It does not touch the chip (phase 15) and does not edit `PLAN.md` or the phase files.
Overlap with the roadmap: phase 15's RP2350 item gains a RISC-V half. The owner decides at
merge whether the roadmap changes.

## Work items
- [x] RISC-V C++ toolchain: xPack `riscv-none-elf-gcc` 15.2 under `~/.local/opt/xpack`,
      SHA-256 checked against the release's `.sha` file.
- [x] Toolchain file and `qemu-riscv32` preset; `freestanding_link_probe_qemu` passes.
- [x] `hal/riscv`: trap entry on its own stack, the `mtime` clock and `mtimecmp`
      deadline, software interrupt lines, the PMP stack guard, exception reports,
      NS16550, semihosting. Host tests `riscv_drivers_test`, `riscv_example_runs`,
      `riscv_bench`.
- [x] `platforms/riscv32-virt`: `rv_constrained_qemu`, `rv_overflow_qemu`,
      `rv_frames_qemu`, `rv_runtime_bench_qemu` and `rv_constrained_footprint` pass.
      Mutations of the guard, the `msip` clear, the idle wait's sleep and deadline, the
      `mtime` retry, the compare write order and the UART's drop count are all killed.
      (Review 2026-12-10: the idle wait's mask, the guard's extent and its load fault
      were not; tests added in phase 9, RV-3, RV-4, RV-6.)
- [x] Decision 0041 (proposed), the RV32 column of the matrix; the README,
      `platforms/README.md`, `hal/README.md` and `CLAUDE.md`.
- [x] Tools: `qemu_run.py --arch riscv32`, `check.py` (gate presets, link probe, tidy
      with the cross headers and `--target`), `ci.sh` (build-test, tidy, release).
- [x] Gates: `tools/check.py gate riscv` and `gate riscv32-virt` pass; `ci.sh
      build-test qemu-riscv32`, `release`, `deps` and `tidy` pass; the Cortex-M preset's
      booted tests still pass after the shared CMake change.
- [ ] `adversarial-review` of `hal/riscv` and `platforms/riscv32-virt`. (Carried to
      phase 9 at the merge; done there, `plan/reviews/2026-12-10-riscv.md`.)
- [ ] External interrupts (QEMU's PLIC; Xh3irq on the chip): not started at the merge.
      (Carried to phase 9: the PLIC landed there in 53fb45b, Xh3irq moved to phase 13b.)

## Decisions
- 0041, the RV32 constrained profile: proposed (decided on the branch under the owner's
  delegation, 2026-12-10).

## Changes to shared rules
- `CLAUDE.md`: the RV32 toolchain and the `qemu-riscv32` preset.
- `cmake/registry.json`: components `riscv` and `riscv32-virt`, and the freestanding
  processor `riscv32`.
- `cmake/vtr-native.cmake`: `VTR_MCU_IMAGES` covers both microcontroller profiles.
- `tools/check.py`, `tools/ci.sh`, `tools/test-runner/qemu_run.py`: the new preset in
  every place that lists the freestanding ones. `ci.sh all` now fails on a machine
  without the xPack toolchain, as it already does without devkitARM.

## Open questions
None.

## Log
- 2026-12-10: branch started. No RISC-V libstdc++ on the machine; the first download
  attempt was refused by the session's permission check. The owner approved installing
  into the user directory. The first `curl` of the release returned an HTML page (the
  checksum caught it); `gh release download` fetched the real archive.
- 2026-12-10: the profile built, linked and booted on the first run. QEMU 8.2 needs
  `zfa=false` to accept a CPU without F. The constrained demo passed even with an idle
  wait that never slept, so it now also requires timer interrupts and a bounded number of
  idle waits. The Cortex-M demo it was copied from has the same gap (carried below).
- Carried for the owner at merge: `platforms/mps2-an505`'s demo does not check that the
  idle wait sleeps (the check `rv_constrained_qemu` added).
- 2026-12-10: merged as 0258e7f (tools/adhoc.py close).
