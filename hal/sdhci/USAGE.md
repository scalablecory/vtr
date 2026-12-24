# sdhci: the SD card slot of a Raspberry Pi 3, without Linux

A Raspberry Pi starts from an SD card, and most of the card is empty. Your program, which
runs there without an operating system, could keep its settings on it, or write down what
it measures, and you read it at a PC afterwards. Between the program and the card is a
controller in the chip. Many chips have the same one, because the SD Association wrote
down what it does: an SD host controller, SDHCI for short. This library drives it, and
[`sd`](../../libraries/storage/sd/README.md) speaks with the card on top.

**On a computer that runs Linux, use a file.** Linux has both drivers, and has met more
bad cards than anybody. This is for a program that has the board to itself.

Where it works today:

| your slot | |
| --- | --- |
| QEMU's Raspberry Pi 3 (`raspi3b`) | yes: tests boot it, with a card and without |
| QEMU's `sdhci-pci`, in a virtual machine | yes, also with the controller fetching the data itself |
| a real Raspberry Pi 3 or Zero 2 W | not tried |
| a real Raspberry Pi 1, Zero or first 2 | the same controller, but nothing here starts on their 32-bit processors |
| a Raspberry Pi 4 or 5 | not tried; they have other controllers of this kind, and nothing here sets them up |
| the eMMC chip on a board, or a card at 100 MHz and more | no |

The driver has not met a real card yet.

## A first program

Which card is in the slot? This runs on your PC, where the slot and the card are models:

<!-- example: examples/sdhci_first.cpp -->
```cpp
// Which card is in the slot? Here the slot and the card are models.
#include "card_report.hpp"
#include "slot_bench.hpp"

#include <cstdarg>
#include <cstdio>

namespace {

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

vtr::task<void> look(bench& on) {
  vtr::sd::card card(on.host, on.loop);
  co_await report(card, &print);
}

} // namespace

int main() {
  slot_model slot;
  bench on{.slot = slot};
  if (!on.start()) {
    std::puts("the controller does not start");
    return 1;
  }
  on.run(look(on));

  slot.pull_card();
  on.run(look(on));
}
```

<!-- output: examples/sdhci_first.out -->
```text
SDSIM, serial number 12345678: 67 MB, 4 wires, 25 MHz
there is no card in the slot
```

`report` is a file of its own, and is the same on a board:

<!-- example: examples/card_report.hpp#report -->
```cpp
// What went wrong, for the person at the slot.
inline const char* why(vtr::io::error e) {
  using enum vtr::io::error;
  switch (e) {
  case not_connected:
    return "there is no card in the slot";
  case unsupported: // a slot that cannot tell whether a card is in it says this too
    return "no SD card answers: the slot is empty, or something else is in it";
  case timed_out:
    return "the card does not get ready";
  default:
    return "the card answers, and what it says makes no sense";
  }
}

// Greets the card, and says who it is. False if there is none that can be used.
template <class Card>
vtr::task<bool> report(Card& card, void (*print)(const char*, ...)) {
  const auto met = co_await card.init({});
  if (!met) {
    print("%s\n", why(met.error()));
    co_return false;
  }
  const vtr::sd::card_info& info = card.info();
  const vtr::sd::cid_info id = vtr::sd::parse_cid(info.cid);
  print("%s, serial number %08x: %u MB, %u wires, %u MHz\n", id.product, id.serial,
        static_cast<unsigned>(info.blocks * vtr::sd::block_bytes / 1'000'000), info.bus_width,
        info.clock_hz / 1'000'000);
  co_return true;
}
```

- **Two objects, one on the other.** `on.host` is the controller, this library's
  `vtr::sdhci::host`. `vtr::sd::card` is the card in it. It needs the loop for its time
  limits: a card that says nothing is given up after a second at most.
- **`init` greets whichever card is there.** The `{}` is where a program puts its way to
  cancel the wait. What `init` cannot do comes back as an error code. The calls after it
  throw when they fail.
- `4 wires` and `25 MHz` are what card and controller agreed on. That moves up to 12.5 MB
  in a second. The card says how much it does itself.

`bench`, from [`slot_bench.hpp`](examples/slot_bench.hpp), is the model's surroundings: a
clock, the loop that runs the program, and `host`. Link `vtr::sdhci`, `vtr::sd` and
`vtr::executor`.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Use the slot of a Raspberry Pi

<!-- example: examples/sdhci_pi.cpp#pi -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;
using slot_type = vtr::sdhci::host<registers>;

struct no_sleep { // the loop asks the slot again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> look(slot_type& slot, vtr::exec::executor& loop, bool& good) {
  vtr::sd::card card(slot, loop);
  good = co_await report(card, &vtr::aarch64::print);
}

// `clock_hz` is what drives the controller: the Pi's firmware knows it, and it is 250 MHz on QEMU.
bool card_in_pi(std::uint32_t clock_hz) {
  // The slot's six wires go to one of the chip's two controllers.
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::card_sdhci))
    return false;

  static vtr::aarch64::counter_clock clock;
  static vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  slot_type slot;
  if (!slot.init(registers(0x3f30'0000), vtr::time::clock_ref(clock),
                 {.base_clock_hz = clock_hz, .card_detect_broken = true}))
    return false;
  no_sleep idle;
  bool good = false;
  vtr::exec::run(loop, look(slot, loop, good), idle, slot);
  return good;
}
```

A test boots this on QEMU's Pi with a small card, and once without one:

<!-- expected: ../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_sd_qemu -->
```text
QEMU!, serial number deadbeef: 4 MB, 4 wires, 25 MHz
```

The function wants a start-up that has set the processor up and mapped the memory from
`0x3f00'0000` on as device memory. This repository's
[`aarch64-kernel`](../../platforms/aarch64-kernel/README.md) is one, and
[calls it](../../platforms/aarch64-kernel/demo/guides_sd_demo.cpp).

- **The slot has two possible controllers,** and `route` gives its wires to this one. The
  chip's other one is `bcm2835::sdhost`, and a `vtr::sd::card` takes that as well. On a Pi
  with Wi-Fi this one is also the only way to the Wi-Fi chip, so the card and the Wi-Fi
  cannot both have it.
- **`card_detect_broken` is true on a Pi:** nothing tells the controller whether a card is
  in. So an empty slot is found only because nobody answers.
- **The clock is a number that you must get right.** With one that is too low, the card
  runs too fast and its answers come out garbled. Ask the firmware:
  `firmware.clock_rate(pi::clock_id::emmc)`, with the `firmware` of
  [`bcm2835`'s guide](../bcm2835/USAGE.md).
- **The loop never sleeps here.** The controller has an interrupt, and a program that
  sleeps calls `host.poll()` when it comes, as
  [this one](../../platforms/aarch64-kernel/demo/sd_demo.cpp) does.
- On another board, `init(registers, clock)` without the braces is right when the
  controller says itself how fast its clock is and has a wire for the card. A chip whose
  slot needs power or clocks switched on wants that done before.

## Write a line to a file

A PC wants files on the card. [`fat`](../../libraries/storage/fat/USAGE.md) writes them,
on the partition that a card from a shop has. It takes the card as
`vtr::sd::legacy::card`, which returns its failures where `vtr::sd::card` throws them:

<!-- example: examples/sdhci_log.cpp#log -->
```cpp
namespace fat = vtr::fat;
using card_type = vtr::sd::legacy::card<bench::driver, vtr::exec::executor>;
using part_type = vtr::block::slice<card_type>;

// Adds a line to the end of a file on the card's first partition, and makes the file if it is not
// there. When this returns, the line outlives a power cut. `sectors` has room for eight blocks.
// Whatever fails throws std::bad_expected_access.
vtr::task<void> add_line(card_type& card, std::string path, std::string line,
                         std::span<std::byte> sectors) {
  vtr::lease block = vtr::lease::borrow(sectors);
  const auto table = (co_await vtr::partition::read_table(card, block)).value();
  part_type part(card, 0, card.geometry().block_count); // some cards have no partitions
  if (table.count != 0)
    part = part_type(card, table.partitions()[0].first, table.partitions()[0].count);

  fat::volume<part_type> volume;
  (co_await volume.mount(part, sectors)).value();
  fat::file log = (co_await volume.open(path, {.create = true})).value();
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));
  bytes.commit(bytes.tailroom()); // all of the line is to be written
  (co_await volume.write(log, log.size, std::move(bytes))).first.value();
  std::printf("%s has %u bytes now\n", path.c_str(), log.size);
  (co_await volume.unmount()).value();
}
```

It notes when a door opens:

<!-- example: examples/sdhci_log.cpp#door -->
```cpp
// Each time the door opens.
vtr::task<void> door_opens(card_type& card, std::string when) {
  static std::array<std::byte, 8UL * 512> sectors;
  try {
    co_await add_line(card, "/door.txt", when + " open\n", sectors);
  } catch (const std::exception& failed) {
    std::printf("nothing is written: %s\n", failed.what());
  }
}
```

<!-- output: examples/sdhci_log.out -->
```text
/door.txt has 11 bytes now
/door.txt has 22 bytes now
```

`card` has met the card before, with `co_await card.converted().init({})`. On the card is
then a file `door.txt` with two lines, for any PC.

- **`add_line` opens and closes the file system for each line.** That is the simple way to
  have every line safe, and wears the card more than it must. For many lines keep the
  volume open and call `sync`: [`fat`'s guide](../../libraries/storage/fat/USAGE.md) keeps
  a log for years, and says what a power cut can do.
- **On a Pi this is the partition that it starts from.** A file more does no harm. A
  mistake there, and the Pi does not start until you repair the card at a PC. Try it with
  a card that you can spare.
- For blocks without files, `card.write_blocks` and `card.read_blocks` take 512 bytes
  each, up to 128 blocks at once, one request at a time. A finished write is on the card.

## When it goes wrong

Somebody pulls the card, for one. This reads a block after each such event:

<!-- example: examples/sdhci_faults.cpp#again -->
```cpp
// Reads a block. Asks for the card anew when it is another one than before.
vtr::task<void> look(card_type& card, const char* after) {
  std::printf("%-20s ", after);
  try {
    if (card.exchanged() && !co_await card.init({})) {
      std::puts("no card yet");
      co_return;
    }
    (void)co_await card.read_blocks(0, 1, vtr::lease::borrow(storage));
    std::printf("read from card %08x\n", vtr::sd::parse_cid(card.info().cid).serial);
  } catch (const vtr::failure& failed) {
    std::printf("%s%s\n", failed.what(), card.exchanged() ? ": it is another card, or none" : "");
  }
}
```

This is a bad day for the slot:

<!-- example: examples/sdhci_faults.cpp#day -->
```cpp
card_type card(on.host, on.loop);
(void)co_await card.init({});
co_await look(card, "at first:");

on.slot.pull_card();
co_await look(card, "pulled out:");
on.slot.put_card();
co_await look(card, "put back:");

on.slot.pull_card();
on.slot.card.o_.serial = 0xcafe; // somebody has a second card
on.slot.put_card();
co_await look(card, "another one:");
co_await look(card, "and again:");

on.slot.card.data_crc_errors = 1; // the wires are bad for a moment
co_await look(card, "a bad contact:");
co_await look(card, "and again:");
```

<!-- output: examples/sdhci_faults.out -->
```text
at first:            read from card 12345678
pulled out:          not connected
put back:            read from card 12345678
another one:         timed out
and again:           not found: it is another card, or none
a bad contact:       I/O failure
and again:           read from card 0000cafe
```

- **The first request after a card was pulled fails.** The next one looks whether the same
  card is back, by its maker and serial number, and goes on.
- **With another card in the slot everything fails until you call `init`.** Otherwise a
  program could write one card's directory onto another. After `init`, a file system has
  to be mounted anew.
- **A card that a PC wrote meanwhile looks like the same card.** A program that kept a
  file system open would then damage it. `add_line` mounts anew for each line, so it is
  safe.
- **A bad contact costs one request.** Try it again, and after some failures in a row tell
  somebody. The same goes for a card that is worn out.
- A write that was under way when the card went may be there, half there or not.
- On a slot that cannot tell whether a card is in, as a Pi's, the text after a pulled card
  is `timed out`.
- A card with its switch on "lock" is not noticed: the switch is only a notch that the
  slot can feel, and this driver does not ask it.

`host.stats()` counts what went wrong on the wires, and `card.stats()` what the card said.

## More than reading and writing

- **Twice as fast.** `vtr::sd::high_speed_card`, from `<vtr/sd/high_speed.hpp>`, in the
  place of `vtr::sd::card` raises the clock to 50 MHz when the card and the controller
  can, and goes back when that fails. On real hardware nobody has tried it.
- **The processor carries each word** between the controller and memory. With
  `vtr::sdhci::host<vtr::sdhci::adma2<registers, dma>>` the controller fetches the data
  itself, where it can. The Pi's cannot.
  [`sd_pci_demo.cpp`](../../platforms/aarch64-kernel/demo/sd_pci_demo.cpp) shows it.
- **A Wi-Fi chip in the place of a card:** `host<sdio_slot<registers>>` is for
  [`sdio`](../../libraries/storage/sdio/README.md).

`host.shutdown()`, and the destructor, end what is under way and switch the clock off. Who
waits then gets a failure, `closed`, and may call `host.init` again at once.

## Testing your program

`slot_model` has the two models. `slot.card.block(n)` is a block's 512 bytes, for you to
prepare and to look at afterwards. `slot_model({.blocks = 4096, .serial = 7})` is another
card. `slot.card.data_crc_errors = 3` makes the next three blocks arrive broken,
`data_stalls` lets them never come, and `never_powered_up = true` is a card that does not
get ready. `slot.chip.violations` and `slot.card.violations` list each rule that a driver
broke, and stay empty unless you change one.

With QEMU, `-M raspi3b -drive if=sd,format=raw,file=card.img` has the card in the Pi's
slot. The size of `card.img` must be a power of two.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

It reads and writes cards on two of QEMU's machines, and passes the same tests as our
other disks. A real Pi with a real card comes first of all that is missing.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `case unsupported: // a slot that cannot tell whether a card is in it says this too`
  breaks 2: an empty slot and a thing that is no SD card are one error, and none of them
  has a text. Wanted: `not_connected` for a slot where nobody answers, and
  `describe(met.error())`.
- `if (!pi::route(pins, pi::pin_groups::card_sdhci))` breaks 1: a Pi's slot is an address,
  a clock, six wires and a flag that every program has to know. Wanted:
  `pi::card_slot slot(clock)`.
- `struct no_sleep { // the loop asks the slot again and again` breaks 4: the controller's
  interrupt is the program's to carry to `poll`. Wanted: the interrupt in `init`, as
  `virtio` has it.
- `using card_type = vtr::sd::legacy::card<bench::driver, vtr::exec::executor>;` breaks 4:
  files need another type of card than blocks do. Wanted: `fat::volume` on
  `vtr::sd::card`.
- `(co_await volume.write(log, log.size, std::move(bytes))).first.value();` breaks 1: a
  lease, a commit and a pair, for a line at the end of a file. Wanted:
  `co_await log.append(line)`.
- `#include "../tests/sim_sdhci.hpp" // the model: only a bench needs it` breaks 5: the
  model is in the library's own tests, where a program outside this repository cannot
  include it. Wanted: `#include <vtr/sdhci/testing/sim_sdhci.hpp>`.
