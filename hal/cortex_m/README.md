# cortex_m

Status: experimental (0.1.0). Decision 0038 (the constrained profile).

Names: target `vtr::cortex_m`, include `<vtr/cortex_m/...>`, namespace `vtr::cortex_m`.

The Cortex-M machine backend for the constrained profile: ARMv8-M Mainline in Secure
state, one core, no MMU, no heap, no networking. The register-level drivers are generic
over a `regs` bus, so the host tests run them against simulated registers.
[USAGE.md](USAGE.md) shows it in use.

- The NVIC: interrupt lines handed to a `cortex_m::interrupt_source`, a software trigger.
- A clock from a free-running CMSDK APB timer, its passes through zero counted to 64 bits.
- A one-shot CMSDK timer that the idle wait arms before WFI.
- The main stack's hardware limit (MSPLIM).
- Fault handlers that decode CFSR and HFSR and run on a stack of their own.
- The CMSDK APB UART console and semihosting exit.

The board's composition root (`platforms/mps2-an505`) owns the vector table and reset,
and calls `setup` with the SoC's addresses and interrupt numbers.

Untrusted input: none (nothing is parsed; the UART is output only).
Footprint gate: `cm_constrained_footprint`.

API: `vtr/cortex_m/cortex_m.hpp` has `setup(board)`, `timer_clock`, `ticks`, `nvic_lines`,
`interrupt_source`, `enable_line`, `self_interrupt`, `idle_source`, `print`,
`semihosting_exit`, and the exception entries for the vector table. `interrupt_hook.hpp`
has `VTR_CORTEX_M_INTERRUPT_HOOK`, an image's own code on one exception. The
register-level drivers are `cmsdk_uart.hpp` and `cmsdk_timer.hpp`, generic over a `regs`
bus, so the host tests run them against simulated registers.

## Files

- `include/vtr/cortex_m/cortex_m.hpp`: the machine's API (`board`, `setup`, the clock,
  idle, interrupt lines, console, semihosting exit, exception entries) and the inline
  instruction wrappers (`irq_disable`, `wfi`, barriers, PRIMASK). The vector table names
  the routes `vtr_cm_route_system` and `vtr_cm_route_irq`, weak aliases of the HAL's
  handlers.
- `include/vtr/cortex_m/interrupt_hook.hpp`: `VTR_CORTEX_M_INTERRUPT_HOOK(exception,
  fn)`, an image's own `noexcept` code run on one exception (SysTick, PendSV, SVCall,
  DebugMonitor, NMI, or an external interrupt), for device tests and latency
  measurement. The macro replaces the two routes, so an image without a hook is
  unchanged.
- `include/vtr/cortex_m/cmsdk_uart.hpp`: the CMSDK APB UART's transmit side over a
  `regs` bus.
- `include/vtr/cortex_m/cmsdk_timer.hpp`: the CMSDK APB timer over a `regs` bus.
- `src/machine.cpp`: the machine: NVIC, the clock and idle deadline, fault handlers
  (CFSR and HFSR), the console and exit.
- `src/unwind_registers.cpp`: `vtr_unwind_capture` and `vtr_unwind_restore`, the
  register save and restore `vtr::unwind`'s EHABI unwinder runs on (Thumb-2, soft-float),
  and `vtr_unwind_process_stack`, the PSP read a backtrace crossing an exception frame
  stacked there needs.

## Ownership, interrupts, allocation

- Nothing allocates. The drivers live in static storage and are constructed in `setup`.
  Before `setup`, console output goes nowhere.
- Interrupt context:
  - The time base's handler counts a wrap.
  - The deadline handler stops its timer.
  - A line's handler shuts the line (7 instructions, one of them the `dsb`) and sets one
    bit in the sink's pending word, a 32-bit lock-free atomic (decision 0038).
  - No handler touches the executor.
  - Every interrupt has the lowest priority, so none nest.
  - An image's interrupt hook (`interrupt_hook.hpp`) runs before the HAL's handling of an
    external interrupt, and instead of the "unexpected" report for NMI, SVCall,
    DebugMonitor, PendSV and SysTick, which are then the image's to clear. It runs on
    the main stack; a backtrace from it crosses the exception frame into the interrupted
    code (`vtr::unwind`'s EHABI backtrace).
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
- **A line is shut from its interrupt to the next wait on it** (decision 0237). The
  handler shuts it, and the `wait` of a `cortex_m::interrupt_source` opens it, so serve
  the device before that. A program that serves its device without a wait calls
  `enable_line`. `self_interrupt` opens its line itself.
- **A device served by a coroutine brings one interrupt with nothing to serve** when its
  line opens: the NVIC marks a line still held at the handler's return as pending, and
  keeps that when the device lets go. Clearing it would lose a pulse that came meanwhile.
  Ask the device's status, as `examples/cortex_m_meter.cpp` does.
- **A console that takes nothing loses text.** `print` and `write` wait once for the UART,
  100 ms, and then drop text at one look at it each, until it takes some again; a line
  then says how many characters were lost. A fault's report and a panic wait once more
  each. The bounds are `libraries/platform/machine`'s.

## Not supported

- Non-Secure state, TrustZone partitioning (SAU, IDAU) and the MPU. The image runs
  Secure with the default memory map. Stack overflow is caught by MSPLIM, not an MPU
  guard region.
- The FPU. The profile compiles with soft floating point.
- Interrupt priorities and nesting. PendSV and SysTick have no use in the HAL; an image
  may hook them.
- Hooking a fault (HardFault, MemManage, BusFault, UsageFault, SecureFault): the faults
  are reported on a stack of their own.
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
  - `cm_held_line_qemu`: a device that holds its line is taken once and does not keep
    others from running; pulses on a shut line wait for the next wait and come as one.
  - `cm_setup_twice_qemu`, `cm_setup_lines_qemu`: a second setup, and a board with more
    lines than an `interrupt_source` has, panic.
  - `cm_overflow_qemu`: a runaway recursion stops at MSPLIM and is reported.
  - `cm_frames_qemu`: a frame the pools cannot hold panics.
  - `cm_console_stall_qemu`: a console that nobody reads costs one wait, then says what
    was lost.
  - `unwind_frames_qemu`: the register save and restore under C++ throws, a raise, a
    forced unwind and a backtrace (`vtr::unwind`'s README);
    `tools/tests/test_unwind_restore.py` checks the restore switches sp last.
  - `interrupt_hook_qemu`: a SysTick hook runs in the handler, and its backtrace crosses
    the EXC_RETURN into the spinning code and up, and a NVIC-raised line does not run
    it; `interrupt_hook_throw_qemu`: an external-interrupt hook ignores another line,
    then throws into std::terminate (`tests/freestanding/interrupt_hook.cpp`).
    `interrupt_hook_unused_footprint`: without a hook the routes are aliases.
- Mutations in `tests/mutations.json`: all killed but two. No image reaches the system
  route's exception check (it takes no second system exception), and QEMU does not show
  the handler's `dsb`, since its writes arrive at once.

## Benchmarks

Host arithmetic only (`cortex_m_bench`); numbers are in the platform README with the
image size.
