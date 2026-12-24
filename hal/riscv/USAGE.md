# riscv: a small chip that sleeps, and reports a stack overflow

A microcontroller has a few kilobytes of stack, and nothing at its end. A function that
calls itself once too often writes over other variables, and the robot does something odd
an hour later. With this component a 32-bit RISC-V chip stops at that moment and says
"stack overflow". And while your coroutines wait, it sleeps.

**Where it works today:**

| Your chip or board | |
|---|---|
| QEMU's `virt`, 32-bit | yes; all of this page |
| QEMU's `sifive_u`, 32-bit | yes, with one program |
| the RISC-V cores of a Raspberry Pi Pico 2 | no, though it is meant for them: they have another interrupt controller and serial port |
| an ESP32-C3 | no: it has other timers and interrupts |
| a 64-bit RISC-V board | no, this is for 32 bits |

So **for a chip that you can buy, take its maker's SDK.** The chip's memory protection can
guard the stack there, too, if the SDK sets it up or you do. QEMU counts no cycles and
shows no electrical trouble: how fast a real chip wakes, nobody has seen.

The platform [`riscv32-virt`](../../platforms/riscv32-virt/README.md) brings this
component; you do not link it yourself.

## What you get

- **A stack with a guard.** The processor itself refuses every access to the 512 bytes
  below the stack (its "physical memory protection"), without an instruction in your
  functions. A function with more than 512 bytes of its own variables can step over the
  guard: the compiler's `-Wframe-larger-than=512` finds those. The component's own
  handlers have another stack, 2 KiB and without a guard. No code of yours runs there: a
  function that you hook into an interrupt runs on the guarded one.
- **A report for other faults:** an access where there is no memory, and an instruction
  that is none. On this board that includes a null pointer; on a chip which has memory at
  address 0, reading it gives a number. A division by zero is no fault on RISC-V: it gives
  a number, too.
- **Coroutines, and a processor that sleeps** (`WFI`) while they all wait:
  `riscv::idle_source` with `vtr::exec::run`.
- **A clock and the serial port:** `riscv::timer_clock`, `riscv::print`.
- **Interrupts of devices** through the usual controller, the PLIC, for coroutines to wait
  for. The `wait` is that of [`cortex_m`](../cortex_m/USAGE.md)'s first program, and two
  calls come with it: `platform::route_device_lines` before the first `wait`, and
  `platform::enable_line` each time the device has been served. Without the second call
  there is no second interrupt.
  [`plic_demo.cpp`](../../platforms/riscv32-virt/demo/plic_demo.cpp) has both.

**After a report the chip stands still.** In QEMU the program ends there. On a real board
nothing here would start it again, and its pins would stay as they were: the robot's
motors run on. A real machine needs a watchdog, a timer of the chip that restarts it when
your program does not come back in time; you start it yourself. And `app_main` must not
return on a board: that ends the same way.

Everything runs on one core, and no interrupt interrupts another. It allocates nothing
itself; the memory for your coroutines comes from the platform, out of the board's
512 KiB. The program below, with all that it needs, is 37 KB of code.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

<!-- example: examples/riscv_paint.cpp -->
```cpp
// A robot that paints a floor: from each tile it goes on to the four beside it. That needs a
// little of the stack for every tile, and a hall has too many.
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/riscv/riscv.hpp>
#include <vtr/time/time.hpp>

namespace {

constexpr int hall = 64; // tiles along a wall
bool painted[hall][hall];

int paint(int row, int column, int size) { // NOLINT(misc-no-recursion): the bug
  if (row < 0 || column < 0 || row == size || column == size || painted[row][column])
    return 0;
  painted[row][column] = true;
  int tiles = 1;
  tiles += paint(row + 1, column, size);
  tiles += paint(row - 1, column, size);
  tiles += paint(row, column + 1, size);
  tiles += paint(row, column - 1, size);
  return tiles;
}

} // namespace

vtr::task<void> dry(vtr::exec::executor& executor) {
  co_await executor.sleep_for(vtr::time::seconds(1));
  vtr::riscv::print("robot: it is dry\n");
}

void paint_floors() {
  vtr::riscv::print("robot: a room of %d tiles\n", paint(0, 0, 8));

  vtr::riscv::timer_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::riscv::idle_source idle; // stops the processor until the next interrupt
  vtr::exec::run(executor, dry(executor), idle);

  for (auto& row : painted)
    for (bool& tile : row)
      tile = false;
  vtr::riscv::print("robot: a hall of %d tiles\n", paint(0, 0, hall));
}
```

A program starts in `int vtr::platform::app_main() noexcept`, which
`<vtr/platform/platform.hpp>` declares. Here it calls `paint_floors()`. The stack has
16 KiB. The room goes well, the hall does not:

<!-- expected: ../../platforms/riscv32-virt/CMakeLists.txt#rv_guides_qemu -->
```text
robot: a room of 64 tiles
robot: it is dry
vtr exception 7: stack overflow (stack guard)
vtr panic: cpu exception
```

This runs it: `tools/check.py test --show "robot|vtr" -p qemu-riscv32 rv_guides_qemu`.

**The report has the place, too,** in its next line, as a number: `mepc 8000005c` in one
run. In `build/qemu-riscv32/vtr/riscv32-virt`,
`llvm-addr2line-20 -Cfe rv_guides_demo.elf 0x8000005c` turned it into `paint`.

The cure is a list of the tiles still to do, in place of the calls. Mark a tile when it
goes on the list, not when it comes off; then each is on it at most once, and 4096 places
are enough for the hall.

### A program of your own

It needs a compiler for these chips, `riscv-none-elf-g++`. The variable
`VTR_RISCV_NONE_ELF`, for CMake, is the directory that has its `bin`; without it, xPack's
version 15.2.0-1 in `~/.local/opt/xpack` is taken.

1. Write `demo/mine.cpp` in `platforms/riscv32-virt`: the example above, and below it an
   `app_main` as in
   [`guides_demo.cpp`](../../platforms/riscv32-virt/demo/guides_demo.cpp), with its
   `#include`. It returns 0 when all went well, and QEMU ends.
2. In `platforms/riscv32-virt/CMakeLists.txt`, after the lines of `rv_guides_demo`, add
   `vtr_mcu_image(NAME mine SOURCES demo/mine.cpp DEPS riscv32-virt)`. That brings
   everything the example includes.
3. `tools/check.py build -p qemu-riscv32 mine` builds it.
4. `tools/test-runner/qemu_run.py --arch riscv32 --timeout 60 --image
   build/qemu-riscv32/vtr/riscv32-virt/mine.elf` runs it.

### For another chip

`riscv::setup(board)` takes the address and the rate of the machine timer, the address of
the software interrupt, the serial port, and where the guard lies. For another kind of
serial port, [`console_hook.hpp`](include/vtr/riscv/console_hook.hpp) says how you give a
function of your own. A whole start, for two boards, is
[`startup.cpp`](../../platforms/riscv32-virt/src/startup.cpp). The README lists [what the
RP2350 has instead](README.md#rp2350-differences).

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: every program
  begins with a clock, an executor and an idle source. Wanted:
  `vtr::platform::run(dry());`.
- "Naming the place of a fault" breaks 2: the report has an address, and the reader looks
  it up. Wanted: the function in the report, or a tool that reads it.
- "The RP2350's external interrupt controller, Xh3irq" breaks 4: the chip that this is
  meant for cannot use it yet.
- "Interrupt nesting and priorities" breaks 4: a long handler of one device holds up all
  the others.
- Held by the release check: `tests/drivers_test.cpp`, `vtr/riscv/plic.hpp config`.
