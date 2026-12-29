# Phase 21: the detail of its long items

Moved word for word from [the plan](../phase-21-bus-and-chip-apis.md).

## aarch64 (guide)

`aarch64` ([guide](../../hal/aarch64/USAGE.md)): a coroutine run on a bare board by one
call, and a crash that names its line.
Target example: examples/aarch64_target.cpp (new): the greenhouse in ten lines, whose
report says `watch` and the line of the bug.
- `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: wanted
  `vtr::platform::run(watch(sensor));`, the same on every platform.
- `const unsigned long long alarms = a64::interrupts_taken().timer - before;` breaks
  1: wanted a `print` that knows its arguments, as `log` does.
- "GICv3 and the ITS" breaks 4: wanted a driver for it, for cloud servers.
- `a64::print("%d degrees\n", sensor->celsius); // the bug: is there a thermometer?`
  breaks 4: a panic or a fault ends in `platform::finish(1)`, which turns the board
  off (`platforms/aarch64-kernel/src/board.cpp`), so nothing unattended comes back.
  Wanted: a program can choose `platform::reset()`, on every platform that has it.
  Design (Claude's, 2026-12-24; nothing is built):
  - One name, `vtr::platform::after_crash()`, `[[noreturn]]` and `noexcept`. It is
    what `vtr_panic_handler` (`platforms/uefi-common/src/runtime.cpp` and
    `trace.cpp` beside it) calls in place of `finish(1)`. The platform's own is a
    weak symbol that calls `finish(1)`, so a program that says nothing keeps today's
    end, at the cost of one jump.
  - A program chooses by defining it: `reset()`, then `finish(1)` in case the reset
    does not come. That is a choice at link time, so no flag is read in a crash.
  - A normal end (`app_main` returns) stays `finish(status)`: only a panic or a fault
    restarts. An image under test keeps the default, or QEMU would boot for ever.
  - A crash at every start restarts for ever. A pause before the reset (5 s, the
    clock read with interrupts off) keeps the report readable and the power supply
    calm. A count of restarts needs memory that survives a reset, which no platform
    here promises: left out, and said in the guide.
  - The report must be out before the reset. `finish` waits for nothing after its last
    line, and a reset would cut what is still in the serial port's FIFO: the pause
    covers it.
  - Platforms without `reset()` get it first, or refuse the definition at link time.
  - Tests: on `virt`, an image that panics once and is seen to boot twice (QEMU
    without `-no-reboot`, ended by the test after the second banner); on `raspi3b`
    the same through the PM block; and the size of an image that does not choose.
  - Set aside: a watchdog left running through `finish` (it needs a watchdog, and
    hides a crash as a hang); a run-time setting (state that a crash may have
    overwritten).
- `bool bind_scanner() { return a64::bind_spi(interrupt, line, /*edge=*/false); }`
  (`arm`'s guide) breaks 2: a binding cannot be undone, and a second one of the same
  interrupt gives false, so a function that opens a device works once. Wanted: a
  binding that ends with its owner.
- `a64::set_interrupt_sink(nullptr); // on every way out: `raised` ends here` (`arm`'s
  guide) breaks 2: whoever forgets it leaves a pointer to a dead object, and the next
  interrupt writes through it. Wanted: a sink that takes itself out, or `run` that
  sets it and takes it out; on `x86_64`, `cortex_m` and `riscv` as well.
- Held by the release check: `tests/crypto_features_test.cpp`,
  `tests/drivers_test.cpp`.
- Holds 2: in this guide's own programs, whose crash says the function and its line;
  the two calls of `arm`'s guide above are open.
- Holds 3: another serial port, another interrupt controller and more cores are
  fields or one call.
- Holds 5: no example reaches inside the library or works around a defect.
