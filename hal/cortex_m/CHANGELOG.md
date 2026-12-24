# Changelog: cortex_m

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Breaking: `set_interrupt_sink` takes a `cortex_m::interrupt_source`, new, whose `wait`
  opens the line that the handler shut (decision 0237). A driver no longer calls
  `enable_line` before it waits. An `exec::interrupt_source` does not compile there. The
  hazard is now "A line is shut from its interrupt to the next wait on it".
- `setup` panics when called a second time, where the clock started again and the first
  board's lines stayed enabled, and on a board with more lines than an `interrupt_source`
  has.
  Usage guide unchanged: the board's start calls it, once, with 8 lines.
- A usage guide (`USAGE.md`), whose examples, a door alarm and a water meter, are booted
  on QEMU, in place of the example that wrote to a simulated UART.
- Fixed: a device that held its interrupt re-entered the handler for ever, and no
  coroutine ran to serve it. The handler shuts the line now, and the new `enable_line`
  opens it, as `riscv`'s does. Breaking for a device's driver, which has to call it;
  `self_interrupt` opens the line itself. New hazards: "A line needs `enable_line` after
  each interrupt" and "A device served by a coroutine brings one interrupt with nothing to
  serve".
- `print` and `write` wait 100 ms once for a UART that takes nothing, then drop text and
  say how much, where each character waited for up to 100,000 reads. New:
  `console_try_again`, for a panic. New hazard: "A console that takes nothing loses text".
- First version (decision 0038): NVIC interrupt lines and the software trigger, a
  CMSDK-timer clock counted to 64 bits, a one-shot idle deadline, the main stack limit
  (MSPLIM), fault reports on their own stack, the CMSDK UART console and semihosting
  exit. Boots the constrained demo on QEMU `mps2-an505`.
- `vtr_unwind_capture` and `vtr_unwind_restore` for `vtr::unwind`'s EHABI unwinder
  (13j's E5): the restore sets the pc's Thumb bit and switches the stack pointer last.
- `interrupt_hook.hpp`: `VTR_CORTEX_M_INTERRUPT_HOOK`, an image's own code on one
  exception, SysTick included. The board's vector table names `vtr_cm_route_system` and
  `vtr_cm_route_irq`, weak aliases of `vtr_cm_unexpected` and `vtr_cm_irq`.
  `vtr_unwind_process_stack` for the EHABI backtrace across an exception frame.
