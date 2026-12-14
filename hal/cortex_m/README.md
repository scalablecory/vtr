# cortex_m

Status: experimental (0.1.0). Decision 0038 (the constrained profile).

The Cortex-M machine backend for the constrained profile: ARMv8-M Mainline in Secure
state, one core, no MMU, no heap, no networking. The register-level drivers are generic
over a `regs` bus, so the host tests run them against simulated registers.

- The NVIC: interrupt lines handed to an `exec::interrupt_source`, a software trigger.
- A clock from a free-running CMSDK APB timer, its passes through zero counted to 64 bits.
- A one-shot CMSDK timer that the idle wait arms before WFI.
- The main stack's hardware limit (MSPLIM).
- Fault handlers that decode CFSR and HFSR and run on a stack of their own.
- The CMSDK APB UART console and semihosting exit.

The board's composition root (`platforms/mps2-an505`) owns the vector table and reset,
and calls `setup` with the SoC's addresses and interrupt numbers.

Untrusted input: none (no network, device or file input is parsed; the UART is output only)
Footprint gate: `cm_constrained_footprint`

API: `vtr/cortex_m/cortex_m.hpp` has `setup(board)`, `timer_clock`, `ticks`, `nvic_lines`,
`self_interrupt`, `idle_source`, `print`, `semihosting_exit`, and the exception entries
for the vector table. The register-level drivers are `cmsdk_uart.hpp` and
`cmsdk_timer.hpp`, generic over a `regs` bus, so the host tests run them against
simulated registers.

## Files

- `include/vtr/cortex_m/cortex_m.hpp`: the machine's API (`board`, `setup`, the clock,
  idle, interrupt lines, console, semihosting exit, exception entries) and the inline
  instruction wrappers (`irq_disable`, `wfi`, barriers, PRIMASK).
- `include/vtr/cortex_m/cmsdk_uart.hpp`: the CMSDK APB UART's transmit side over a
  `regs` bus.
- `include/vtr/cortex_m/cmsdk_timer.hpp`: the CMSDK APB timer over a `regs` bus.
- `src/machine.cpp`: the machine: NVIC, the clock and idle deadline, fault handlers
  (CFSR and HFSR), the console and exit.
- `src/unwind_registers.cpp`: `vtr_unwind_capture` and `vtr_unwind_restore`, the
  register save and restore `vtr::unwind`'s EHABI unwinder runs on (Thumb-2, soft-float).

## Ownership, interrupts, allocation

- Nothing allocates. The drivers live in static storage and are constructed in `setup`.
  Before `setup`, console output goes nowhere.
- Interrupt context:
  - The time base's handler counts a wrap.
  - The deadline handler stops its timer.
  - A line's handler sets one bit in the sink's pending word, a 32-bit lock-free atomic
    (decision 0038).
  - No handler touches the executor.
  - Every interrupt has the lowest priority, so none nest.
- The idle wait masks interrupts (PRIMASK), checks the sink and arms the deadline, then
  calls WFI. WFI wakes on a pending interrupt even while masked, and the interrupt is
  taken when the mask is restored, so a raise between the check and the WFI is not lost.
- `ticks()` reads the wrap count, the counter and the pending flag, then rereads the
  wrap count and retries if the handler ran in between. `cmsdk_timer::elapsed` counts a
  pass the handler has not seen yet only if the counter, read first, is already in the
  upper half again.

## Known hazards

- **Semihosting exit traps without a debugger.** `semihosting_exit` executes `BKPT 0xab`.
  Under QEMU with `-semihosting-config enable=on` this exits; on a board with no debugger
  attached it is a HardFault (reported, then the core halts). Hardware bring-up
  (phase 15) replaces it with a board reset.
- **The time base wraps every 2^32 ticks.** That is 215 s at 20 MHz. If interrupts stay
  masked for longer than one wrap, a pass is lost and the clock falls behind by a whole
  period. Nothing in the profile masks for that long; the fault and panic paths do not
  return.

## Not supported

- Non-Secure state, TrustZone partitioning (SAU, IDAU) and the MPU. The image runs
  Secure with the default memory map. Stack overflow is caught by MSPLIM, not an MPU
  guard region.
- The FPU. The profile compiles with soft floating point.
- Interrupt priorities and nesting, PendSV and SysTick.
- More than one core.

## Verification

- Host tests: `cortex_m_drivers_test`.
  - UART init: divider, transmitter only, divider clamped to the minimum.
  - UART transmit: a full buffer bounded and counted.
  - Timer start and stop: count, period and interrupt enable.
  - The time base's arithmetic across passes through zero, with the handler's count late
    and not late.
  - The 32-bit-half product against the 128-bit one: `time_test`.
- Booted through `platforms/mps2-an505` (`qemu-cortex-m` preset):
  - `cm_constrained_qemu`: timer sleeps, ten NVIC-raised lines handed to a task, frames
    all returned.
  - `cm_overflow_qemu`: a runaway recursion stops at MSPLIM and is reported.
  - `cm_frames_qemu`: a frame the pools cannot hold panics.
  - `unwind_frames_qemu`: the register save and restore under C++ throws, a raise, a
    forced unwind and a backtrace (`vtr::unwind`'s README);
    `tools/tests/test_unwind_restore.py` checks the restore switches sp last.

## Benchmarks

Host arithmetic only (`cortex_m_bench`); numbers are in the platform README with the
image size.
