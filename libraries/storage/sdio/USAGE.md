# sdio: talk to a chip that sits where a memory card would

The Wi-Fi chip of a Raspberry Pi is wired like an SD card, and so are many radios. Such a
chip has registers, a place where its frames come out, and an interrupt. To get at them
you first go through the card's protocol: find it, read its description, switch on one of
its functions. When an answer is lost you must find out whether the chip did what you
said. This library does that, so that you can write the driver for the chip itself.

**It is no Wi-Fi driver, and there is none here.** If you want a network on a Raspberry
Pi, use Linux, which has one. For a memory card see [sd](../sd/USAGE.md). And nobody has
tried this library on a real card yet: it has run on a simulated one, and on the recorded
answers of a real one. If the maker of your controller gives you a driver for SDIO, and
you want to ship soon, take that. This one is for a system without one, or for trying your
chip's driver against lost answers with no chip at all.

## A first program

Which card is on the wires, and what functions does it have? Then the same with an empty
socket:

<!-- example: examples/sdio_first.cpp -->
```cpp
// Shows what SDIO card is on the lines, and then what an empty socket says. The card is a
// simulated one.
#include "io_card_facts.hpp"

#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sdio/testing/sim_io_card.hpp>
#include <vtr/sim/world.hpp>

namespace sdio = vtr::sdio;

int main() {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  sdio::testing::sim_io_card card;
  sdio::testing::sim_io_host socket(card); // the controller: on a board, hal/sdhci

  sdio::bus bus(loop, socket);
  vtr::exec::run(loop, io_card_facts::show(bus, std::printf), world, socket);

  card.removed = true;
  vtr::exec::run(loop, io_card_facts::show(bus, std::printf), world, socket);
}
```

The question is in `io_card_facts.hpp`, beside it, and is the same for a real card:

<!-- example: examples/io_card_facts.hpp -->
```cpp
// Asks an SDIO card what it is: its maker, its line, and each of its functions.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/sdio/bus.hpp>

namespace io_card_facts {

// `print` takes what printf takes.
template <class Host, class Print>
vtr::task<void> show(vtr::sdio::bus<Host>& bus, Print print) {
  try {
    (void)co_await bus.start(); // could only say "canceled", and nobody can cancel here
    const vtr::sdio::card_info& card = bus.info();
    print("card %04x:%04x, %u lines at %u kHz\n", card.manufacturer, card.product, card.bus_width,
          static_cast<unsigned>(card.clock_hz / 1000));
    for (std::uint8_t number = 1; number <= vtr::sdio::max_function; ++number)
      if (const vtr::sdio::function_info& function = card.functions[number]; function.present)
        print("function %u: kind %u, blocks of up to %u bytes\n", number, function.interface,
              function.max_block_size);
    if (card.memory)
      print("and a memory card, which this library leaves alone\n");
  } catch (const vtr::failure& e) {
    print("no use of a card here: %s\n", e.what());
  }
}

} // namespace io_card_facts
```

Together they print:

<!-- output: examples/sdio_first.out -->
```text
card 02d0:a9a6, 4 lines at 25000 kHz
function 1: kind 0, blocks of up to 64 bytes
function 2: kind 7, blocks of up to 512 bytes
no use of a card here: timed out
```

A card has up to seven functions. In a radio chip, one often is for its registers and
another for its frames: its data sheet says which. The kind is a number too: 7 is WLAN,
and 0 says nothing.

`socket` is the controller, `loop` runs the tasks, and both must outlive the bus. Link
`vtr::sdio`, and `vtr::simulation` for the simulated time.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Read frames when the chip has some

This is the heart of a driver. The chip of the example puts two bytes with the length
before each frame, as many do, and 0 when it has no more:

<!-- example: examples/sdio_frames.cpp#read -->
```cpp
// Reads the frames that the chip has now. `stop` ends it between two frames, never within one.
template <class Take>
vtr::task<void> read_frames(bus_type::function_type& radio, std::span<std::byte> memory, Take& take,
                            vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    std::array<std::byte, 2> head;
    (void)co_await radio.read(frames_at, sdio::addressing::fixed, 2, vtr::lease::borrow(head));
    const auto length =
        std::to_integer<std::uint32_t>(head[0]) | std::to_integer<std::uint32_t>(head[1]) << 8;
    if (length == 0)
      co_return;
    if (length > memory.size()) // the chip and we are out of step
      throw std::runtime_error("a frame that cannot be");
    const auto frame =
        co_await radio.read(frames_at, sdio::addressing::fixed, length, vtr::lease::borrow(memory));
    take(frame.buffer.bytes());
  }
}
```

`addressing::fixed` reads one address again and again, which is how a queue is read. For
memory it is `addressing::counting`. `borrow` lends the library your memory until the read
is done.

**The check of the length protects your memory, and not more.** After a fault the chip and
the program may be out of step, in the middle of an old frame. Two bytes of it can make a
length that looks right, and then `take` gets a frame that never was. So look at the frame
itself: most chips put a checksum or a number in it.

The interrupt says when to look:

<!-- example: examples/sdio_frames.cpp#receive -->
```cpp
// Starts the card and receives until something fails, which it throws, or `stop`.
template <class Take>
vtr::task<void> receive_once(vtr::exec::executor& loop, bus_type& bus, Take& take,
                             vtr::io::cancel_token stop) {
  if (!co_await bus.start(stop))
    co_return; // stopped
  auto radio = bus.function(radio_number);
  if (!co_await radio.enable({.block_size = 512}, stop))
    co_return;
  std::puts("the radio is on");
  std::vector<std::byte> memory(2048);
  while (!stop.requested()) {
    // At most a second: a card that is gone raises no interrupt, but a read finds it out.
    vtr::io::linked_cancel_source wait(stop);
    const vtr::exec::executor::deadline until(loop, wait.source(),
                                              loop.now() + vtr::time::seconds(1));
    const auto pending = co_await bus.wait_interrupt(1u << radio_number, wait.token());
    if (pending) // end it first: a frame that comes from here on raises it again
      (void)co_await radio.write_byte(interrupt_at, 1);
    co_await read_frames(radio, memory, take, stop);
  }
}

// The same until `stop`: after a failure it starts the card anew. A chip that keeps half a frame
// through that needs a command of its own in receive_once() to drop it.
template <class Take>
vtr::task<void> receive(vtr::exec::executor& loop, bus_type& bus, Take take,
                        vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    try {
      co_await receive_once(loop, bus, take, stop);
    } catch (const vtr::invalid_argument& e) { // another kind of card: a new start changes nothing
      std::printf("not our radio: %s\n", e.what());
      co_return;
    } catch (const std::exception& e) {
      std::printf("the radio is off: %s\n", e.what());
    }
    (void)co_await loop.sleep_until(loop.now() + vtr::time::seconds(1), stop);
  }
}
```

It ran through a lost answer, and through a card that was pulled out and put back:

<!-- output: examples/sdio_frames.out -->
```text
the radio is on
a frame of 60 bytes
a frame of 1514 bytes
sent; the chip got 82 bytes
-- an answer is lost on the way
the radio is off: timed out
the radio is on
a frame of 100 bytes
-- the card is pulled out, and put back
the radio is off: not connected
the radio is off: timed out
the radio is off: timed out
the radio is off: timed out
the radio is on
a frame of 200 bytes
2 answers did not come, 1 cards were lost
```

- **End the interrupt first, then read.** It stays on until you end it in the chip. A
  frame that comes while you read switches it on again, and nothing is missed. If you
  never end it, the loop never pauses, and takes the bus and the processor.
- **Look once a second all the same.** A chip that is gone sends no interrupt.
- **After a failure, start again.** `bus.start` resets the card. A pause comes first, so
  that a dead card does not keep the program busy. Some failures no start can heal, such
  as another kind of card: `receive` gives up there.
- **A start switches off every function,** also those of your other tasks. They get
  `closed` until the function is enabled again, and they need a new `bus.function(...)`.
- **Several tasks may use the bus.** They take turns, one operation each, so what belongs
  together needs a lock of yours.

A driver writes, too. `radio.write_byte(address, value)` is for a register. For more bytes
there is `write`. It writes the filled part of the memory, and `commit` says how much that
is. Without it, there is nothing to write, and you get `invalid argument`:

<!-- example: examples/sdio_frames.cpp#send -->
```cpp
// Sends a frame, with its length before it as the chip does.
vtr::task<void> send_frame(bus_type::function_type& radio, std::span<const std::byte> frame) {
  std::vector<std::byte> memory{static_cast<std::byte>(frame.size() & 0xff),
                                static_cast<std::byte>(frame.size() >> 8)};
  memory.insert(memory.end(), frame.begin(), frame.end());
  vtr::lease bytes = vtr::lease::borrow(memory);
  bytes.commit(static_cast<std::uint32_t>(memory.size())); // so many are filled
  (void)co_await radio.write(frames_at, sdio::addressing::fixed, std::move(bytes));
}
```

## Put it on a board

An SDIO card in the slot of a Raspberry Pi 3 that started from somewhere else, over
[sdhci](../../../hal/sdhci/README.md):

<!-- example: examples/sdio_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// The loop asks again and again in place of sleeping.
struct never_idle {
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

// `clock_hz` is the rate of the controller's own clock, which the firmware knows.
bool show_io_card_on_pi(std::uint32_t clock_hz, int (*print)(const char*, ...)) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::card_sdhci))
    return false;
  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  // bcm2835_emmc: the Pi's controller; sdio_slot: with the card's interrupt
  vtr::sdhci::host<vtr::sdhci::sdio_slot<vtr::sdhci::bcm2835_emmc<registers>>> slot;
  if (!slot.init(vtr::sdhci::bcm2835_emmc(registers(0x3f30'0000)), vtr::time::clock_ref(clock),
                 {.base_clock_hz = clock_hz, .card_detect_broken = true}))
    return false;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::sdio::bus bus(loop, slot);
  never_idle idle;
  vtr::exec::run(loop, io_card_facts::show(bus, print), idle, slot);
  return true;
}
```

`sdio_slot` makes the controller one that also knows the card's interrupt. Without it the
bus does not compile. `clock_hz` is the rate of the clock that the Pi calls EMMC, and
comes from the firmware ([`firmware::clock_rate`](../../../hal/bcm2835/README.md)). With
too low a number the card runs too fast. `slot` is the last argument of `run`, so that the
loop asks it: a controller that nobody asks never ends a command, not even with
`timed out`.

The Pi's own Wi-Fi chip is on other pins, and needs its power and a slow clock switched on
first. Nothing here does that yet.

### Where it works today

| | |
|---|---|
| The simulated card | yes |
| The controller of the Raspberry Pi 3 | on a model of its registers; the program above is compiled, and has not run |
| QEMU | not tried: it has no SDIO card |
| A real card | not tried; the start was tested with the recorded answers of one |
| The other controller of the Pi (SDHOST) | no: only `sdhci` has the interrupt |

## When it goes wrong

Every failure of the bus is thrown, as a `vtr::failure` with a text:

- **`timed out`**: no answer, or a function that did not get ready. From `start` also an
  empty socket, and a plain memory card, which does not answer SDIO's question.
- **`not connected`**: the card is gone, or did not answer three times in a row. Every
  operation says so until the next `start`.
- **`I/O failure`**: an answer or data came damaged, or the card refused.
- **`unsupported`**: a card without functions, or with a description that makes no sense.
- **`closed`**: the function is not enabled or belongs to an earlier `start`, or the last
  `start` failed.
- **`invalid argument`**: no bytes, too little room, a function that the card does not
  have, or a `block_size` larger than the function's. Leave that out, and it is the
  largest one.

**After `timed out`, `not connected` and `I/O failure` you do not know what happened.**
The chip may have done it, and only the answer was lost. The library repeats a command
only when the card says that it came damaged, or when twice is the same as once. A write
is never that. A frame may be half read, and the queue then begins in the middle of it.
The new start in `receive` helps if your chip empties its queue then. Many have a command
for that: send it in `receive_once`, before the loop.

A card may also report a failed write only with the next command. Then the next operation
throws, for the one before it. To be sure of an important write, read something after it.

`bus.stats()` shows a bad wire, often before your program suffers from it. Log
`unanswered`, `damaged_answers`, `data_errors` and `repeats`: they also count what was put
right without a word.

**A `stop` token ends the waiting, and may cut a transfer in two.** `start`, `enable` and
the others for one register then return an empty result: that is what
`if (!co_await bus.start(stop))` asks for. `read` and `write` say `canceled` in `.status`,
and what was moved until then stays moved. So `read_frames` does not pass the token on,
and looks at it between two frames. An operation that is already on its way may still
succeed.

## What it costs

The memory of the coroutine frames for each operation, and the commands that it sends,
when no answer is lost. With GCC, without optimization, and with Clang, optimized:

<!-- output: examples/sdio_cost.gcc.out -->
```text
                       bytes of  commands
                       frames
nothing                   128         0
start                    1840       110
enable a function        1456         5
read a register           768         1
read 1536 bytes          1200         1
wait for the interrupt   1056         2
the bus: 536 bytes
```

<!-- output: examples/sdio_cost.clang.out -->
```text
                       bytes of  commands
                       frames
nothing                   128         0
start                    8272       110
enable a function        3664         5
read a register           976         1
read 1536 bytes          1104         1
wait for the interrupt    976         2
the bus: 536 bytes
```

The first line is what any task costs in this loop. The memory is free again after each
operation, and nothing else is allocated. A frame of 1536 bytes is one command where the
card takes blocks, and on four lines at 25 MHz it takes about 123 µs.

## Testing your program

`sim_io_card` is the card. Its functions have memory, a queue and an interrupt, and your
test plays the chip:

- `card.functions[2].fifo_out` is what comes out of the queue, at `testing::fifo_address`,
  and `.fifo_in` what went in;
- `card.functions[2].cause = true` is the interrupt, and a write to
  `testing::cause_address` ends it;
- `card.on_wire(wire::answer_dropped, cmd::io_rw_extended)` loses an answer after the card
  has acted, and `wire::command_dropped` the command before it;
- `card.damage_block = 0` damages the first block of the next transfer;
- `card.removed = true` pulls it out, and `card.power_cycle()` switches it off and on. The
  queue and the interrupt stay as they were: empty them for a new card.

Try a lost answer at each command that your driver sends, and a damaged block in each
frame. The second one is worse: the bytes are gone from the queue, and the next length
comes out of the middle of a frame. After the run, `card.violations` and
`socket.violations` have what was against the rules, and should be empty.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is a base for somebody who writes a driver, and careful where answers are lost. Until a
real card has been on it, take it for a well tested draft.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `(void)co_await bus.start(); // could only say "canceled", and nobody can cancel here`
  breaks 1: a result that cannot be anything has to be dropped by hand. Wanted:
  `co_await bus.start();`.
- `const vtr::exec::executor::deadline until(loop, wait.source(),` breaks 4: to wait for
  at most a second takes three lines. Wanted:
  `co_await bus.wait_interrupt(mask, 1s, stop)`.
- `(void)co_await radio.read(frames_at, sdio::addressing::fixed, 2, vtr::lease::borrow(head));`
  breaks 1: two bytes need an array and a lease. Wanted: `co_await
  radio.read<std::uint16_t>(frames_at)`.
- `vtr::task<void> receive(vtr::exec::executor& loop, bus_type& bus, Take take,` breaks 4:
  a loop that starts the card again after each failure is the same in every driver.
  Wanted: `sdio::keep_running(bus, receive_once)`.
- `struct never_idle {` breaks 4: each board without an interrupt writes this. Wanted: one
  in the library.
- "It is not a driver of any function" breaks 4: a reader who wants a network gets none.
  Wanted: a driver for the Raspberry Pi's Wi-Fi chip.
- "high speed (50 MHz)" breaks 4: a fast radio is held to half of its speed or less.
  Wanted: the faster modes.
