# Changelog: riscv

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A backtrace from an interrupt hook goes on into the interrupted code, in an image that
  links `vtr_interrupted_frames` (decision 0257 item 13). An interrupt with a hook takes
  two more instructions, which keep the interrupted address.
  Usage guide unchanged: `unwind`'s shows it.
- Breaking: `plic::setup` takes the program's `plic::interrupt_source`, new, whose `wait`
  completes the claim of its line (decision 0237), and panics when that is not the
  interrupt sink. A driver no longer calls `plic::enable_line` before it waits.
  `set_interrupt_sink` takes any `exec::interrupt_sink`.
- A usage guide (`USAGE.md`), whose example, a recursion that is too deep, is booted on
  QEMU, in place of the example that wrote to a simulated UART.
- `print` and `write` wait 100 ms once for a UART that takes nothing, then drop text and
  say how much, where each character waited for up to 100,000 reads. New:
  `console_try_again`, for a panic. New hazard: "A console that takes nothing loses text".

- `console_hook.hpp`: `VTR_RISCV_CONSOLE`, an image's own console in place of the
  NS16550. The HAL's output calls `vtr_rv_console_put`, a weak alias of its own function.

- `interrupt_hook.hpp`: `VTR_RISCV_INTERRUPT_HOOK`, an image's own code on one interrupt
  cause, run on the interrupted stack. The trap entry calls `vtr_rv_route`, a weak alias
  of `vtr_rv_trap`.

- `vtr_unwind_capture` and `vtr_unwind_restore` for the `unwind` library (decision 0096
  item 2).

- Review 2026-12-11 (P9R-15): the PLIC handler's claim loop is bounded at 1023 claims;
  a claim register that keeps returning a source panics instead of hanging the trap.
- Review 2026-12-10: without a semihosting host the exit and a panic halt instead of
  re-trapping forever (RV-1); a routed PLIC source stays claimed until `enable_line`
  completes it, so enable bits never change and a conforming PLIC does not drop the
  completion (RV-2); `plic::setup` panics without an interrupt sink or with device lines
  over the software lines (RV-7); `interrupt_sink()`.
- The PLIC (`plic.hpp`): device sources routed to sink lines after the software lines,
  masked from claim until their driver calls `enable_line`; the trap reaches it through
  `set_external_handler`, so an image that does not use it links none of it.

- First version (decision 0041): a direct-mode trap vector on its own stack, a 64-bit
  `mtime` clock, a one-shot `mtimecmp` idle deadline, interrupt lines through the machine
  software interrupt, a locked PMP guard below the main stack, exception reports, the
  NS16550 console and semihosting exit. Boots the constrained demo on QEMU riscv32 `virt`
  with the RP2350 Hazard3 ISA.
