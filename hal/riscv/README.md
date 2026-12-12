# riscv

Status: experimental (0.1.0). Decision 0041 (the RV32 constrained profile).

The RV32 machine backend for the constrained profile on the RP2350's Hazard3 cores:
machine mode, one hart, no MMU, no heap, no networking. It runs on QEMU's riscv32 `virt`
board today. The register-level drivers are generic over a `regs` bus, so the host tests
run them against simulated registers. It provides:
- one direct-mode trap vector, running every trap on a stack of its own (`mscratch`);
- a clock from the 64-bit machine timer (`mtime`), which does not wrap;
- a one-shot idle deadline on `mtimecmp`, armed before WFI;
- interrupt lines handed to an `exec::interrupt_source` through the machine software
  interrupt (`msip`) and a pending word;
- device lines through a PLIC (`plic.hpp`, linked only when a board calls
  `plic::setup`): a source that fires is claimed and raised as the sink line after the
  software lines, and stays claimed; its driver completes it with `plic::enable_line`
  once it serviced the device, so a level-triggered source does not storm (enable bits
  never change: a conforming PLIC ignores a completion for a disabled source);
- a guard region below the main stack: PMP entry 0, locked, no access;
- exception reports (cause, `mepc`, `mtval`, the interrupted `sp`) that name a stack
  overflow when the faulting address is in the guard;
- an NS16550 console and semihosting exit.

The board's composition root (`platforms/riscv32-virt`) owns reset: it installs the trap
vector and its stack before anything can trap, then calls `setup` with the SoC's addresses.

Untrusted input: none (no network, device or file input is parsed; the UART is output only)
Footprint gate: `rv_constrained_footprint`

API: `vtr/riscv/riscv.hpp` has `setup(board)`, `timer_clock`, `ticks`, `soft_lines`,
`self_interrupt`, `idle_source`, `print`, `semihosting_exit`, and the trap entry for the
board's reset code. The register-level drivers are `ns16550.hpp` and `mtimer.hpp`,
generic over a `regs` bus, so the host tests run them against simulated registers.

## Files

- `include/vtr/riscv/riscv.hpp`: the machine's API (`board`, `setup`, the clock, idle,
  software lines, console, semihosting exit, the trap entry) and the inline CSR and
  interrupt-enable wrappers.
- `include/vtr/riscv/mtimer.hpp`: the machine timer (`mtime`, `mtimecmp`) over a `regs`
  bus, as two 32-bit halves.
- `include/vtr/riscv/ns16550.hpp`: the NS16550A UART's transmit side over a `regs` bus.
- `include/vtr/riscv/plic.hpp`: the PLIC driver's API (`plic::config`, `setup`,
  `enable_line`, `lines`, `empty_claims`) and `detail::claim_all`, the claim loop
  bounded at 1023 claims, generic over the claim read.
- `src/machine.cpp`: the machine: traps, time, idle, the PMP stack guard and exit.
- `src/plic.cpp`: the PLIC driver: claim, hand to the sink, complete.

## Ownership, interrupts, allocation

- Nothing allocates. The UART driver lives in static storage and is constructed in
  `setup`. Before `setup`, console output goes nowhere.
- Interrupt context:
  - The timer handler disarms `mtimecmp` (one shot).
  - The software interrupt handler clears `msip`, then takes the pending word with one
    atomic exchange and raises each line in the sink. A line raised after the clear sets
    `msip` again, so it is not lost.
  - Pending words are 32-bit lock-free atomics (`amoor.w`, `amoswap.w`; decision 0038's
    rule: RV32 has no lock-free 64-bit atomics).
  - No handler touches the executor. Traps do not nest: `mstatus.MIE` stays clear in
    every handler.
- The idle wait clears `mstatus.MIE`, checks the sink and the pending word, arms
  `mtimecmp`, then executes WFI. WFI wakes on an interrupt that is pending and enabled
  in `mie` whatever `mstatus.MIE` says, and the interrupt is taken when the mask is
  restored, so a raise between the check and the WFI is not lost. A deadline already
  past makes the timer interrupt pending at once. QEMU's TCG takes interrupts only
  between translation blocks, and the check-to-WFI path is one, so no run reaches the
  window: `rv_idle_mask_order` checks in the code that the mask comes before the WFI.
- `ticks()` reads `mtime` as high, low, high words and retries when the high word moved
  (at most `mtimer::max_tries` times).

## Known hazards

- **Semihosting exit traps without a debugger.** `semihosting_exit` executes the
  semihosting sequence around `ebreak`. Under QEMU with `-semihosting-config enable=on`
  this exits; on a board with no debugger attached it is a breakpoint exception, which
  the trap recognizes (a flag set before the sequence): it prints "exit without a
  semihosting host; halted" and halts, with no report (`rv_halt_qemu` runs an image
  without semihosting). Hardware bring-up (phase 15) replaces it with a board reset.
- **A trap inside a trap handler is not recoverable.** The nested entry swaps `sp` and
  `mscratch` back, so the second handler runs on the interrupted main stack. An
  exception while one is being reported halts at once (review 2026-12-10, RV-1: before,
  the report, the panic and the exit re-trapped forever, alternating stacks).
- **The trap stack has no guard.** It is 2 KiB, enough for the exception report (the
  deepest path, through `printf`); nothing checks it.
- **A function frame larger than the guard can skip it.** The guard is 512 bytes. A
  frame that moves `sp` further and writes only below the guard is not caught. The
  compiler writes the return address at the top of a frame, so most overflows touch it.
- **Division by zero does not trap on RISC-V**: it gives all ones (the ISA's rule).

## Not supported

- The RP2350's external interrupt controller, Xh3irq (`meiea`, `meipa`, `meifa`):
  phase 13b (a CSR model) or 15. QEMU's PLIC is supported (`plic.hpp`).
- User mode, PMP regions other than the guard, the RP2350's Xh3pmpm.
- The second hart (harts other than 0 park in `_start`; `rv_smp2_qemu`).
- Interrupt nesting and priorities.

QEMU's PLIC does not forward a level-triggered source again while it stays asserted after
its claim completes (a PLIC gateway does), so `rv_plic_qemu` shows the held claim with an
edge: the device is serviced and asserts again while its claim is open, and the
interrupt arrives only on `enable_line`. It also checks that the enable bit never
clears, starts from a threshold left at 1, and fires an enabled source that is not
routed. QEMU accepts a completion for a disabled source, which a conforming PLIC
ignores, so the order "complete, then disable" for that stray source is not checked by
a run (review RV-2). The handler drains every claim before it returns; stopping after
one would cost a second trap and is not visible either. The drain is bounded (review
P9R-15): at most 1023 claims, one per source the PLIC can have, after which a claim
register that still returns a source (stuck, or a device model gone wrong) is a panic,
not a handler that never returns (`detail::claim_all`; test "riscv plic: claims are taken
until 0, at most one per source; a stuck register is refused").

## RP2350 differences (for phase 15)

What QEMU's virt board stands in for, and what the chip needs instead (RP2350 datasheet,
chapter 3.8 and the SIO chapter). These are assumptions from the datasheet, to be checked
on the chip in phase 15:
- **Timer:** the SIO's `MTIME`, `MTIMEH`, `MTIMECMP`, `MTIMECMPH`. They are adjacent
  words, so `board.mtime` and `board.mtimecmp` are 8 bytes apart. The timer counts at a
  rate the tick generator sets, so `board.timer_hz` is the platform's to set.
- **Software interrupt:** the SIO's `RISCV_SOFTIRQ` register. Its set and clear
  encoding is not the CLINT's write-1/write-0 `msip`, so `board.msip` becomes a small
  adapter.
- **External interrupts:** Xh3irq, a custom CSR interface, not a PLIC.
- **Console:** a PL011 UART (`hal/arm`'s `pl011.hpp` has a driver), not an NS16550.
- **Boot:** the bootrom needs an `IMAGE_DEF` block that names the RISC-V architecture,
  in the first 4 KiB of flash. Code runs from XIP flash at 0x10000000 and SRAM is at
  0x20000000.

## Verification

- Host tests: `riscv_drivers_test`.
  - NS16550 init: register writes in order, the divisor in the latch and not
    transmitted, a zero divisor clamped.
  - NS16550 transmit: a busy transmitter is bounded and counted.
  - `mtime` read across a carry into the high word, and bounded when the high word
    never holds still.
  - `mtimecmp` written low (to its maximum), then high, then low; `disarm`.
- Booted through `platforms/riscv32-virt` (`qemu-riscv32` preset):
  - `rv_constrained_qemu`: timer sleeps that really sleep (timer interrupts and idle
    waits counted), ten software-raised lines handed to a task, frames all returned.
  - `rv_overflow_qemu`: a runaway recursion faults in the PMP guard and is reported.
  - `rv_frames_qemu`: a frame the page region cannot hold panics.
  - `rv_guard_top_qemu`, `rv_guard_load_qemu`: a store at the guard's top word and a
    load from its first word are reported as stack overflows.
  - `rv_halt_qemu`, `rv_overflow_halt_qemu`, `rv_frames_halt_qemu`: without
    semihosting the exit, a fault and a panic halt (`qemu_run.py --halts`).
  - `rv_smp2_qemu`: with two harts the second parks; `rv_plic_qemu`: device lines.
- Mutations (`tools/mutate.py`) that the tests kill: no guard, a guard half its size,
  a load fault not named, `msip` not cleared, the idle wait not sleeping, not arming
  its deadline or not masking, `mtime` read without the retry, `mtimecmp` written
  without the low word first, a full transmitter not counted, the exit and the nested
  report re-trapping, the PLIC completing at once, masking, not completing in
  `enable_line`, no threshold reset, a stray source left enabled, harts not parked.

## Benchmarks

`riscv_bench`, host arithmetic, linux-clang. 2026-12-10, Intel Core i7-4810MQ, load
average 2.2:

| Operation | ns per operation |
|---|---|
| `mtime` read as two words, over a bus that answers at once | 1.09 |
| ticks to ns, 32-bit-half product | 0.66 |

Booted numbers (`rv_runtime_bench`) are in the platform README.
