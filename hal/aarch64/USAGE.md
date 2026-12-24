# aarch64: your program is all that runs on a 64-bit Arm board

A Raspberry Pi that waters a greenhouse does not need Linux. With this component and a
platform for the board, your program is the only one there: it has the processor, the
memory and the interrupts to itself, and nothing updates, fills the disk or starts first.

**You get it with a platform, and do not link it yourself:**

| Your board | Platform |
|---|---|
| Raspberry Pi 3, Zero 2 W, 4; ZCU102; QEMU's `virt` | [`aarch64-kernel`](../../platforms/aarch64-kernel/README.md) |
| a machine with UEFI firmware | [`aarch64-uefi`](../../platforms/aarch64-uefi/README.md) |

**So far all of it has run in QEMU only,** on models of these boards. [The support
pages](../../platforms/support/README.md) say what is tested on each. If the board has to
work next week, take Linux; if it is a Raspberry Pi and must be without one, look at
[Circle](https://github.com/rsta2/circle), which has run on real ones for years.

## What you get

- **Four mistakes are caught when they happen, and named on the serial port:** a null
  pointer, a write to the program's own code, a jump into data, and a stack that
  overflows. Nothing is mapped at address 0, and below each stack is a page that nobody
  may touch. The program ends there, and the board stays off until you start it again;
  a program that has to go on needs a watchdog.
- **The processor sleeps when there is nothing to do.** `aarch64::idle_source` stops it
  until the next interrupt or deadline, and `vtr::exec::run` runs your coroutines on it.
- **A clock, and the serial port:** `aarch64::counter_clock`, `aarch64::print`.
- **Up to eight cores,** each with its own stacks, timer and interrupts, and
  `interrupt_core(core, line)` to wake one from another.
- **Memory that devices can read and write,** with the cache kept in step:
  `noncoherent_dma` for a Pi, `identity_dma` where the hardware does it.

Nothing in it allocates. The program below, with its platform and the drivers which that
brings, is a file of about 120 KiB.

**What it leaves to you:** files, a network, a screen. Those are libraries of their own.
[`rpi-3b`](../../platforms/rpi-3b/README.md) is a web server for a Raspberry Pi 3 made of
them.

A program for Linux on Arm can use one header of this component without the rest:
`crypto_features()` in `<vtr/aarch64/crypto_features.hpp>` says whether the processor has
instructions for AES.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

The greenhouse, with a bug. The platform calls `platform::app_main()`, and that calls
`greenhouse(nullptr)`: nobody has plugged in a thermometer.

<!-- example: examples/aarch64_greenhouse.cpp#greenhouse -->
```cpp
namespace a64 = vtr::aarch64;

struct thermometer {
  volatile int celsius;
};

vtr::task<void> watch(vtr::exec::executor& executor, const thermometer* sensor) {
  for (int second = 1; second <= 3; ++second) {
    co_await executor.sleep_for(vtr::time::seconds(1));
    const unsigned long long alarms = a64::interrupts_taken().timer;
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

QEMU's `virt` board prints this on its serial port, among other lines:

<!-- expected: ../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_virt_qemu -->
```text
second 1, timer interrupts: 1
second 2, timer interrupts: 2
second 3, timer interrupts: 3
vtr: null pointer dereference
vtr panic: unhandled exception
```

One interrupt a second: in between, the processor slept. Then the bug, by its name. To see
it, `tools/check.py test --show "second|vtr" -p qemu-aarch64-kernel kernel_guides_virt_qemu`
runs it.

**The report has the place, too,** as a number. In one run it said `at ELR 0x400857dc`,
and further down `image: build ... at 0x40080000`. The difference, 0x57dc, is the place in
the program, and `llvm-addr2line-20 -Cfpie kernel_guides_demo.elf 0x57dc` turned it into
`watch` and the line with `sensor->celsius`.

**A program of your own** is one line of CMake in this repository,
`vtr_kernel_image(NAME greenhouse SOURCES main.cpp DEPS aarch64-kernel aarch64 executor)`,
and a `main.cpp` with the function `int vtr::platform::app_main() noexcept`. It makes
`greenhouse.img`, the file that a board starts, and `greenhouse.elf` for the line above.
QEMU runs it with `tools/test-runner/qemu_run.py --arch aarch64-kernel --machine virt
--timeout 60 --image greenhouse.img`.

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

It boots four kinds of board in QEMU, with one and with four cores. QEMU has no caches and
is stricter than a real processor about the order of memory accesses, so what we do for
both is unproven until it has run on a real board.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: every image
  begins with a clock, an executor and an idle source, always the same three. Wanted:
  `vtr::platform::run(watch(sensor));`.
- `const unsigned long long alarms = a64::interrupts_taken().timer;` breaks 1: `print`
  takes the types of C, and a 64-bit number has to be made one. Wanted: a `print` that
  knows its arguments.
- "naming the place of a fault" breaks 2: the report has the address, and the reader does
  the subtraction. Wanted: the function and the line in the report, or a tool that reads
  it.
- "GICv3 and the ITS" breaks 4: Arm servers in the cloud have that interrupt controller,
  and do not start here.
- Held by the release check: `tests/crypto_features_test.cpp`, `tests/drivers_test.cpp`.
