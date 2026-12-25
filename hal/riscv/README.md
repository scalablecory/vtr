# riscv

Status: experimental (0.1.0). Decision 0041 (the RV32 constrained profile).

Names: target `vtr::riscv`, include `<vtr/riscv/...>`, namespace `vtr::riscv`.

The RV32 machine backend for the constrained profile on the RP2350's Hazard3 cores:
machine mode, one hart, no MMU, no heap, no networking. It runs on QEMU's riscv32 `virt`
board today. The register-level drivers are generic over a `regs` bus, so the host tests
run them against simulated registers. [USAGE.md](USAGE.md) shows it in use.

- One direct-mode trap vector, every trap on a stack of its own (`mscratch`).
- A clock from the 64-bit machine timer, which does not wrap.
- A one-shot idle deadline on `mtimecmp`, armed before WFI.
- Interrupt lines handed to an `exec::interrupt_source` through the machine software
  interrupt.
- Device lines through a PLIC, linked only when a board calls `plic::setup`; a source
  stays claimed until its driver waits again on a `plic::interrupt_source`, which
  completes it (decision 0237), so a level source does not storm.
- A guard region below the main stack (PMP entry 0, locked, no access).
- Exception reports that name a stack overflow when the faulting address is in the guard.
- An NS16550 console and semihosting exit.

The board's composition root (`platforms/riscv32-virt`) owns reset: it installs the trap
vector and its stack before anything can trap, then calls `setup` with the SoC's
addresses.

Untrusted input: none (nothing is parsed; the UART is output only).
Footprint gate: `rv_constrained_footprint`.

API: `vtr/riscv/riscv.hpp` has `setup(board)`, `timer_clock`, `ticks`, `soft_lines`,
`self_interrupt`, `idle_source`, `print`, `semihosting_exit`, and the trap entry for the
board's reset code. The register-level drivers are `ns16550.hpp` and `mtimer.hpp`,
generic over a `regs` bus, so the host tests run them against simulated registers.

## Files

- `include/vtr/riscv/riscv.hpp`: the machine's API (`board`, `setup`, the clock, idle,
  software lines, console, semihosting exit, the trap entry) and the inline CSR and
  interrupt-enable wrappers.
- `include/vtr/riscv/console_hook.hpp`: `VTR_RISCV_CONSOLE(fn)`, an image's own console in
  place of the NS16550. The HAL's output calls `vtr_rv_console_put`, a weak alias of its
  own function that the macro replaces, so an image without one is unchanged.
- `include/vtr/riscv/interrupt_hook.hpp`: `VTR_RISCV_INTERRUPT_HOOK(cause, fn)`, an
  image's own `noexcept` code run on one interrupt cause before the HAL's handling, for
  device tests and latency measurement. The trap entry calls `vtr_rv_route`, a weak
  alias of the handler that the macro replaces, so an image without a hook is
  unchanged; the hook runs on the interrupted stack (`vtr_rv_call_on_interrupted_stack`
  in `src/machine.cpp`, dropped from an image without a hook).
- `include/vtr/riscv/mtimer.hpp`: the machine timer (`mtime`, `mtimecmp`) over a `regs`
  bus, as two 32-bit halves.
- `include/vtr/riscv/ns16550.hpp`: the NS16550A UART's transmit side over a `regs` bus.
- `include/vtr/riscv/plic.hpp`: the PLIC driver's API (`plic::config`, `setup`,
  `interrupt_source`, `enable_line`, `lines`, `empty_claims`) and `detail::claim_all`, the
  claim loop bounded at 1023 claims, generic over the claim read.
- `src/machine.cpp`: the machine: traps, time, idle, the PMP stack guard and exit.
- `src/interrupted_frames.cpp`: the unwind tables of the trap entry and of the switch to
  the interrupted stack, through which a backtrace goes on from an interrupt hook into the
  interrupted code; linked only by an image that asks (decision 0257 item 13).
- `src/plic.cpp`: the PLIC driver: claim, hand to the sink, complete.
- `src/unwind_registers.cpp`: `vtr_unwind_capture` and `vtr_unwind_restore`, the
  register save and restore of the `unwind` library (decision 0096 item 2).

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
  - An image's interrupt hook (`interrupt_hook.hpp`) runs before the HAL's handling, on
    the interrupted thread's stack (the 2 KiB trap stack is too small for a backtrace);
    meanwhile `mscratch` points into the trap stack, so a fault in the hook is taken
    and reported there.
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
- **A console that takes nothing loses text.** `print` and `write` wait once for the
  NS16550, 100 ms, and then drop text at one look at it each, until it takes some again; a
  line then says how many characters were lost. An exception's report and a panic wait
  once more each. The bounds are `libraries/platform/machine`'s.
- **Division by zero does not trap on RISC-V**: it gives all ones (the ISA's rule).

## Not supported

- The RP2350's external interrupt controller, Xh3irq (`meiea`, `meipa`, `meifa`):
  phase 13b (a CSR model) or 15. QEMU's PLIC is supported (`plic.hpp`).
- User mode, PMP regions other than the guard, the RP2350's Xh3pmpm.
- The second hart (harts other than 0 park in `_start`; `rv_smp2_qemu`).
- Interrupt nesting and priorities.
- Naming the place of a fault: the report has its address (`mepc`).

QEMU's PLIC does not forward a level-triggered source again while it stays asserted after
its claim completes (a PLIC gateway does), so `rv_plic_qemu` shows the held claim with an
edge: the device is serviced and asserts again while its claim is open, and the
interrupt arrives only on the next wait. It also checks that the enable bit never
clears, starts from a threshold left at 1, and fires an enabled source that is not
routed. QEMU accepts a completion for a disabled source, which a conforming PLIC
ignores, so the order "complete, then disable" for that stray source is not checked by
a run (review RV-2). The handler drains every claim before it returns; stopping after
one would cost a second trap and is not visible either. The drain is bounded (review
P9R-15): at most 1023 claims, one per source the PLIC can have, after which a claim
register that still returns a source (stuck, or a device model gone wrong) is a panic,
not a handler that never returns (`detail::claim_all`; test "riscv plic: claims are taken
until 0, at most one per source; a stuck register is refused").

### RP2350 differences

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

- Host: `riscv_drivers_test` drives the NS16550, `mtime` and `mtimecmp` against
  simulated registers (the carry retry, the write order, a stuck transmitter counted).
- Booted on `qemu-riscv32` (`platforms/riscv32-virt`): sleeps that sleep and software
  lines (`rv_constrained_qemu`), the PMP guard's faults (`rv_overflow_qemu`,
  `rv_guard_top_qemu`, `rv_guard_load_qemu`), frame exhaustion (`rv_frames_qemu`), halting
  without semihosting (`rv_*halt_qemu`), a second hart parked (`rv_smp2_qemu`), PLIC
  device lines (`rv_plic_qemu`) and a console that nobody reads (`rv_console_stall_qemu`).
  The interrupt hook on the machine timer, a backtrace from it into the interrupted code
  and its registers with the trap stack under half used, and a throw from it into
  std::terminate: `interrupt_hook_qemu`, `interrupt_hook_throw_qemu`
  (`tests/freestanding/interrupt_hook.cpp`); without a hook, `vtr_rv_route` stays an alias
  and the stack switch is not linked (`interrupt_hook_unused_footprint`, which also checks
  `vtr_rv_console_put`). An image's own console: `rv_spi_nor_sifive_u_qemu`.
- Per-test evidence is in `tests/README.md`; the mutation specs, most of them QEMU runs,
  are in `tests/mutations.json`. The stack switch's `mscratch` handoff survives its
  mutation: it matters only to a fault inside a hook, which no image takes.

## Benchmarks

`riscv_bench`, host arithmetic, linux-clang. 2026-12-10, Intel Core i7-4810MQ, load
average 2.2:

| Operation | ns per operation |
|---|---|
| `mtime` read as two words, over a bus that answers at once | 1.09 |
| ticks to ns, 32-bit-half product | 0.66 |

Booted numbers (`rv_runtime_bench`) are in the platform README.
