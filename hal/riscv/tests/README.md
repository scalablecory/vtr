# riscv tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/riscv/tests/mutations.json`); those killed
by a QEMU image run through `cmd` on the `qemu-riscv32` preset.

## riscv_drivers_test

- NS16550 init: register writes in order, the divisor in the latch and not transmitted,
  a zero divisor clamped.
- NS16550 transmit: a busy transmitter is bounded and counted.
- `mtime` read across a carry into the high word, and bounded when the high word never
  holds still.
- `mtimecmp` written low (to its maximum), then high, then low; `disarm`.
- The PLIC's claim loop: claims taken until 0, at most one per source, a stuck register
  bounded.

## Boots through platforms/riscv32-virt (qemu-riscv32 preset)

- `rv_constrained_qemu`: timer sleeps that really sleep (timer interrupts and idle waits
  counted), ten software-raised lines handed to a task, frames all returned.
- `rv_overflow_qemu`: a runaway recursion faults in the PMP guard and is reported.
- `rv_frames_qemu`: a frame the page region cannot hold panics.
- `rv_guard_top_qemu`, `rv_guard_load_qemu`: a store at the guard's top word and a load
  from its first word are reported as stack overflows.
- `rv_halt_qemu`, `rv_overflow_halt_qemu`, `rv_frames_halt_qemu`: without semihosting
  the exit, a fault and a panic halt (`qemu_run.py --halts`).
- `rv_smp2_qemu`: with two harts the second parks.
- `rv_plic_qemu`: device lines through the PLIC, a threshold left raised by a boot stage,
  and a stray source claimed once and disabled.
