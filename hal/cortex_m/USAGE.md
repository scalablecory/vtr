# cortex_m: coroutines that wait for an interrupt on a microcontroller

A door alarm does nothing for hours, and then has to be there at once. On a
microcontroller that is an interrupt handler, a flag it sets, and a loop that looks at the
flag. With this component a coroutine says `co_await interrupts.wait(door_line)` instead,
and while every coroutine waits the chip sleeps.

**It runs on one machine so far:** Arm's MPS2+ board with the AN505 image, a Cortex-M33,
in QEMU. The platform [`mps2-an505`](../../platforms/mps2-an505/README.md) brings it; you
do not link it yourself. The clock and the serial port are written for that board's kind,
Arm's CMSDK, and the chips in the shops have others. So **for a chip that you can buy,
take its maker's SDK,** or [Embassy](https://embassy.dev), which does the same with Rust's
`async` on real STM32, nRF and RP2350 chips. Use this one to try the idea without a board.

## What you get

- **Interrupts as something to wait for.** The handler itself sets one bit; your code runs
  afterwards, outside the handler, and may do what it likes.
- **A chip that sleeps** (`WFI`) until the next interrupt or deadline, by
  `cortex_m::idle_source`. An interrupt just before it falls asleep is not lost.
- **A clock and the serial port:** `cortex_m::timer_clock`, `cortex_m::print`.
- **A report for a stack that overflows, a division by zero and an instruction that is
  none.** The main stack has 16 KiB, and the processor checks its end.
- **No null pointers caught:** address 0 is memory on this chip. A read there gives a
  number, and a write changes the program.

Everything runs on one core, with the interrupts at one priority: none interrupts another.
It allocates nothing itself; the memory for your coroutines comes from the platform. The
program below, with all that it needs, is 30 KB of code.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

<!-- example: examples/cortex_m_door.cpp -->
```cpp
// A door alarm: a switch in the door raises an interrupt, and in between the chip sleeps.
#include <vtr/coro/task.hpp>
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/time/time.hpp>

namespace cm = vtr::cortex_m;

constexpr unsigned door_line = 3; // the interrupt that the switch's pin raises

vtr::task<void> alarm(vtr::exec::interrupt_source& interrupts) {
  for (int opened = 1; opened <= 3; ++opened) {
    co_await interrupts.wait(door_line);
    cm::print("door: opened %d\n", opened);
  }
}

// Stands for the people: it raises the switch's interrupt, one a second.
vtr::task<void> people(vtr::exec::executor& executor) {
  for (int i = 0; i < 3; ++i) {
    co_await executor.sleep_for(vtr::time::seconds(1));
    cm::self_interrupt(door_line);
  }
}

vtr::task<void> house(vtr::exec::executor& executor, vtr::exec::interrupt_source& interrupts) {
  vtr::exec::task_scope tasks(executor);
  tasks.spawn(alarm(interrupts));
  tasks.spawn(people(executor));
  co_await tasks.join();
}

void watch_door() {
  cm::timer_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::exec::interrupt_source interrupts(executor);
  cm::set_interrupt_sink(&interrupts);
  cm::idle_source idle; // WFI until the next interrupt or deadline
  vtr::exec::run(executor, house(executor, interrupts), idle, interrupts);
  const cm::interrupt_counts woken = cm::interrupts_taken();
  cm::print("door: %u interrupts of the clock, %u of the switch\n", unsigned(woken.timer),
            unsigned(woken.device));
}
```

A program starts in `int vtr::platform::app_main() noexcept`, which
`<vtr/platform/platform.hpp>` declares. Here it calls `watch_door()`, and the serial port
says:

<!-- expected: ../../platforms/mps2-an505/CMakeLists.txt#cm_guides_qemu -->
```text
door: opened 1
door: opened 2
door: opened 3
door: 3 interrupts of the clock, 3 of the switch
```

Six interrupts in three seconds, and in between the chip slept. This runs it:
`tools/check.py test --show door -p qemu-cortex-m cm_guides_qemu`. It needs a compiler for
these chips, `arm-none-eabi-g++`, whose place `VTR_ARM_NONE_EABI` gives.

`interrupts` has to live as long as an interrupt can come. Before it goes, in a program
that goes on without it, call `cm::set_interrupt_sink(nullptr)`.

### A program of your own

1. Write `demo/mine.cpp` in `platforms/mps2-an505`, with an `app_main`.
2. Beside `cm_guides_demo` in that directory's `CMakeLists.txt`, add
   `vtr_mcu_image(NAME mine SOURCES demo/mine.cpp DEPS mps2-an505)`.
3. `tools/check.py build -p qemu-cortex-m mine` makes `mine.elf`, in
   `build/qemu-cortex-m/vtr/mps2-an505`.
4. `tools/test-runner/qemu_run.py --arch cortex-m --timeout 60 --image mine.elf` runs it.

The interrupt lines are 0 to 7. On this board each is a real input of the interrupt
controller, 80 to 87, to which QEMU connects nothing; `self_interrupt` raises one.

### For another chip

`cortex_m::setup(board)` takes the addresses of a CMSDK serial port and two CMSDK timers,
the interrupts' numbers, and where the stack ends. A whole start, with the vector table
and the memory, is [`startup.cpp`](../../platforms/mps2-an505/src/startup.cpp). A chip
with another timer cannot use `setup`, and needs changes in this component;
[`rp2350`](../rp2350/README.md) has drivers for that chip, and does not use this one.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `cm::timer_clock clock;` breaks 3: there is one kind of clock, the CMSDK timer, and no
  way to give another. Wanted: a clock and a serial port that the board brings.
- `cm::set_interrupt_sink(&interrupts);` breaks 2: without this line the interrupts are
  taken and thrown away, and the program waits forever with nothing said. Wanted: `run`
  does it.
- `vtr::exec::run(executor, house(executor, interrupts), idle, interrupts);` breaks 1:
  every program begins with a clock, an executor and an idle source. Wanted:
  `vtr::platform::run(house());`.
- "TrustZone partitioning (SAU, IDAU) and the MPU" breaks 4: a wild pointer is caught only
  where the chip has no memory at all.
- Held by the release check: `tests/drivers_test.cpp`.
