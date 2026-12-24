# cortex_m: coroutines that wait for an interrupt on a microcontroller

A door alarm does nothing for hours, and then has to be there at once. On a
microcontroller that is an interrupt handler, a flag it sets, and a loop that looks at the
flag. With this component a coroutine says `co_await interrupts.wait(door_line)` instead,
and while every coroutine waits the chip sleeps.

**Where it works today:**

| Your chip or board | |
|---|---|
| QEMU's `mps2-an505`, a Cortex-M33 | yes; all of this page |
| the real board that it stands for, Arm's MPS2+ | not tried |
| an STM32, an nRF, a Raspberry Pi Pico | no: the clock and the serial port here are Arm's CMSDK, and these chips have others |

So **for a chip that you can buy, take its maker's SDK,** or
[Embassy](https://embassy.dev), which does the same with Rust's `async` on real STM32, nRF
and RP2350 chips. Use this one to try the idea in C++, without a board. QEMU does not show
how long a real chip takes to wake, or how little it uses asleep.

The platform [`mps2-an505`](../../platforms/mps2-an505/README.md) brings this component;
you do not link it yourself.

## What you get

- **Interrupts as something to wait for.** The handler itself sets one bit; your code runs
  afterwards, outside the handler. An interrupt that comes while nobody waits is kept for
  the next `wait`; two of them count as one. A device that holds its interrupt until it is
  told needs [one more call](#a-device-that-holds-its-interrupt).
- **A chip that sleeps** (`WFI`) until the next interrupt or deadline, by
  `cortex_m::idle_source`. An interrupt just before it falls asleep is not lost.
- **A clock and the serial port:** `cortex_m::timer_clock`, `cortex_m::print`.
- **A report for a stack that overflows, a division by zero and an instruction that is
  none.** The main stack has 16 KiB, and the processor checks its end.

**What you do not get:** a report for a null pointer. Address 0 is memory on this chip: a
read there gives a number, and a write changes the program.

**After a report the chip stands still.** In QEMU the program ends there. On a real board
nothing here would start it again, and its pins would stay as they were: a motor that was
on stays on. A real machine needs a watchdog, a timer of the chip that restarts it when
your program does not come back in time; you start it yourself. And `app_main` must not
return on a board: that ends the same way.

Everything runs on one core, with the interrupts at one priority: none interrupts another.
A coroutine runs until it waits, so a long calculation in one holds up all the others.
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
#include <vtr/exec/scope.hpp>
#include <vtr/time/time.hpp>

namespace cm = vtr::cortex_m;

constexpr unsigned door_line = 3; // the interrupt that the switch's pin raises

vtr::task<void> alarm(cm::interrupt_source& interrupts) {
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

vtr::task<void> house(vtr::exec::executor& executor, cm::interrupt_source& interrupts) {
  vtr::exec::task_scope tasks(executor);
  tasks.spawn(alarm(interrupts));
  tasks.spawn(people(executor));
  co_await tasks.join();
}

void watch_door() {
  cm::timer_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  cm::interrupt_source interrupts(executor);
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

Six interrupts in three seconds: the clock's come when a coroutine wants to go on, not at
a fixed rate. This runs it:
`tools/check.py test --show door -p qemu-cortex-m cm_guides_qemu`.

There are eight lines, 0 to 7, ready to use. Each may have one coroutine that waits for
it; a second one on the same line stops the program.

`interrupts` has to live as long as an interrupt can come. Here the program ends with it.
In a program that goes on, call `cm::set_interrupt_sink(nullptr)` before it goes.

### A device that holds its interrupt

`self_interrupt` is over at once. Most devices are not like that: they keep their
interrupt raised until the program has told them that it was seen. So the handler shuts
the line, and the next `wait` opens it again. **Tell the device before you wait again.**
If you do not, the same interrupt comes at once, for ever.

A water meter raises an interrupt for each litre and holds it. A timer of the board stands
for the meter, since it does the same:

<!-- example: examples/cortex_m_meter.cpp -->
```cpp
// A water meter that raises an interrupt for each litre, and holds it until the program has told
// the meter that it was seen. Most devices do.
#include <cstdint>
#include <vtr/coro/task.hpp>
#include <vtr/cortex_m/cortex_m.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/time/time.hpp>

namespace cm = vtr::cortex_m;

constexpr unsigned meter_line = 0;

// The bench: a timer of the board, on line 0, stands for the meter, with a litre each half second.
namespace meter {
volatile std::uint32_t& at(std::uintptr_t offset) noexcept {
  return *reinterpret_cast<volatile std::uint32_t*>(0x5000'2000 + offset);
}
void start() noexcept {
  at(0x00) = 10'000'000; // at 20 MHz
  at(0x08) = 0xe2;       // on, for ever, 32 bits, with its interrupt
}
void stop() noexcept { at(0x08) = 0; }
bool has_litre() noexcept { return at(0x10) != 0; }
void seen() noexcept { at(0x0c) = 1; } // now the meter lets go
} // namespace meter

vtr::task<void> count(cm::interrupt_source& interrupts) {
  for (int litres = 0; litres < 3;) {
    co_await interrupts.wait(meter_line);
    if (meter::has_litre()) { // ask: an interrupt may come with nothing behind it
      cm::print("meter: %d\n", ++litres);
      meter::seen();
    }
  }
  meter::stop();
}

void read_meter() {
  cm::timer_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  cm::interrupt_source interrupts(executor);
  cm::set_interrupt_sink(&interrupts);
  meter::start();
  cm::idle_source idle;
  vtr::exec::run(executor, count(interrupts), idle, interrupts);
  cm::set_interrupt_sink(nullptr); // `interrupts` ends here
}
```

<!-- expected: ../../platforms/mps2-an505/CMakeLists.txt#cm_guides_qemu -->
```text
meter: 1
meter: 2
meter: 3
```

**Ask the device whether it has something.** After each litre one more interrupt comes for
nothing, since the processor has remembered the one that the meter held too long. What
comes while the line is shut is not lost: it waits for the next `wait`, and two count as
one.

**If a device will not let go,** sleep before you wait again:
`co_await executor.sleep_for(vtr::time::milliseconds(100));`. The line stays shut until
the `wait`, so there is one interrupt for each sleep, and the other coroutines run.

**For several kinds of processor,** let the function take any source of interrupts:
`template <class Interrupts> vtr::task<void> count(Interrupts& interrupts)`. Each
processor that shuts its lines has a type of its own, as `cm::interrupt_source` is here,
and its `wait` opens them. The plain `vtr::exec::interrupt_source` opens nothing, and does
not compile here.

If a device cannot wait for a coroutine,
[`interrupt_hook.hpp`](include/vtr/cortex_m/interrupt_hook.hpp) runs a function of yours
inside the handler, for one interrupt of the program.

### A program of your own

It needs a compiler for these chips, `arm-none-eabi-g++`. The variable
`VTR_ARM_NONE_EABI`, for CMake, is the directory that has its `bin`; without it
`/opt/devkitpro/devkitARM` is taken.

1. Write `demo/mine.cpp` in `platforms/mps2-an505`: the example above, and below it an
   `app_main` as in [`guides_demo.cpp`](../../platforms/mps2-an505/demo/guides_demo.cpp),
   with its `#include`. It returns 0 when all went well, and QEMU ends.
2. In `platforms/mps2-an505/CMakeLists.txt`, after the lines of `cm_guides_demo`, add
   `vtr_mcu_image(NAME mine SOURCES demo/mine.cpp DEPS mps2-an505)`. That brings
   everything the example includes.
3. `tools/check.py build -p qemu-cortex-m mine` builds it.
4. `tools/test-runner/qemu_run.py --arch cortex-m --timeout 60 --image
   build/qemu-cortex-m/vtr/mps2-an505/mine.elf` runs it.

**There is no real switch in this program.** The eight lines are the inputs 5 to 12 of the
board's interrupt controller. The first is the timer of the water meter; nothing uses the
others, and `self_interrupt` raises one of them. For another device, change `line_base` in
[`startup.cpp`](../../platforms/mps2-an505/src/startup.cpp) to its number. For a real
switch, its pin has to be set up to raise the interrupt, and the alarm has to tell the pin
that it was seen, as the meter is told. There is no driver for the board's pins here.

### For another chip

**It has to have a Cortex-M33** or another core of the kind that Arm calls "Armv8-M
Mainline". The older ones, a Cortex-M0+, M3, M4 or M7, have no register for the end of the
stack, which `setup` writes.

`cortex_m::setup(board)` takes the addresses of a CMSDK serial port and two CMSDK timers,
the interrupts' numbers, and where the stack ends. A whole start, with the vector table
and the memory, is [`startup.cpp`](../../platforms/mps2-an505/src/startup.cpp). A chip
with another timer cannot use `setup`, and needs changes in this component;
[`rp2350`](../rp2350/USAGE.md) has drivers for that chip, and does not use this one.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `cm::timer_clock clock;` breaks 3: there is one kind of clock, the CMSDK timer, and no
  way to give another. Wanted: a clock and a serial port that the board brings.
- `cm::set_interrupt_sink(&interrupts);` breaks 2: without this line the interrupts are
  taken and thrown away, and the program waits forever with nothing said. Wanted: `run`
  does it.
- `constexpr unsigned meter_line = 0;` breaks 4: the lines are eight neighbouring inputs,
  so two devices with numbers far apart cannot both have one. Wanted: a program names its
  interrupts, as `riscv`'s does.
- `vtr::exec::run(executor, house(executor, interrupts), idle, interrupts);` breaks 1:
  every program begins with a clock, an executor and an idle source. Wanted:
  `vtr::platform::run(house());`.
- "TrustZone partitioning (SAU, IDAU) and the MPU" breaks 4: a wild pointer is caught only
  where the chip has no memory at all.
- Held by the release check: `tests/drivers_test.cpp`.
