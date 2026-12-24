# sdhci: the SD card slot of a Raspberry Pi 3, without Linux

A Raspberry Pi starts from an SD card, and most of the card is empty. Your program, which
runs there without an operating system, could keep its settings on it, or write down what
it measures, and you read it at a PC afterwards. Between the program and the card is a
controller in the chip. Many chips have the same one, because the SD Association wrote
down what it does: an SD host controller, SDHCI for short. This library drives it, and
[`sd`](../../libraries/storage/sd/README.md) speaks with the card on top.

Your program then waits for its card with `co_await` and does something else meanwhile.
And the card's bad days are a line each in a test at your PC: it is pulled out, put back,
exchanged, or its wires are bad for a moment.

That is for a program that has the board to itself. Under Linux a file is the better way:
it has both drivers, and has met more bad cards than anybody. Without Linux there is also
[Circle](https://github.com/rsta2/circle), which has met real Pis and their cards for
years, and brings the board and the files with it.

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
    return "the card or the wires to it do not work";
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
  limits: a command that the card does not answer is given up after a second at most, and a
  call that sends several can take a few seconds. The limits hold while the loop polls
  `host`.
- **`init` greets whichever card is there.** The `{}` is where a program puts its way to
  cancel the wait. What `init` cannot do comes back as an error code; only when memory
  runs out does it throw.
- **The controller's driver allocates nothing, and has no coroutines. The card's has:**
  each call takes their frames from the heap and gives them back at its end. `init`'s has
  3,616 bytes with Clang 20; GCC 14 makes several, the largest 376. A read of eight blocks
  holds 1,944 bytes and 1,336.
- `4 wires` and `25 MHz` are what card and controller agreed on. That moves up to 12.5 MB
  in a second, if the card is that fast inside.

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
using slot_type = vtr::sdhci::host<vtr::sdhci::bcm2835_emmc<registers>>;

struct no_sleep { // the loop asks the slot again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> look(slot_type& slot, vtr::exec::executor& loop, bool& good) {
  vtr::sd::card card(slot, loop);
  good = co_await report(card, &vtr::aarch64::print);
}

// `clock_hz` is the clock that drives the controller. The Pi's firmware knows it.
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

The function wants a start-up that has set the processor and its counter up, mapped the
memory from `0x3f00'0000` on as device memory, and has memory for coroutines, exceptions
and a console. This repository's
[`aarch64-kernel`](../../platforms/aarch64-kernel/README.md) is one, and
[calls it](../../platforms/aarch64-kernel/demo/guides_sd_demo.cpp).

- **The slot has two possible controllers,** and `route` gives its wires to this one. The
  chip's other one is `bcm2835::sdhost`, and a `vtr::sd::card` takes that as well. On a Pi
  with Wi-Fi this one is also the only way to the Wi-Fi chip, so the card and the Wi-Fi
  cannot both have it. A start-up that gave it the Wi-Fi's wires has to take them away.
- **`bcm2835_emmc` is the name of the Pi's controller,** up to the Pi 3. It can lose the
  second of two quick writes to one register, and with this name the driver waits between
  them. Without it everything works on QEMU, and perhaps not on your board. Another
  board's slot is `vtr::sdhci::host<registers>`.
- **`card_detect_broken` is true on a Pi:** nothing tells the controller whether a card is
  in. So an empty slot is found only because nobody answers.
- **The clock is a number that you must get right.** With one that is too low, the card
  runs too fast and its answers come out garbled. Ask the firmware:
  `firmware.clock_rate(pi::clock_id::emmc)`, with the `firmware` of
  [`bcm2835`'s guide](../bcm2835/USAGE.md). An answer of 0 is no answer: do not start with
  it.
- **The loop never sleeps here.** The controller has an interrupt. A program that sleeps
  gives the slot to `exec::run` all the same, which starts the requests. When the
  interrupt has come, a task of the program calls the slot's `poll()` and then turns the
  interrupt's line on again, as
  [this one](../../platforms/aarch64-kernel/demo/sd_demo.cpp) does.
- On another board, `init(registers, clock)` without the braces is right when the
  controller says itself that it gives 3.3 volts and how fast its clock is, and has a wire
  that tells whether a card is in. Its registers have to allow accesses of 32 bits. A chip
  whose slot needs power or clocks switched on wants that done before.

More about the board: [`bcm2835`](../bcm2835/USAGE.md) for the pins and the firmware,
[`aarch64`](../aarch64/README.md) for the processor,
[`regs`](../../libraries/platform/regs/README.md) for `mmio_bus`.

## Keep a number without files

A block is 512 bytes, and a card is a row of them. For a number, one is enough. This
counts how often a machine was started:

<!-- example: examples/sdhci_blocks.cpp#count -->
```cpp
using card_type = vtr::sd::card<bench::driver, vtr::exec::executor>;

// What our block holds. The mark tells it from a block that somebody else wrote.
struct starts {
  std::uint32_t mark = 0x54524154, count = 0;
};

// Adds one to the count in block `at`, and returns it. 0: the block is not ours, or the card is
// busy with another request. A card that fails throws vtr::failure.
vtr::task<std::uint32_t> count_start(card_type& card, std::uint64_t at) {
  vtr::static_storage<vtr::sd::block_bytes> block{}; // aligned as the controller wants it
  const auto got = co_await card.read_blocks(at, 1, block.borrow());
  if (!got.status)
    co_return 0;
  starts now;
  std::memcpy(&now, block.bytes, sizeof(now));
  if (now.mark != starts{}.mark)
    co_return 0;

  ++now.count;
  std::memcpy(block.bytes, &now, sizeof(now));
  vtr::lease bytes = block.borrow();
  bytes.commit(bytes.tailroom()); // the whole block is to be written
  const auto put = co_await card.write_blocks(at, std::move(bytes));
  co_return put.status ? now.count : 0;
}
```

A start with a card that holds something else in block 100, and two after somebody has
prepared the card:

<!-- output: examples/sdhci_blocks.out -->
```text
not counted: the block is not ours
start number 1
start number 2
```

- **You choose the block, and nobody stops you.** Block 0 says where the partitions are,
  and the files are behind that. On a card that a PC formatted, the blocks between the two
  are often free, and a Pi's card has nothing in them. Make the mark at your PC, or
  write it once by a button that somebody has to press: a program that finds no mark cannot
  tell a new card from one that holds something.
- **The memory starts at a multiple of 4,** or the request throws `invalid argument`.
  `static_storage` does. A plain array with `alignas(4)` is right only when it is `static`
  or in a type: g++ 14 ignores the word on a variable in a coroutine.
- **A number is in `status` when the request did not run:** another one does
  (`no_buffer_space`), or you canceled it. A card that fails throws.
- One request takes up to 128 blocks. A finished write is on the card. When the power goes
  during a write, the block can hold the old bytes, the new ones or neither, so a number
  that must not be lost goes into two blocks in turn, each with a checksum.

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
// there. When this returns, the line outlives a power cut. One call at a time. `sectors` is aligned
// to 4 bytes and has room for eight blocks. Whatever fails throws: the line may be there or not.
vtr::task<void> add_line(card_type& card, std::string path, std::string line,
                         std::span<std::byte> sectors) {
  vtr::lease block = vtr::lease::borrow(sectors);
  const auto table = (co_await vtr::partition::read_table(card, block)).value();
  part_type part(card, 0, card.geometry().block_count); // some cards have no partitions
  if (table.count != 0)
    part = part_type(card, table.partitions()[0].first, table.partitions()[0].count);

  fat::volume<part_type> volume;
  (co_await volume.mount(part, sectors)).value();
  if (volume.needs_repair()) { // the power went, or the card, before an earlier unmount
    std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(volume.geometry()));
    (co_await fat::repair(volume, bitmap)).value();
  }
  fat::file log = (co_await volume.open(path, {.create = true})).value();
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));
  bytes.commit(bytes.tailroom()); // all of the line is to be written
  (co_await volume.write(log, log.size, std::move(bytes))).first.value();
  (co_await volume.unmount()).value();
  std::printf("%s has %u bytes now\n", path.c_str(), log.size);
}
```

It notes when a door opens:

<!-- example: examples/sdhci_log.cpp#door -->
```cpp
// Each time the door opens.
vtr::task<void> door_opens(card_type& card, std::string when) {
  alignas(4) static std::array<std::byte, 8UL * 512> sectors;
  try {
    if (!card.converted().ready()) // not greeted yet, or exchanged
      (co_await card.converted().init({})).value();
    co_await add_line(card, "/door.txt", when + " open\n", sectors);
  } catch (const std::exception&) {
    std::printf("the line of %s may be missing\n", when.c_str());
  }
}
```

<!-- output: examples/sdhci_log.out -->
```text
/door.txt has 11 bytes now
the line of 12:05 may be missing
/door.txt has 22 bytes now
```

At 12:05 the card was not in the slot. On it is now a file `door.txt` with two lines, for
any PC. `card.converted()` is the `vtr::sd::card` inside, for `init` and `ready`.

- **One call at a time.** Two doors that open together would write over each other's lines:
  let one task write for all.
- **A line that was reported written is safe from a power cut after it.** A cut while a
  later line is written can, on some cards, take earlier blocks with it. For a log that
  matters begin a new file now and then.
- **The volume is put in order first,** with `fat::repair`, when the last one was not
  closed: the power went, or the card. Without that every later line would be refused.
- **`add_line` opens and closes the file system for each line.** That is the simple way to
  have every line safe, and wears the card more than it must. For many lines keep the
  volume open and call `sync`: [`fat`'s guide](../../libraries/storage/fat/USAGE.md) keeps
  a log for years, and says what a power cut can do.
- **On a Pi this is the partition that it starts from.** A file more does no harm. A
  mistake there, and the Pi does not start until you repair the card at a PC. Try it with
  a card that you can spare.
- **Cards of more than 32 GB** come with exFAT, and `mount` refuses them:
  [`exfat`](../../libraries/storage/exfat/README.md) is for those.
- The parts: [`block`](../../libraries/storage/block/README.md) for the slice of a card,
  [`partition`](../../libraries/storage/partition/README.md) for the table in block 0.

## When it goes wrong

Somebody pulls the card, for one. This reads a block after each such event, with `card` a
plain `vtr::sd::card` and `storage` 512 bytes:

<!-- example: examples/sdhci_faults.cpp#again -->
```cpp
// Reads a block. Greets the card first if it has not been, or is another one than before.
vtr::task<void> look(card_type& card, const char* after) {
  std::printf("%-15s ", after);
  try {
    if (!card.ready()) {
      const auto met = co_await card.init({});
      if (!met) {
        std::puts("no card");
        co_return;
      }
    }
    const auto got = co_await card.read_blocks(0, 1, vtr::lease::borrow(storage));
    if (got.status)
      std::printf("read from card %08x\n", vtr::sd::parse_cid(card.info().cid).serial);
    else // another request runs
      std::puts("busy");
  } catch (const vtr::failure& failed) {
    std::printf("%s%s\n", failed.what(), card.ready() ? "" : ": another card, or none");
  }
}
```

This is a bad day for the slot:

<!-- example: examples/sdhci_faults.cpp#day -->
```cpp
card_type card(on.host, on.loop);
co_await look(card, "at first:");

on.slot.pull_card();
co_await look(card, "pulled out:");
on.slot.put_card();
co_await look(card, "put back:");

on.slot.pull_card();
co_await look(card, "pulled out:");
co_await look(card, "still out:");
co_await look(card, "still out:");
on.slot.put_card();
co_await look(card, "put back:");

on.slot.pull_card();
on.slot.card.o_.serial = 0xcafe; // somebody has a second card
on.slot.put_card();
co_await look(card, "another one:");
co_await look(card, "and again:");
co_await look(card, "and again:");

on.slot.card.data_crc_errors = 1; // the wires are bad for a moment
co_await look(card, "a bad contact:");
co_await look(card, "and again:");
```

<!-- output: examples/sdhci_faults.out -->
```text
at first:       read from card 12345678
pulled out:     not connected
put back:       read from card 12345678
pulled out:     not connected
still out:      not found: another card, or none
still out:      no card
put back:       read from card 12345678
another one:    timed out
and again:      not found: another card, or none
and again:      read from card 0000cafe
a bad contact:  I/O failure
and again:      read from card 0000cafe
```

- **The first request after a card was pulled fails.** The next one looks whether the same
  card is back, by the number that its maker gave it, and goes on. If it is not there, the
  card counts as exchanged, also when it comes back later.
- **After an exchange everything fails until you call `init`.** Otherwise a program could
  write one card's directory onto another. After `init`, a file system has to be mounted
  anew. `card.ready()` is false whenever `init` is due.
- **A card that a PC wrote meanwhile looks like the same card.** A program that kept a
  file system open would then damage it. `add_line` mounts anew for each line, so it is
  safe. Cheap cards that all have one number cannot be told apart either.
- **After a restart nothing is known.** `exchanged()` compares with the card that `init`
  met. To know a card again next week, keep its number.
- **A bad contact costs one request.** Try it again, and after some failures in a row tell
  somebody. The same goes for a card that is worn out. A contact that stays bad looks like
  an exchanged card.
- A write that was under way when the card went may be there, half there or not.
- `not connected` comes also from a controller that was not started. On a slot that cannot
  tell whether a card is in, as a Pi's, a pulled card is `timed out`, or `I/O failure` in
  the middle of a transfer.
- A card with its switch on "lock" is written all the same: the switch is only a notch
  that the slot can feel, and this driver does not ask it.

`host.stats()` counts what went wrong on the wires, and `card.stats()` what the card said.

## More than reading and writing

- **Up to twice as fast.** `vtr::sd::high_speed_card`, from `<vtr/sd/high_speed.hpp>`, in
  the place of `vtr::sd::card` raises the clock to 50 MHz at most when the card and the
  controller can; from a Pi's 250 MHz that makes 41.7. After three requests in a row that
  failed it goes back, and those three are lost. On real hardware nobody has tried it. For
  files, `vtr::io::legacy_block_device` goes around it.
- **The processor carries each word** between the controller and memory. With
  `vtr::sdhci::host<vtr::sdhci::adma2<registers, dma>>` the controller fetches the data
  itself, where it can. The Pi's cannot.
  [`sd_pci_demo.cpp`](../../platforms/aarch64-kernel/demo/sd_pci_demo.cpp) shows it.
- **The little lock on the side of a card** is looked at only in a slot that you declare
  as `vtr::sd::obeys_lock<vtr::sdhci::host<registers>>`, from `<vtr/sd/sd.hpp>`, and only
  a slot with a wire for it can tell. A write to a locked card then throws, with the code
  `read_only`.
- **A Wi-Fi chip in the place of a card:** `host<sdio_slot<registers>>` is for
  [`sdio`](../../libraries/storage/sdio/README.md).

`host.shutdown()` ends what is under way and switches the clock off. Who waits then gets a
failure, `closed` (a write that waited for the card may get `timed out` half a second
later), and may call `host.init` again at once. Then call `card.init` before anything
else, and mount files anew. Destroy the host only when nothing runs on the card.

## Testing your program

`slot_model` has the two models. `slot.card.block(n)` is a block's 512 bytes, for you to
prepare and to look at afterwards; a new card is all zeros. `slot_model({.blocks = 4096,
.serial = 7})` is another card, its size a multiple of 1024 blocks. For a new card in the
same slot set `slot.card.o_.serial`, and the blocks, between `pull_card` and `put_card`.

`slot.card.data_crc_errors = 3` makes the next three blocks arrive broken. `data_stalls`
does not let the next blocks come that are read. `never_powered_up = true` is a card that
does not get ready. `slot.chip.violations` and `slot.card.violations` list each rule that
was broken. They stay empty, but for one line of the card's when it is exchanged between
two requests, before the driver knows.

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
