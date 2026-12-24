# riscv: a stack overflow is reported, not found days later

A microcontroller has a few kilobytes of stack, and nothing at its end. A function that
calls itself once too often writes over other variables, and the robot does something odd
an hour later. With this component a 32-bit RISC-V chip stops at that moment and says
"stack overflow".

**It runs in QEMU so far:** on the board called `virt`, and one program of ours on
SiFive's `sifive_u`. The platform [`riscv32-virt`](../../platforms/riscv32-virt/README.md)
brings it; you do not link it yourself. It is meant for the RISC-V cores of the RP2350,
which have another interrupt controller and serial port, and does not run there yet. So
**for a chip that you can buy, take its maker's SDK.**

## What you get

- **A stack with a guard.** The processor itself refuses every access to the 512 bytes
  below the stack (its "physical memory protection"), so the check costs no time. One
  function with more than 512 bytes of its own variables can step over the guard.
- **A report for other faults:** an access where there is no memory, a null pointer
  included, and an instruction that is none. A division by zero is no fault on RISC-V:
  it gives a number.
- **Coroutines, and a processor that sleeps** (`WFI`) while they all wait:
  `riscv::idle_source` with `vtr::exec::run`.
- **A clock and the serial port:** `riscv::timer_clock`, `riscv::print`. A board with
  another kind of serial port gives a function of its own, `VTR_RISCV_CONSOLE(function)`.
- **Interrupts of devices** through the usual controller, the PLIC, for coroutines to wait
  for.

Everything runs on one core, and no interrupt interrupts another. It allocates nothing
itself; the memory for your coroutines comes from the platform. The program below, with
all that it needs, is 24 KB of code.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

<!-- example: examples/riscv_paint.cpp -->
```cpp
// A robot that paints a floor: from each tile it goes on to the four beside it. That needs a
// little of the stack for every tile, and a hall has too many.
#include <vtr/riscv/riscv.hpp>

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

void paint_floors() {
  vtr::riscv::print("robot: a room of %d tiles\n", paint(0, 0, 8));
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
vtr exception 7: stack overflow (stack guard)
vtr panic: cpu exception
```

This runs it: `tools/check.py test --show "robot|vtr" -p qemu-riscv32 rv_guides_qemu`. It
needs a compiler for these chips, `riscv-none-elf-g++`, whose place `VTR_RISCV_NONE_ELF`
gives.

**The report has the place, too,** as a number: `mepc 8000004e` in one run, and
`llvm-addr2line-20 -Cfe rv_guides_demo.elf 0x8000004e` turned it into `paint`. The cure is
a list of tiles still to do, in memory whose size you choose, in place of the calls.

### A program of your own

1. Write `demo/mine.cpp` in `platforms/riscv32-virt`, with an `app_main`.
2. Beside `rv_guides_demo` in that directory's `CMakeLists.txt`, add
   `vtr_mcu_image(NAME mine SOURCES demo/mine.cpp DEPS riscv32-virt)`.
3. `tools/check.py build -p qemu-riscv32 mine` makes `mine.elf`, in
   `build/qemu-riscv32/vtr/riscv32-virt`.
4. `tools/test-runner/qemu_run.py --arch riscv32 --timeout 60 --image mine.elf` runs it.

### For another chip

`riscv::setup(board)` takes the address and the rate of the machine timer, the address of
the software interrupt, the serial port, and where the guard lies. A whole start, for two
boards, is [`startup.cpp`](../../platforms/riscv32-virt/src/startup.cpp). The README lists
[what the RP2350 has instead](README.md#rp2350-differences).

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Naming the place of a fault" breaks 2: the report has an address, and the reader looks
  it up. Wanted: the function in the report, or a tool that reads it.
- "The RP2350's external interrupt controller, Xh3irq" breaks 4: the chip that this is
  meant for cannot use it yet.
- "Interrupt nesting and priorities" breaks 4: a long handler of one device holds up all
  the others.
- Held by the release check: `tests/drivers_test.cpp`, `vtr/riscv/plic.hpp config`.
