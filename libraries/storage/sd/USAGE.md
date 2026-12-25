# sd: the memory card in your board's slot

Your board has a slot for an SD card and no operating system. A card wants to be woken in
a dozen steps, at a crawl, before it says how large it is. Then somebody pulls it out
while you write, and puts in another one. This library does the steps, gives you the card
as a disk of blocks, and does not go on writing when it finds another card in the slot.

Under Linux or Windows the card is a file already, and in a PC's reader it is a USB stick:
this library is of no use there. It needs a slot whose controller has a driver here ([see
below](#where-it-works-today)), and does not speak to the cheap modules that put a card on
an SPI bus. No real card has been in one of our slots yet. If the maker of your board
gives you a driver for its slot, that one has met many. Take this one where there is none,
or to try your program on a card that is pulled out when you say so.

## A first program

Which card is it, how large, how fast, and was it ever used? The card is a simulated one:

<!-- example: examples/sd_first.cpp -->
```cpp
// Shows what card is in the slot, slowly and at high speed, and then what an empty slot says.
// The card is a simulated one.
#include "card_facts.hpp"

#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sd/high_speed.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sim/world.hpp>

namespace sd = vtr::sd;

int main() {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  sd::testing::sim_card in_slot({.blocks = 65536});
  in_slot.block(0)[510] = std::byte{0x55};
  in_slot.block(0)[511] = std::byte{0xaa};
  sd::testing::sim_host slot(in_slot); // the controller: on a board, a driver from hal/

  sd::card card(slot, loop);
  vtr::exec::run(loop, card_facts::show(card, std::printf), world, slot);

  sd::high_speed_card fast(slot, loop); // for a controller that can do it
  vtr::exec::run(loop, card_facts::show(fast, std::printf), world, slot);

  in_slot.removed = true;
  vtr::exec::run(loop, card_facts::show(fast, std::printf), world, slot);
}
```

The questions are in `card_facts.hpp`, beside it, and are the same for a real card:

<!-- example: examples/card_facts.hpp -->
```cpp
// Asks a memory card who made it, how large and how fast it is, and whether it was ever used.
// It only reads.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/error.hpp>
#include <vtr/sd/card.hpp>

namespace card_facts {

// The memory for a block starts at a multiple of 4. The alignment is the type's: GCC 14
// ignores an alignas on a variable of a coroutine.
struct alignas(4) sector {
  std::array<std::byte, 512> bytes;
};

// `card`: an sd::card or an sd::high_speed_card. `print` takes what printf takes.
template <class Card, class Print>
vtr::task<void> show(Card& card, Print print) {
  if (const auto found = co_await card.init({}); !found) {
    print("no use of a card here: %s\n", vtr::errc_name(found.error()));
    co_return;
  }
  const vtr::sd::card_info& info = card.info();
  const vtr::sd::cid_info name = vtr::sd::parse_cid(info.cid); // what its maker wrote in it
  print("card %s, maker %02x, number %08x\n", name.product, name.manufacturer, name.serial);
  print("%u MB, %u MB a second at most\n", static_cast<unsigned>(info.blocks * 512 / 1'000'000),
        info.clock_hz / 8 * info.bus_width / 1'000'000);

  sector first;
  try {
    const auto read = co_await card.read_blocks(0, 1, vtr::lease::borrow(first.bytes));
    read.status.value();
    const bool marked = first.bytes[510] == std::byte{0x55} && first.bytes[511] == std::byte{0xaa};
    print("%s\n", marked ? "it has a partition table or a file system"
                         : "block 0 has no mark: it is new, or damaged");
  } catch (const vtr::failure& e) {
    print("it cannot be read: %s\n", e.what());
  }
}

} // namespace card_facts
```

Together they print:

<!-- output: examples/sd_first.out -->
```text
card SDSIM, maker 02, number 12345678
33 MB, 12 MB a second at most
it has a partition table or a file system
card SDSIM, maker 02, number 12345678
33 MB, 25 MB a second at most
it has a partition table or a file system
no use of a card here: not connected
```

`sd::card` runs any card at up to 25 MHz. `sd::high_speed_card` goes to 50 MHz where the
card and the slot can, and falls back after three failed requests in a row. The megabytes
are what the wires carry at that clock. A card may be slower.

`not connected` means that no card answers. Where the controller has a switch that feels
the card, the slot is empty. Many slots have none, as on every Raspberry Pi, and there an
MMC card, which is silent to an SD card's commands, gives the same answer. So ask the
person: is a card in, and is it an SD card?

`init` and `read_blocks` return their errors in two ways: the first in its result, the
second by a throw. `read_blocks` takes the first block, how many, at most 128, and the
memory that you `borrow` it. That memory starts at a multiple of 4, because controllers
move words of 4 bytes, and the card refuses it otherwise. One from the heap does. Link
`vtr::sd`, `vtr::executor` and, for the simulated time, `vtr::simulation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Write to a file that a PC can open

A weather station adds a line every hour. Its owner takes the card out between two lines,
reads it on his PC, and puts it back, or another one. The card is the station's own.
[fat](../fat/USAGE.md) makes the file, and [partition](../partition/USAGE.md) finds where
on the card the file system is:

<!-- example: examples/sd_log.cpp#add -->
```cpp
using part_type = vtr::block::slice<card_type>;

// Looks for the card that is in the slot now. Returns its first partition, which is where a
// shop's card has its file system, or the whole card when it has no partitions.
vtr::task<part_type> find_card(card_type& card) {
  (co_await card.init({})).value();
  std::vector<std::byte> memory(512);
  vtr::lease buffer = vtr::lease::borrow(memory);
  const auto table = (co_await vtr::partition::read_table(card, buffer)).value();
  if (table.count == 0)
    co_return part_type(card, 0, card.geometry().block_count);
  co_return part_type(card, table.parts[0].first, table.parts[0].count);
}

vtr::task<std::expected<void, fat::error>> append(fat::volume<part_type>& volume,
                                                  std::string& line) {
  auto file = co_await volume.open("/weather.csv", {.create = true});
  if (!file)
    co_return std::unexpected(file.error());
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));
  bytes.commit(static_cast<std::uint32_t>(line.size()));
  const auto written = co_await volume.write(*file, file->size, std::move(bytes));
  if (!written.first)
    co_return std::unexpected(written.first.error());
  co_return std::expected<void, fat::error>{};
}

// Adds a line to /weather.csv on that card. All is written before the end, and nothing is
// remembered, so between two calls the card may be taken out. Throws
// std::bad_expected_access when it did not work.
vtr::task<void> add_line(card_type& card, std::string line) {
  part_type part = co_await find_card(card);
  std::vector<std::byte> sectors(8 * 512);
  fat::volume<part_type> volume;
  (co_await volume.mount(part, sectors)).value();
  if (volume.needs_repair()) { // a write was broken off, ours or another's
    std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(volume.geometry()));
    fat::repair_report done;
    (co_await fat::repair(volume, bitmap, &done)).value();
    std::printf("repaired the card, %u files lost their end\n", done.tails);
  }
  const auto written = co_await append(volume, line);
  const auto closed = co_await volume.unmount(); // always, or a good card stays marked
  written.value();
  closed.value();
}
```

Three things make this work:

- **It opens the card anew each time**, and closes it before the end. A card that was
  changed on the PC meanwhile is read again, and nothing old is written over it.
- **It never formats.** A card without a FAT file system may be full of something else.
- **It always closes**, also when the card is full or the file cannot be opened. A volume
  that was not closed is marked, and has to be repaired before the next write.

**Do not repair a card that is not yours alone.** The mark may come from a camera or a PC
that was cut off in the middle of a film. The repair makes the file system whole, and for
that it gives away what belongs to no file yet: such as that film, which a PC might have
saved. On a card that others use, say that it needs a PC, and write nothing. `repair` says
in its report how many files lost an end, and with an option it [keeps
those](../fat/USAGE.md#when-the-power-goes).

When the card is pulled in the middle of a write, the lines from before are there. The new
one may be lost, or be there although the station called it lost. The PC should check such
a card before it writes to it.

What did not work is reported, and the station goes on:

<!-- example: examples/sd_log.cpp#hour -->
```cpp
vtr::task<void> hour(card_type& card, std::string line) {
  try {
    co_await add_line(card, line + "\n");
    std::printf("%s written\n", line.c_str());
  } catch (const std::bad_expected_access<vtr::errc>& e) {
    std::printf("%s lost, no use of a card: %s\n", line.c_str(), vtr::errc_name(e.error()));
  } catch (const std::bad_expected_access<fat::error>& e) {
    std::printf("%s lost, %s\n", line.c_str(),
                e.error() == fat::error::not_fat ? "the card has no FAT file system"
                                                 : "the card fails, or is full");
  } catch (const std::bad_expected_access<vtr::partition::error>& e) {
    std::printf("%s lost, %s\n", line.c_str(), vtr::partition::describe(e.error()));
  } catch (const std::exception& e) { // no memory
    std::printf("%s lost: %s\n", line.c_str(), e.what());
  }
}
```

The owner takes the card out before ten, puts in an empty one before eleven, and brings
the first one back before twelve:

<!-- output: examples/sd_log.out -->
```text
8:00,5 written
9:00,6 written
10:00,6 lost, no use of a card: not connected
11:00,7 lost, the card has no FAT file system
12:00,8 written
-- weather.csv
8:00,5
9:00,6
12:00,8
```

`card_type` is `sd::legacy::card`: fat and partition still want cards whose errors are
returned and not thrown. A shop's card of 64 GB or more has exFAT: for that there is
[exfat](../exfat/USAGE.md).

Opening the card for each line costs a dozen commands, and a card may take up to a second
to wake. When you write often, keep it open as long as nobody can reach the slot, and read
on.

## Keep a card in use

A program that keeps its card open meets more. This one reads a block again and again,
while things happen to the card:

<!-- example: examples/sd_trouble.cpp#read -->
```cpp
struct alignas(4) sector { // not a variable with alignas: GCC 14 ignores that in a coroutine
  std::array<std::byte, 512> bytes;
};

vtr::task<void> read(card_type& card, const char* when) {
  sector block;
  const char* said = "read";
  try {
    const auto done = co_await card.read_blocks(7, 1, vtr::lease::borrow(block.bytes));
    done.status.value();
  } catch (const vtr::failure& e) {
    said = e.what();
  }
  std::printf("%-26s %s\n", when, said);
  if (!card.ready()) { // what the program remembers is of a card that is gone
    const auto found = co_await card.init({});
    std::printf("%-26s %s\n", "  so init():", found ? "a card" : vtr::errc_name(found.error()));
  }
}
```

<!-- output: examples/sd_trouble.out -->
```text
before init():             closed
  so init():               a card
a good card:               read
a bit lost on the way:     I/O failure
again:                     read
pulled and put back:       timed out
again:                     read
another card:              timed out
again:                     not found
  so init():               a card
and then:                  read
no card:                   timed out
again:                     not found
  so init():               not connected
a card again:              closed
  so init():               a card
and then:                  read
```

- **A bad transfer** throws, and the next one is tried as if nothing had happened.
- **The same card, put back**, costs one failed request. The next one finds the card by
  its number and goes on. If a request came while it was out, the card counts as another
  one.
- **Another card** costs one failed request too, and the second one says `not found`. From
  then on `ready()` is false, and `exchanged()` true. So look after every failure, not
  only after the first. Whatever you know of the old card, a file system for one, is of no
  use now: throw it away without writing.
- **No card** looks the same as another one, and `init` fails until there is one. After
  such an `init` the requests say `closed`, and `exchanged()` is false again. This is why
  the program asks `ready()`: it calls `init` until a card is there.

The number is the card's own, from its maker. Some cheap cards of one kind have the same
one, and count as one card.

**The little lock on the side of a card is looked at only if you ask for it.** The card
does not know how its lock stands; only a slot with a wire for it does. If the board has
that wire, and the controller tells (`sdhci::host` does, the Pi's `sdhost` cannot), put
`sd::obeys_lock<...>` around the slot's type. A locked card can then only be read: a
write throws, with the code `read_only`. Without the wire do not: every card may then
look locked.

**A card that was changed on a PC and put back is the same card.** Nothing here notices
it. A file system that was open meanwhile then writes over it from what it remembers. If
your slot can be reached, close the file system when you do not need it, as the weather
station does.

## Put it on a board

This is the slot of a Raspberry Pi 3 without an operating system. `card_facts::show` is
the function from the beginning:

<!-- example: examples/sd_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// The loop asks again and again in place of sleeping.
struct never_idle {
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

// `clock_hz` is the rate of the controller's own clock, which the firmware knows.
bool show_card_on_pi(std::uint32_t clock_hz, int (*print)(const char*, ...)) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::card_sdhci))
    return false;
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  vtr::sdhci::host<vtr::sdhci::bcm2835_emmc<registers>> slot; // the Pi's needs its name
  if (!slot.init(registers(0x3f30'0000), vtr::time::clock_ref(clock),
                 {.base_clock_hz = clock_hz, .card_detect_broken = true}))
    return false;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::sd::high_speed_card card(slot, loop);
  never_idle idle;
  vtr::exec::run(loop, card_facts::show(card, print), idle, slot);
  return true;
}
```

It is compiled for the Pi's processor and has not run. A demo that reads, writes and
checks runs in QEMU, on the same controller:

<!-- expected: ../../../platforms/rpi-3b/CMakeLists.txt#rpi_3b_sd_qemu -->
```text
sd: blocks read and checked: 337
sd: write and read-back of 2 blocks ok
sd demo ok
```

The Pi usually starts from this very card. Reading does no harm. Writing to it can cost
you what it starts from: use another card for your tests.

`clock_hz` comes from the firmware
([`firmware::clock_rate`](../../../hal/bcm2835/README.md)), and with too low a number the
card runs too fast. Nobody has seen the high speed work on a real Pi: with `sd::card` in
place of `sd::high_speed_card` you leave it out. `never_idle` keeps the processor busy.
The demo waits for the controller's interrupt instead.

### Where it works today

| Slot | |
|---|---|
| Raspberry Pi 3, through [sdhci](../../../hal/sdhci/README.md) | in QEMU |
| Raspberry Pi 3, through the [other controller](../../../hal/bcm2835/README.md), when the first one has the Wi-Fi | in QEMU, at up to 25 MHz |
| An SDHCI controller on PCI | in QEMU, with DMA |
| Any real board | not tried |
| A PC's card reader | no: it is a USB device, see [usb](../../platform/usb/USAGE.md) |
| A card module on SPI wires | no |

QEMU's card answers at once and never has a bad contact. What a bad one does was tried on
the simulated card only.

For a controller of your own, write a class that fits `sd::host_controller`, in
`vtr/sd/sd.hpp`. The comment there says what each function has to do.

## When it goes wrong

`init` returns the reason, and `vtr::errc_name` has a text for it. Reads and writes throw
a `vtr::failure` with a text.

- **`timed out`**: no answer, at most after a second: the card was pulled out, or stays
  busy.
- **`I/O failure`**: the bytes came damaged, or the card says that it failed.
- **`not connected`**: no card answers. The slot is empty, or an MMC card is in it.
- **`not found`**: the card is gone, or another one is there.
- **`unsupported`**, from `init`: a card answers, and cannot be used here.
- **`closed`**: the last `init` did not succeed, or is still running.
- **`invalid argument`**: past the end, no blocks or more than 128, too little memory, or
  memory that does not start at a multiple of 4.

After a read that threw, do not use what is in the memory. After a write that threw, its
blocks may be old, new or some of each. A finished write is on the card: this library asks
it until it is done. There is no cache in between to flush.

One request at a time: a second one gets `no_buffer_space` in its `status`, at once. This
is returned, not thrown, and so is `canceled`. `.value()` on them throws
`std::bad_expected_access`, which a `catch` for `vtr::failure` does not see.

`alignas(4)` in front of a variable in a coroutine does nothing with GCC 14. Put it on a
type, as `sector` in `card_facts.hpp`.

## What it costs

`sd::card` allocates nothing but the frames of its coroutines. A read holds 1,336 bytes of
them with GCC and 1,944 with Clang, and one that has to find a lost card again up to
5,848. [The README](README.md#limits-and-frames) has the table, and a test holds it.

## Testing your program

`sim_card` is a card in memory and `sim_host` its slot. A test can do to them what happens
to cards:

- `in_slot.removed = true` pulls the card out;
- `in_slot.power_cycle()` is a card that was out and is back, and with another
  `in_slot.o_.serial` before it is another card;
- `in_slot.data_crc_errors = 1` damages the next block on the way;
- `in_slot.block(7)` is what the card holds.

For a power cut in the middle of a write, test on [block](../block/USAGE.md)'s disk.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The hard part is cards that come and go. The station above was pulled at each of the 33
commands of a line, on a simulated card, and no older line was ever lost. No real card has
been in a slot yet.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `if (const auto found = co_await card.init({}); !found) {` breaks 2: this returns its
  error, and the read below it throws. Wanted: `co_await card.init();`, which throws.
- `struct alignas(4) sector {` breaks 1: the reader has to know what the controller wants.
  Wanted: a card that takes any memory, or a buffer from it.
- `using card_type = sd::legacy::card<slot_type, vtr::exec::executor>;` breaks 1: a file
  system needs the card of yesterday. Wanted: `sd::card`.
- `vtr::task<part_type> find_card(card_type& card) {` breaks 4: finding the file system on
  a card is ten lines in each program. Wanted: `co_await fat::first_of(card)`.
- `if (!card.ready()) { // what the program remembers is of a card that is gone` breaks 4:
  a program asks after each failure. Wanted: `co_await card.changed()`, to wait for.
- `struct never_idle {` breaks 4: each board without an interrupt writes this. Wanted: one
  in the library.
- "SPI mode, card removal events" breaks 4: the cheap modules on SPI wires do not work,
  and a card's coming and going is found only by asking it. Wanted: both.
- "UHS modes (1.8 V signalling, tuning)" breaks 4: a fast card runs at a quarter of its
  speed or less. Wanted: 1.8 V where the board has it.
