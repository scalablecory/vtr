# sifive: talk to the flash chip on a SiFive board, without Linux

A HiFive Unleashed keeps its firmware in a flash chip, which hangs on the SPI block of
its FU540 processor. With this driver a program without an operating system talks to that
chip, or to a sensor or a display on one of the processor's three such blocks.

**Where it works today:**

| Where | |
|---|---|
| a PC, on a model of the block | yes: the example below |
| QEMU's `sifive_u`, with a flash chip | yes, with a 32-bit processor |
| a real HiFive Unleashed | not tried. Its processor has 64 bits, and no start-up here is for it |

QEMU's flash chip answers at once at any clock, so it does not show a clock that is too
fast for the real one. If the board has to work next week, take Linux, whose kernel has a
driver, or SiFive's own code for programs without a system.

This is one of the drivers behind [`spi`](../../libraries/platform/spi/USAGE.md), whose
guide shows how a chip is described and spoken to. All of it works here unchanged; this
page has only what is SiFive's.

## What you get

- **A `spi_controller` for the block:** all four SPI modes, both bit orders, up to four
  chip selects, and the clock divided by 2 to 8192.
- **Every transfer ends,** also when the block does not answer: then it is `timeout`,
  after twice the time that the bytes take and 2 ms more. The next transfer begins clean.
- **A refusal when you attach a device** that the block cannot serve, not a failure later:
  `flash.error()` says `unsupported`, for example. A clock that it cannot hit exactly is
  no refusal; it takes the next slower one, and `clock_hz()` tells which.
- **A model of the block,** `sifive::testing::spi_model`, for tests on a PC.

It allocates nothing. Several devices share it: one transfer runs, seven more can wait,
and one too many ends at once with `no_buffer_space`.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

<!-- example: examples/sifive_flash.cpp -->
```cpp
// Asks the flash chip on a SiFive board what it is, over a model of the board's SPI block.
#include <algorithm>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sifive/spi.hpp>
#include <vtr/sifive/testing/spi_model.hpp>

namespace spi = vtr::spi;

vtr::task<void> show_chip(spi::device auto& flash, vtr::lease buffer) {
  buffer.append(4)[0] = std::byte{0x9f}; // "who are you?", and room for three bytes
  const auto done = co_await flash.transfer(std::move(buffer), spi::message::write_read(1, 3));
  if (!done.status) {
    std::puts("the bus failed");
    co_return;
  }
  const auto id = done.buffer.bytes().subspan(1);
  const auto number = [&](int i) { return std::to_integer<unsigned>(id[i]); };
  std::printf("maker %02x, type %02x, %u MiB\n", number(0), number(1), (1u << number(2)) >> 20);
}

// The bench: a flash chip that knows this one question.
struct flash_chip final : spi::sim::target {
  unsigned sent = 0;
  void select(const spi::device_config&, std::uint32_t) noexcept override { sent = 0; }
  std::uint32_t exchange(std::uint32_t) noexcept override {
    constexpr std::uint32_t answer[] = {0xff, 0x9d, 0x60, 0x19};
    return answer[std::min(sent++, 3u)];
  }
};

int main() {
  constexpr std::uint32_t input_hz = 500'000'000; // the clock that feeds the block
  vtr::sifive::testing::spi_model block(input_hz);
  flash_chip chip;
  block.connect(0, chip);

  // On a board: vtr::regs::mmio_bus<>(0x10040000) for the first, a clock of the board's.
  vtr::sifive::spi_controller controller(block.registers.bus(), block.clock,
                                         {.input_hz = input_hz, .flash_interface = true});
  auto flash = controller.attach({.chip_select = 0, .max_hz = 50'000'000});
  if (!flash)
    return 1;

  vtr::fixed_buffer_pool<64, 1> buffers;
  vtr::start_detached(show_chip(*flash, buffers.try_acquire()));
  while (controller.in_flight() != 0)
    if (!controller.poll()) // moves bytes, and resumes a task whose transfer has ended
      block.advance_to(std::min(block.next_due(), controller.next_due()));
}
```

<!-- output: examples/sifive_flash.out -->
```text
maker 9d, type 60, 32 MiB
```

`write_read(1, 3)` sends one byte and reads three; they arrive in the same buffer, behind
the one that was sent. The program ends with the task because `in_flight()` is 0 then. A
task that also waits for the time, a reading each second, runs on
`vtr::exec::run(executor, ..., idle, controller)`, as in the demo below.

**For a device on another chip select, say how many there are.** `.chip_selects = 2`,
beside `.input_hz`, allows 0 and 1. Without it the block has one, and `attach` refuses
`.chip_select = 1` with `invalid_argument`.

For what is in the flash chip, take
[`spi-nor`](../../libraries/storage/spi-nor/README.md): it reads, erases and writes, over
any `spi` controller.

### On a board

A whole program for `sifive_u` is
[`spi_nor_demo.cpp`](../../platforms/riscv32-virt/demo/spi_nor_demo.cpp). This boots it:
`tools/check.py test -p qemu-riscv32 rv_spi_nor_sifive_u_qemu`. What differs from the
program above:

- **The registers** are `vtr::regs::mmio_bus<>(0x10040000)`, the address of the first
  block.
- **`flash_interface`** is true for the first two blocks of the FU540, whatever hangs on
  them, and false for the third. These two read a flash chip by themselves after a reset,
  and the driver turns that off. If you say false of one of them, every transfer is
  `timeout`. **So the program must not run from that flash:** it has to be in RAM before
  the driver starts.
- **`input_hz` is the rate that your boot code has set,** not a constant of the chip. The
  board's crystal has 33.33 MHz, and the boot code makes the rest of it. With a wrong
  number the flash chip gets another clock than you asked for, perhaps too fast a one, and
  the limits on time are wrong, too.
- **Leave out `.clears_write_latch = false`,** which the demo passes to `spi-nor`. It is
  for QEMU's flash chip. On a real one it turns off the check that a write was done, and a
  write that failed then counts as done.
- **The program must not sleep during a transfer.** The block raises no interrupt here, so
  a processor that sleeps wakes when the transfer's time has run out. The block has sent
  up to 8 bytes by itself then: a short transfer is only late, by some 2 ms, and a longer
  one is `timeout`. The demo has an idle source of ten lines, which sleeps only when
  `in_flight()` is 0.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Nothing wakes a sleeping core" breaks 2: with a plain idle source a transfer of up to 8
  bytes takes 2 ms in place of microseconds, and a longer one is `timeout`. Nothing says
  why. Wanted: the block's interrupt.
- `auto flash = controller.attach({.chip_select = 0, .max_hz = 50'000'000});` breaks 2:
  with `.chip_select = 1` it compiles and is refused when it runs, until the program says
  `.chip_selects = 2` elsewhere. Wanted: a count that has to be given.
- "two and four data lines" breaks 4: a flash chip is read over one line, at a quarter of
  what it can do.
