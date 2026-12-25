# aarch64: your program is all that runs on a 64-bit Arm board

A Raspberry Pi that waters a greenhouse does not need Linux. With this component and a
platform for the board, your program is the only one there: it has the processor, the
memory and the interrupts to itself, and nothing updates, fills the disk or starts first.

**You get it with a platform, and do not link it yourself:**
[`aarch64-kernel`](../../platforms/aarch64-kernel/README.md) for a board that is started
as Linux is, [`aarch64-uefi`](../../platforms/aarch64-uefi/README.md) for a machine with
UEFI firmware.

**Where it works today:**

| Your machine | In QEMU | The real one |
|---|---|---|
| QEMU's `virt` | yes, with both platforms | |
| Raspberry Pi 3B; Zero 2 W, with the same chip | yes | not tried |
| Raspberry Pi 4B | yes, but it has no network or USB here | not tried |
| Raspberry Pi 5 | QEMU has none | no: nothing here starts on it |
| ZCU102 | yes | not tried |
| an Arm server, a cloud's Arm machine | | no, if its interrupt controller is a GICv3, as Graviton's is. Others: not tried |
| a virtual machine on a Mac | | not tried |

QEMU does not show in which order the memory of a real board reaches another core or a
device, nor what the board's own firmware does before the program starts. [The support
pages](../../platforms/support/README.md) say what is tested on each. If the board has to
work next week, take Linux; if it is a Raspberry Pi and must be without one, look at
[Circle](https://github.com/rsta2/circle), which has run on real ones for years.

## What you get

- **Four mistakes are caught when they happen, and named on the serial port:** a null
  pointer, a write to the program's own code, a jump into data, and a stack that
  overflows. Nothing is mapped at address 0, and below the stack that your program runs on
  is a page that nobody may touch. Then the platform tries to turn the board off, which
  only QEMU has shown. If the board does not go off, the program stands still and the pins
  stay as they were, so do not trust this to stop a motor. The program does not start
  again, and a watchdog does not change that: [the
  Pi's](../bcm2835/USAGE.md#restart-when-the-program-hangs) helps against a program that
  hangs, not against one that crashes.
- **The processor sleeps when there is nothing to do.** `aarch64::idle_source` stops it
  until the next interrupt or deadline, and `vtr::exec::run` runs your coroutines on it.
- **A clock, and the serial port:** `aarch64::counter_clock`, `aarch64::print`.
- **Up to eight cores,** each with its own stacks, timer and interrupts, and
  `interrupt_core(core, line)` to wake one from another.
- **Memory that devices can read and write,** with the cache kept in step:
  `noncoherent_dma` for a Pi, `identity_dma` where the hardware does it.

It allocates nothing itself; the memory for your coroutines comes from the platform. The
program below, with its platform and the drivers which that brings, is a file of about
120 KiB.

**What it leaves to you:** pins, sensors, files, a network, a screen. Those are libraries
of their own; [the index](../../libraries/USAGE.md#the-guides) has a guide for each.
[`rpi-3b`](../../platforms/rpi-3b/README.md) is a web server for a Raspberry Pi 3 made of
them.

A program for Linux on Arm can use one header of this component without the rest:
`crypto_features()` in `<vtr/aarch64/crypto_features.hpp>` says whether the processor has
instructions for AES.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

The greenhouse, with a bug:

<!-- example: examples/aarch64_greenhouse.cpp -->
```cpp
// A greenhouse on a board without an operating system: after three seconds it reads its
// thermometer, and has a bug.
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/time/time.hpp>

namespace a64 = vtr::aarch64;

struct thermometer {
  volatile int celsius; // a device's register: it changes by itself
};

vtr::task<void> watch(vtr::exec::executor& executor, const thermometer* sensor) {
  const auto before = a64::interrupts_taken().timer;
  for (int second = 1; second <= 3; ++second) {
    co_await executor.sleep_for(vtr::time::seconds(1));
    const unsigned long long alarms = a64::interrupts_taken().timer - before;
    a64::print("second %d, timer interrupts: %llu\n", second, alarms);
  }
  a64::print("%d degrees\n", sensor->celsius); // the bug: is there a thermometer?
}

void greenhouse(const thermometer* sensor) {
  a64::counter_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  a64::idle_source idle; // stops the processor until the next interrupt
  vtr::exec::run(executor, watch(executor, sensor), idle);
}
```

A program starts in `int vtr::platform::app_main() noexcept`, which
`<vtr/platform/platform.hpp>` declares. Here it calls `greenhouse(nullptr)`: nobody has
plugged in a thermometer. QEMU's `virt` board prints this on its serial port, among other
lines:

<!-- expected: ../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_virt_qemu -->
```text
second 1, timer interrupts: 1
second 2, timer interrupts: 2
second 3, timer interrupts: 3
vtr: null pointer dereference
vtr panic: unhandled exception
```

One interrupt a second since the start: in between, the processor slept. Then the bug, by
its name. This runs it:
`tools/check.py test --show "second|vtr" -p qemu-aarch64-kernel kernel_guides_virt_qemu`.

**The report has the place, too,** as a number. In one run it said `at ELR 0x40085868`,
and further down `image: build ... at 0x0000000040080000`. The difference, 0x5868, is the
place in the program, and `llvm-addr2line-20 -Cfpie kernel_guides_demo.elf 0x5868` turned
it into `watch` and the line with `sensor->celsius`. After a jump into data ELR is that
data, and x30, among the registers below it, is where the jump came from.

### A program of your own

1. Write `demo/mine.cpp` in `platforms/aarch64-kernel`, with an `app_main`. The board
   turns itself off when it returns; 0 means that all went well.
2. Beside `kernel_guides_demo` in that directory's `CMakeLists.txt`, add
   `vtr_kernel_image(NAME mine SOURCES demo/mine.cpp DEPS aarch64-kernel aarch64 executor)`.
3. `tools/check.py build -p qemu-aarch64-kernel mine` makes `mine.img`, which a board
   starts, and `mine.elf`, which `llvm-addr2line-20` reads. Both are in
   `build/qemu-aarch64-kernel/vtr/aarch64-kernel`.
4. `tools/test-runner/qemu_run.py --arch aarch64-kernel --machine virt --timeout 60
   --image build/qemu-aarch64-kernel/vtr/aarch64-kernel/mine.img` runs it.

The same file is for QEMU's `virt`, the Raspberry Pis 3, Zero 2 W and 4 and the ZCU102,
since it reads from the board's device tree what is there. For a Raspberry Pi 3 it is
`kernel8.img` on the SD card; [the check sheet for the first run on a real
one](../../plan/phase-13k-hardware-ready.md) has the other files, `config.txt` and the
wires of the serial port, all of it untried.

### If your board has no platform yet

A start-up makes these calls, in this order. [`entry.cpp` of
`aarch64-kernel`](../../platforms/aarch64-kernel/src/entry.cpp) makes them for a board
that is started as Linux is, with a device tree. If yours is, begin there: what it lacks
may be only the driver of its serial port.

1. `init_counter()`, and `console_init(address)` for a PL011 serial port, or with two
   functions of yours for another kind. From here on `print` works.
2. `map_ram(start, pages)` for each piece of the board's memory.
3. `setup(machine, image)`, with interrupts off: where the interrupt controller is, and
   where the program's code and data lie. A controller that is no GICv2 is three functions
   of yours in `machine`.
4. `run_on_main_stack(begin, nullptr)`, which does not come back. `begin` allows
   interrupts with `cpu::irq_enable()`, and starts the program.

The processor has to be at EL1, the level at which an operating system runs. A Raspberry
Pi starts at EL2, one above, and the same file has the instructions that come down.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

It boots four kinds of board in QEMU, with one and with four cores. QEMU has no caches,
and on a PC it keeps memory accesses in an order that a real Arm processor does not
promise. A mistake of ours in either would show only on a real board.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: every image
  begins with a clock, an executor and an idle source, always the same three. Wanted:
  `vtr::platform::run(watch(sensor));`.
- `const unsigned long long alarms = a64::interrupts_taken().timer - before;` breaks 1:
  `print` takes the types of C, and a 64-bit number has to be made one. Wanted: a `print`
  that knows its arguments.
- "naming the place of a fault" breaks 2: the report has the address, and the reader does
  the subtraction. Wanted: the function and the line in the report, or a tool that reads
  it.
- "GICv3 and the ITS" breaks 4: Arm servers in the cloud have that interrupt controller,
  and do not start here.
- `a64::print("%d degrees\n", sensor->celsius); // the bug: is there a thermometer?`
  breaks 4: after a crash the board is off, and a greenhouse has nobody who turns it on.
  Wanted: a program can choose that it starts again.
- Held by the release check: `tests/crypto_features_test.cpp`, `tests/drivers_test.cpp`.
