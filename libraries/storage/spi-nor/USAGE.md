# spi-nor: keep data in the flash chip with eight legs

It sits on nearly every board, holds a few megabytes and costs less than a coffee. To use
one you look up its size, its erase units, its times and its commands, and next year the
shop sells another. This library asks the chip instead. It then erases, writes and reads
it, waits for each step without stopping your other tasks, and notices most of what goes
wrong.

On Linux the kernel does this, and gives you `/dev/mtd0`. This library is for a board with
no operating system, or whose bus is yours. If your program may stand still while a chip
erases, the maker's own example code is shorter. Other drivers without a system exist,
such as SFUD, and have met real chips, which this one has not. Take this one if you have
tasks that must go on meanwhile, or want to test on a chip that fails when you say so.

## A first program

What chip is this, and what is on it? The question goes to a simulated chip, and then to
an empty socket:

<!-- example: examples/spi_nor_first.cpp -->
```cpp
// Shows what flash chip is on the bus, and then what an empty socket looks like.
#include "bench.hpp"
#include "chip_facts.hpp"

#include <algorithm>
#include <array>
#include <cstdio>

int main() {
  bench on;
  constexpr std::array start{std::byte{'v'}, std::byte{'t'}, std::byte{'r'}, std::byte{'1'}};
  std::ranges::copy(start, on.cells.begin()); // what an earlier program left there

  bench::chip_type chip(on.loop, on.line, on.buffers);
  on.run(chip_facts::show(chip, std::printf));

  on.bus.connect(0, nullptr); // no chip any more
  on.run(chip_facts::show(chip, std::printf));
}
```

The question itself is in `chip_facts.hpp`, beside it, and works for any chip and any bus:

<!-- example: examples/chip_facts.hpp -->
```cpp
// Asks an SPI flash chip what it is, and shows the beginning of what it holds. It writes nothing.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/spi_nor/device.hpp>

namespace chip_facts {

inline const char* maker(std::uint8_t code) {
  switch (code) {
  case 0x01:
    return "Infineon or Spansion";
  case 0x20:
    return "Micron or ST";
  case 0x9d:
    return "ISSI";
  case 0xc2:
    return "Macronix";
  case 0xc8:
    return "GigaDevice";
  case 0xef:
    return "Winbond";
  default:
    return "a maker that I do not know";
  }
}

// `print` takes what printf takes.
template <class Spi, class Buffers, class Print>
vtr::task<void> show(vtr::spi_nor::device<Spi, Buffers>& chip, Print print) {
  try {
    const auto opened = co_await chip.open();
    opened.value();
    const vtr::flash::geometry size = chip.geometry();
    print("%s, %u KiB, erased by %u bytes%s\n", maker(chip.id().manufacturer),
          static_cast<unsigned>(size.bytes / 1024), static_cast<unsigned>(size.erase_unit),
          chip.read_only() ? ", protected" : "");

    std::array<std::byte, 8> start;
    const auto read = co_await chip.read(0, start.size(), vtr::lease::borrow(start));
    read.status.value();
    print("it begins with");
    for (const std::byte b : start)
      print(" %02x", std::to_integer<unsigned>(b));
    print("\n");
  } catch (const vtr::failure& e) {
    print("no use of this chip: %s\n", e.what());
  }
}

} // namespace chip_facts
```

<!-- output: examples/spi_nor_first.out -->
```text
Winbond, 1024 KiB, erased by 4096 bytes
it begins with 76 74 72 31 ff ff ff ff
no use of this chip: not connected
```

The size comes from a table in the chip, called SFDP, and not from a list of ours. The
maker's code is the only thing that `maker` had to look up. A chip without a table is
refused: the driver does not guess.

**Is it the chip that your board starts from, and larger than 16 MiB?** Then `open` alone
may change something. Some of these chips are switched to addresses of four bytes, and
stay so. The board's own start asks with three, and reads the wrong place until the chip
was without power. [The README](README.md#known-hazards) says which.

`bench.hpp` makes the simulated bus and chip:

<!-- example: examples/bench.hpp -->
```cpp
// A simulated flash chip on a simulated SPI bus, for the examples: 1 MiB, erased by 4 KiB, with
// the times that Winbond's data sheet gives. On a board there is a real bus in its place
// (spi_nor_pi.cpp).
#pragma once

#include <cstddef>
#include <utility>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/spi_nor/device.hpp>
#include <vtr/spi_nor/testing/model.hpp>
#include <vtr/spi_nor/testing/sfdp_image.hpp>

struct bench {
  using bus_type = vtr::spi::sim::controller<1>;
  using chip_type = vtr::spi_nor::device<bus_type::device_type, vtr::paged_buffer_pool<>>;

  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  bus_type bus;
  bus_type::device_type line = bus.attach({.max_hz = 50'000'000}).value();
  vtr::paged_buffer_pool<> buffers{vtr::spi_nor::whole_page_buffer};

  // The table that the chip answers with, and what it does.
  vtr::spi_nor::testing::sfdp_image table{{
      .bytes = 1 << 20,
      .erases = {{{.exponent = 12, .opcode = 0x20, .typical = {.count = 2, .unit = 1}}}},
  }};
  static constexpr vtr::spi_nor::duration_range erase{vtr::time::milliseconds(45),
                                                      vtr::time::milliseconds(400)};
  static constexpr vtr::spi_nor::part behaviour{
      .bytes = 1 << 20, .erases = {{{.bytes = 4096, .opcode = 0x20, .takes = erase}}}};
  std::vector<std::byte> cells = std::vector<std::byte>(1 << 20, std::byte{0xff});
  vtr::spi_nor::testing::model part{
      vtr::time::clock_ref(clock), cells, {.sfdp = table.bytes(), .chip = behaviour}};

  bench() { bus.connect(0, &part); }

  // The bus runs in the world's time.
  struct in_time {
    bench& on;
    bool poll() noexcept {
      on.bus.advance_to(on.world.now());
      return on.bus.poll();
    }
    [[nodiscard]] vtr::time::instant next_deadline() const noexcept { return on.bus.next_due(); }
  };
  void run(vtr::task<void> work) {
    in_time transfers{*this};
    vtr::exec::run(loop, std::move(work), world, transfers);
  }
};
```

The driver takes three things. `loop` runs its tasks. `line` is the bus with this chip's
wire and speed. From `buffers` it takes the memory for one transfer at a time, of
`whole_page_buffer` bytes. This pool grows as needed. All three must outlive the driver.
Link `vtr::spi-nor`, `vtr::pools` for the buffers, and `vtr::simulation` for the bench.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Write and check a new program

The chip holds the program that a board starts from, and a new one has to go in. `put`
erases, writes, and then reads everything back:

<!-- example: examples/spi_nor_update.cpp#put -->
```cpp
enum class outcome { good, differs };

// Writes `image` at `offset`, which is a multiple of the erase unit. What stood in the erase
// units it touches is gone, behind the image's end too.
template <vtr::flash::device Flash>
vtr::task<outcome> put(Flash& flash, std::uint64_t offset, std::span<const std::byte> image) {
  const vtr::flash::geometry size = flash.geometry();
  if (image.empty() || size.erase_unit == 0)
    throw std::length_error("an empty image, or a chip that is not open");
  const std::uint64_t units = (image.size() + size.erase_unit - 1) / size.erase_unit;
  const auto erased = co_await flash.erase(offset, units * size.erase_unit);
  erased.value();

  std::vector<std::byte> memory(size.erase_unit); // whole program units, whatever these are
  for (std::size_t at = 0; at < image.size(); at += memory.size()) {
    const auto part = image.subspan(at, std::min(memory.size(), image.size() - at));
    std::ranges::fill(memory, std::byte{0xff});
    std::ranges::copy(part, memory.begin());
    vtr::lease bytes = vtr::lease::borrow(memory);
    bytes.commit(static_cast<std::uint32_t>(memory.size()));
    const auto programmed = co_await flash.program(offset + at, std::move(bytes));
    programmed.status.value();
  }
  // The chip said that all went well. Whether it did is another question.
  for (std::size_t at = 0; at < image.size(); at += memory.size()) {
    const auto part = image.subspan(at, std::min(memory.size(), image.size() - at));
    const auto read = co_await flash.read(offset + at, static_cast<std::uint32_t>(part.size()),
                                          vtr::lease::borrow(memory));
    read.status.value();
    if (!std::ranges::equal(part, read.buffer.bytes()))
      co_return outcome::differs;
  }
  co_return outcome::good;
}
```

**It erases what is there, in whole erase units.** With an image of 5,000 bytes and units
of 4,096, 8,192 bytes are gone. Do not put anything else that you need into the last unit.
If the power goes in the middle, the place holds neither the old program nor the new one.
So write to a second place, and only then change which of the two is started.

Reading back finds what the chip does not report. It says that the bytes are there now,
not that the image was the right one: a checksum from whoever sent it says that.

Your memory goes to the chip as a lease: `borrow` names it, and `commit` says how many of
its bytes are filled. `read` takes any place and length. `erase` wants whole erase units
and refuses anything else, and `program` whole program units.

`put` works on any `flash::device`. For settings, and for logs, see
[flash](../flash/USAGE.md).

## Put it on a board

This is a Raspberry Pi 3 without an operating system. The chip is on the pins 19, 21, 23
and 24 of its header, and needs ground and 3.3 volts besides (look at its data sheet: some
take 1.8, and none takes 5). Its legs WP# and HOLD# belong to 3.3 volts too:

<!-- example: examples/spi_nor_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// The loop asks again and again in place of sleeping.
struct never_idle {
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided.
bool show_chip_on_pi(std::uint32_t core_hz, int (*print)(const char*, ...)) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::spi0))
    return false;
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::spi0 bus(registers(0x3f20'4000), clock, {.core_hz = core_hz});
  auto line = bus.attach({.chip_select = 0, .max_hz = 25'000'000});
  if (!line)
    return false;

  vtr::paged_buffer_pool<> buffers{vtr::spi_nor::whole_page_buffer};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::spi_nor::device chip(loop, *line, buffers);
  never_idle idle;
  vtr::exec::run(loop, chip_facts::show(chip, print), idle, bus);
  return true;
}
```

This function has been compiled and not run. `core_hz` is the Pi's core clock. With too
low a number the bus runs too fast. [The spi
guide](../../platform/spi/USAGE.md#put-it-on-a-board) says where it comes from, and how to
hold it still. `never_idle` keeps the processor busy: a program that also waits for other
things has an interrupt for that.

Start slowly, with 1 MHz, if the wires are long.

### Where it works today

| Board | |
|---|---|
| QEMU's `sifive_u` (RISC-V), with its chip of 32 MiB | yes: a test writes in two places, reads back, and compares the whole chip's file |
| QEMU's Raspberry Pi 3, with its Winbond chip of 1 MiB | not tried with this driver |
| A real Raspberry Pi 3 | not tried |
| Pi 5, or a chip with a DesignWare SPI block | there are bus drivers ([rp1](../../../hal/rp1/README.md), [designware](../../../hal/designware/README.md)); not tried together |
| Linux's `/dev/spidev0.0` | no |

The test on `sifive_u` prints:

<!-- expected: ../../../platforms/riscv32-virt/CMakeLists.txt#rv_spi_nor_sifive_u_qemu -->
```text
flash: part 9d 70 19, 32768 KiB, erased by 4096
flash demo ok
```

No real chip has been tried. What real chips do has been read in two data sheets and in
Linux's driver, and is in the simulated chip. QEMU's chips leave a bit set that real ones
clear, so for QEMU the driver needs `{.clears_write_latch = false}`. Do not set that for a
real chip: it switches a check off.

## When it goes wrong

A failure is thrown, as a `vtr::failure` with a text. `put` met these, on a chip that was
told to misbehave (`update` calls `open` and `put`, and prints how it ended):

<!-- example: examples/spi_nor_update.cpp#faults -->
```cpp
on.part.fail_next(spi_nor::testing::fault::flagged); // the next erase fails, and says so
on.run(update(chip, program));

on.part.fail_next(spi_nor::testing::fault::silent); // it fails, and says that all is well
on.run(update(chip, program));

on.part.stick(); // it never gets done
on.run(update(chip, program));
on.part.unstick();

on.part.protect(0, 1 << 20, 0x1c); // someone has locked it
on.run(update(chip, program));
```

<!-- output: examples/spi_nor_update.out -->
```text
written, and read back
446 ms for 30,000 bytes
failed: I/O failure
it does not hold what I wrote
failed: timed out
failed: read-only
```

"It does not hold what I wrote" is the line to remember. The chip failed, said that all
was well, and only the reading back found it.

From `open`:

- **`not connected`**: all ones or all zeros came. No chip, no power, or a wrong wire.
- **`unsupported`**: a chip answers, but its table is missing or cannot be used, or came
  damaged over a bad wire. `chip.table()` often says more. If you know the chip,
  `device_config::correct` can fill in what the table does not say.
- **`timed out`**: it was busy for more than five seconds.

Later:

- **`read-only`**: a protection bit is set. The driver never changes it, and refuses to
  write anywhere, although the bit may protect only a part. Reading works.
  `chip.protection()` gives the bits. If your chip's data sheet says that one of them
  protects nothing, leave it out of `protection_bits` in the configuration.
- **`closed`**: the last `open` did not succeed, or it came while this was under way.
- **`I/O failure`** and **`timed out`** from an erase or a write: that range is now
  undefined. Erase it again before you use it. A busy chip may need a while until it takes
  that.
- **The same from a read**: nothing in the chip has changed. Read again, and erase
  nothing.

A result can also be a value: `no_buffer_space` from a pool that does not grow, and
`canceled`. `.value()` on them throws `std::bad_expected_access`, which a `catch` for
`vtr::failure` does not see. Without `.value()`, nobody sees them at all.

**A chip that is pulled out reads as erased.** Reads do not notice it: all ones come from
an empty socket, and from an erased chip. A write or an erase to it fails. But when the
power only blinks in the middle of an erase, the chip looks ready, and the erase may be
reported as good. The reading back finds that too.

**If the chip lost its power alone, call `open` again.** Whatever was under way in another
task then ends with the text for `closed`. A first part of such a write or erase is done,
and nobody knows how much: erase the range and write it again.

Some chips correct errors over 16 bytes, and must be written in such pieces. Their table
does not say so. Look in the data sheet for "ECC", and set `{.program_unit = 16}`.

## What it costs

The memory of the coroutine frames for each operation, and its time on the simulated chip.
With GCC, without optimization, and with Clang, optimized:

<!-- output: examples/spi_nor_cost.gcc.out -->
```text
                 bytes of  microseconds
                 frames
nothing             160         0
open               3312       117
erase 4 KiB        2480     48001
program 4 KiB      2832      7124
read 4 KiB         1168       668
the driver: 320 bytes, and a buffer of 270 for each operation under way
```

<!-- output: examples/spi_nor_cost.clang.out -->
```text
                 bytes of  microseconds
                 frames
nothing             160         0
open               2128       117
erase 4 KiB        2128     48001
program 4 KiB      2128      7124
read 4 KiB         1360       668
the driver: 320 bytes, and a buffer of 270 for each operation under way
```

The first line is what any task costs in this loop. The memory is free again after each
operation. An operation of several pieces holds its buffer to the end. With a pool of two
buffers, a third long one at the same time ends with `no_buffer_space`.

The erase takes nearly all of the time, and other tasks run meanwhile. A read does not
wait for the whole of a long erase, but for the unit under way: 48 ms here. Real chips can
erase 64 KiB as one unit, and the driver uses that where it fits. A read can then wait for
the time that the data sheet gives for it, which may be a second or two. In a range that
is being erased, a read finds some units erased and others not.

## Testing your program

`bench.hpp` above is the test bench. The chip's bytes are in `on.cells`, so a test can put
something there or look. `on.part` is the chip:

- `fail_next(...)`, `stick()` and `protect(...)` are shown above;
- `on.bus.connect(0, nullptr)` pulls it out;
- `cut_at(n)` takes its power away in the middle of an erase or a write, after `n` others
  were done, and `power_on()` gives it back. Each erase unit and each page counts. Call
  `chip.open()` then.

What your code does after a power cut is found sooner on
[flash](../flash/USAGE.md#testing-your-program)'s `memory_device`. It takes the same code,
because both are a `flash::device`, and it tries many kinds of damage quickly.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The driver mistrusts the chip as it should, but no real chip has tested that yet, and it
uses one data line where most chips have four.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::paged_buffer_pool<> buffers{vtr::spi_nor::whole_page_buffer};` breaks 1: the
  caller brings the driver's own buffer. Wanted: `spi_nor::device chip(loop, line);`.
- `const auto opened = co_await chip.open();` breaks 2: whether there is a chip comes in
  two ways, a throw and a value to look at. Wanted: `co_await chip.open();`, which throws.
- `inline const char* maker(std::uint8_t code) {` breaks 4: the maker is a number. Wanted:
  `chip.id().maker()`.
- `vtr::task<outcome> put(Flash& flash, std::uint64_t offset, std::span<const std::byte> image) {`
  breaks 4: writing an image and checking it is what most programs do. Wanted: `co_await
  flash::write_checked(chip, offset, image)`.
- `struct never_idle {` breaks 4: each board without an interrupt writes this. Wanted: one
  in the library.
- "Two and four data lines" breaks 4: a read takes four times as long as it could. Wanted:
  a bus and a driver that use them.
- "changing the protection" breaks 4: a chip that comes locked stays locked. Wanted:
  `co_await chip.unprotect()`.
