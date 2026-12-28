# designware: the I²C, SPI, sound and DMA blocks that many chips share

A thermometer hangs in a freezer, at the end of a cable. One day it misses a clock pulse in
the middle of an answer. From then on it holds the data wire down and waits, and nothing
else gets through, until somebody turns the power off. This library has a driver that gives
the sensor its missing pulses, and then asks the next question as if nothing had happened.

It drives blocks that chip makers buy from Synopsys instead of drawing their own. Your
chip's manual tells you whether you have one: the registers of the I²C block are called
`IC_CON` and `IC_TAR`, those of the SPI block `CTRLR0` and `SSIENR`.

**Where it works today:**

| Where | |
|---|---|
| a PC, on models of the blocks | yes: all examples below |
| a Raspberry Pi Pico 2 | I²C compiles for one; nobody has run it there. Its SPI is another block: see [`rp2350`](../rp2350/USAGE.md) |
| a Raspberry Pi 5 | no: nothing here starts on that board. [`rp1`](../rp1/USAGE.md) hands out its blocks |
| any other chip | not tried |

If your chip runs Linux, use that: it has drivers for all of these blocks, and they have
run on real chips for years. This library is for a program without an operating system.

## A first program

This runs on your PC. A model plays the block, and what goes wrong with a cable.
`freezer::ask`, shown below it, asks the sensor for the temperature, or says why there is
none.

<!-- example: examples/designware_freezer.cpp -->
```cpp
// The thermometer of designware_freezer.hpp on a PC: a model of the I2C block, and what can
// happen to a sensor at the end of a cable.
#include "designware_freezer.hpp"

#include <array>
#include <cstdio>
#include <vtr/designware/i2c.hpp>
#include <vtr/designware/testing/drive.hpp> // the models: only this file needs them
#include <vtr/designware/testing/i2c_model.hpp>

namespace designware = vtr::designware;
namespace i2c = vtr::i2c;
using designware::testing::i2c_model;

// The bench: what the sensor does with each byte.
struct tmp117 final : i2c::sim::target {
  int steps = -2336; // -18.25 degrees
  bool plugged_in = true;
  int sent = 0;
  bool start(bool) noexcept override { return plugged_in; }
  bool write(std::uint8_t reg) noexcept override {
    sent = 0;
    return reg == 0;
  }
  std::uint8_t read(bool) noexcept override {
    return static_cast<std::uint8_t>(sent++ == 0 ? steps >> 8 : steps);
  }
};

vtr::task<void> show(const char* when, i2c::device auto& sensor, vtr::lease buffer) {
  const auto now = co_await freezer::ask(sensor, std::move(buffer));
  if (now)
    std::printf("%s: %.2f C\n", when, *now);
  else
    std::printf("%s: %s\n", when, now.error());
}

int main() {
  std::array<std::byte, 3> storage; // outlives the bus that writes to it
  i2c_model block;
  tmp117 part;
  block.connect(0x48, part);

  designware::i2c_controller bus(i2c_model::bus(block), block.clock, {.clock_hz = 200'000'000},
                                 i2c_model::lines{&block}); // the two wires, for the driver to free
  if (!bus.start())
    return 1;
  auto sensor = bus.attach({.address = i2c::address::seven(0x48), .max_hz = 400'000});
  if (!sensor)
    return 1;
  const auto log = [&](const char* when) {
    designware::testing::drive(bus, block, show(when, *sensor, vtr::lease::borrow(storage)));
  };

  log("noon");
  block.set_sda_hold(5); // it missed a clock, waits for five more, and holds a wire down
  log("one o'clock");
  std::printf("  times that the driver freed the wires: %d\n",
              static_cast<int>(bus.stats().recoveries));
  part.plugged_in = false;
  log("two o'clock");
  block.set_sda_hold(-1); // water in the plug
  log("three o'clock");
  block.set_sda_hold(0);
  part.plugged_in = true;
  log("four o'clock");
}
```

<!-- output: examples/designware_freezer.out -->
```text
noon: -18.25 C
one o'clock: -18.25 C
  times that the driver freed the wires: 1
two o'clock: nobody answers: is the cable in?
three o'clock: something holds a wire down
four o'clock: -18.25 C
```

At one o'clock the wire was stuck, and the log has a temperature all the same. At three it
stays stuck: the driver gives up after nine pulses, says so, and works again as soon as the
wire is free.

The part that asks is in the header. It goes onto the board as it is:

<!-- example: examples/designware_freezer.hpp -->
```cpp
// The thermometer of a freezer. designware_freezer.cpp runs it on a model of the I2C block,
// designware_freezer_pico2.cpp has the lines for a board.
#pragma once

#include <cstdint>
#include <expected>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/i2c/i2c.hpp>

namespace freezer {
namespace i2c = vtr::i2c;

using reading = std::expected<double, const char*>; // degrees, or why there are none

constexpr const char* reason(i2c::error error) {
  switch (error) {
  case i2c::error::nack_address:
    return "nobody answers: is the cable in?";
  case i2c::error::bus_stuck:
    return "something holds a wire down";
  default:
    return "the bus failed";
  }
}

// Asks a TMP117 for its temperature: register 0, two bytes, in steps of 1/128 of a degree.
// `buffer` is empty, with room for 3 bytes.
vtr::task<reading> ask(i2c::device auto& sensor, vtr::lease buffer) {
  buffer.append(3)[0] = std::byte{0}; // the register, then room for what it holds
  const auto done = co_await sensor.transfer(std::move(buffer), i2c::message::write_read(1, 2));
  if (!done.status)
    co_return std::unexpected(reason(done.status.error()));
  const auto bytes = done.buffer.bytes();
  const auto steps = static_cast<std::int16_t>(std::to_integer<unsigned>(bytes[1]) << 8 |
                                               std::to_integer<unsigned>(bytes[2]));
  if (steps == -32768) // what the register holds until the sensor has measured once
    co_return std::unexpected("it has not measured yet");
  co_return steps / 128.0;
}

} // namespace freezer
```


`drive` lets the model's time go by until the task has ended. Link `vtr::designware` and
`vtr::coro`. The models come with the library, in `vtr/designware/testing/`.

The driver allocates nothing. The tasks do: [`coro`'s guide](../../libraries/core/coro/USAGE.md)
says where their memory comes from, and how to choose another place.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Ask two sensors at once

`vtr::when_all` starts both questions and waits for both answers. The driver sends one after
the other.

<!-- example: examples/designware_two_sensors.cpp#both -->
```cpp
vtr::task<void> show(const char* where, i2c::device auto& sensor, vtr::lease buffer) {
  const auto now = co_await freezer::ask(sensor, std::move(buffer));
  if (now)
    std::printf("  %s: %.2f C\n", where, *now);
  else
    std::printf("  %s: %s\n", where, now.error());
}

// Asks both at once. Each transfer has a buffer of its own until it ends.
vtr::task<void> show_both(i2c::device auto& freezer, i2c::device auto& cellar,
                          std::array<std::byte, 6>& storage) {
  const std::span<std::byte> bytes(storage);
  co_await vtr::when_all(show("freezer", freezer, vtr::lease::borrow(bytes.first(3))),
                         show("cellar", cellar, vtr::lease::borrow(bytes.last(3))));
}
```

<!-- example: examples/designware_two_sensors.cpp#rounds -->
```cpp
auto freezer = bus.attach({.address = i2c::address::seven(0x48), .max_hz = 400'000});
auto cellar = bus.attach({.address = i2c::address::seven(0x49), .max_hz = 400'000});
if (!freezer || !cellar)
  return 1;
for (int minute = 0; minute < 3; ++minute) {
  std::printf("minute %d\n", minute);
  const auto next = block.clock.now() + vtr::time::seconds(60);
  block.set_sda_hold(minute == 1 ? -1 : 0); // in minute 1 something holds the data wire
  designware::testing::drive(bus, block, show_both(*freezer, *cellar, storage));
  cool.steps = 1552;      // it has measured: 12.125 degrees
  block.advance_to(next); // nothing to do until then
}
std::printf("transfers that met a held wire: %d\n", static_cast<int>(bus.stats().recoveries));
```

<!-- output: examples/designware_two_sensors.out -->
```text
minute 0
  freezer: -18.25 C
  cellar: it has not measured yet
minute 1
  freezer: something holds a wire down
  cellar: something holds a wire down
minute 2
  freezer: -18.25 C
  cellar: 12.12 C
transfers that met a held wire: 2
```

- **A held wire stops everybody.** Both fail in minute 1, and nothing tells you which of the
  two sensors holds it.
- **Each transfer needs its own buffer** until it has ended.
- **A controller takes eight transfers at a time,** the running one included. The ninth ends
  at once with `no_buffer_space`.

## Put it on a board

On a Raspberry Pi Pico 2 the model goes, and the chip's clocks, pins and addresses come in.
`ask` stays as it is:

<!-- example: examples/designware_freezer_pico2.cpp#board -->
```cpp
namespace rp = vtr::rp2350;
namespace i2c = vtr::i2c;
using registers = vtr::regs::mmio_bus<>;

constexpr std::uint32_t clock_hz = 150'000'000;

// The time, from a timer that counts the 150 MHz clock.
struct chip_clock {
  rp::timer<registers> timer{registers(rp::base::timer0)};
  vtr::time::instant now() noexcept {
    return {static_cast<std::int64_t>(timer.count() * 20 / 3)}; // in nanoseconds
  }
};

vtr::task<void> keep(vtr::task<freezer::reading> work, std::optional<freezer::reading>& out_now) {
  out_now = co_await std::move(work);
}

// Shows the temperature every minute. Returns false if the chip does not start.
bool watch_freezer(void (*show)(freezer::reading)) {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb), resets,
                                registers(rp::base::rosc)});
  if (!clocks.start(rp::plan_12mhz) || // from the board's 12 MHz crystal
      !rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::i2c1)))
    return false;
  chip_clock clock;
  clock.timer.set_source(rp::timer<registers>::source::clk_sys);

  rp::gpio<registers> pins(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::gpio_i2c_lines wires(pins, 2, 3); // SDA, SCL
  wires.to_i2c();
  vtr::designware::i2c_controller bus(registers(rp::base::i2c1), clock,
                                      {.clock_hz = clock_hz, .fifo_depth = 16}, wires);
  if (!bus.start())
    return false;
  auto sensor = bus.attach({.address = i2c::address::seven(0x48), .max_hz = 400'000});
  if (!sensor)
    return false;

  static std::array<std::byte, 3> storage;
  while (true) {
    const auto next = clock.now() + vtr::time::seconds(60);
    std::optional<freezer::reading> now; // empty until the task has ended
    if (!vtr::start_detached(keep(freezer::ask(*sensor, vtr::lease::borrow(storage)), now)))
      return false; // no memory for the task
    while (!now.has_value())
      bus.poll();
    show(*now);
    while (clock.now() < next) {
    }
  }
}
```

The build compiles this for the chip and does not link it. An image also needs start-up
code, a memory map, and memory for the tasks. When that memory runs out, the call of `ask`
throws `vtr::out_of_space`.

- **`fifo_depth` is for a chip that keeps it secret.** The block has a register that says
  how much it can hold. On the Pico and the Pico 2 that register reads 0, and without the
  number `start()` returns `fault`. The number is in the chip's manual.
- **`clock_hz` is the clock of the block,** not of the bus. With a wrong number the bus runs
  too fast or too slow, and nothing says so.
- **Without the wires the driver cannot free the bus.** Leave the last argument out and a
  held data wire is `arbitration_lost`, every time.
- **Each wire needs a resistor to 3.3 V,** a few thousand ohms. Put them at the chip's end.
  Many sensor boards have their own, but those go away with the cable, and then a missing
  sensor can look like a stuck wire. For a long cable make `max_hz` smaller, 100'000 or less.

**For another chip**, do these before `start()`, because the driver does not: give the block
its clock, take it out of reset, and connect its pins. Then write what `registers`,
`chip_clock` and `wires` are here:

- a [bus](../../libraries/platform/regs/USAGE.md) for the registers;
- a class with `now()`;
- the six functions of `i2c_lines` in `vtr/designware/i2c_bus.hpp`. **`pull_sda(false)` and
  `pull_scl(false)` let go of the wire. They must never drive it high:** with a sensor that
  pulls it low, that is a short circuit.

### When the program has other work

Call `bus.poll()` in your loop, and do the rest between two calls. It never waits for the
bus.

**If your other work takes long, it can cost a transfer.** Each has a time limit: twice the
time that its bytes take, and 27 ms more. On the SPI block it is 2 ms more. `slack` in the
configuration makes it longer. What a late call finds:

- A short transfer that an earlier call had handed to the block is finished.
- One that is longer than what the block can hold has stood still since the last call. After
  the limit it ends as `timeout`.
- A held wire is still held: to free it takes about twenty calls.

To sleep in between, set `.interrupts = true`. Then call `poll()` after each interrupt of
the block, **and at `bus.next_due()` at the latest**: a sensor that stops answering raises
no interrupt. The block keeps its interrupt up until `poll()` has run. If your handler only
sets a flag, it has to turn the interrupt off as well, or it is called again without end.
Turn it on again after `poll()`.

## Read more than the SPI block can hold

A flash chip sends its text as long as its select wire is down. The block has such a wire of
its own, and lets go of it as soon as it runs out of bytes to send.

<!-- example: examples/designware_flash.cpp#read -->
```cpp
// Reads `size` bytes from the chip's start. A flash chip begins anew each time that its select
// goes up, so command, address and answer have to be one transfer.
vtr::task<void> show_text(spi::device auto& chip, std::uint32_t size, vtr::lease buffer) {
  constexpr std::array<std::byte, 4> command{std::byte{0x03}}; // read, from address 0
  std::ranges::copy(command, buffer.append(4 + size).begin());
  const auto done = co_await chip.transfer(std::move(buffer), spi::message::write_read(4, size));
  if (!done.status) {
    std::puts(done.status.error() == spi::error::unsupported ? "  too long for this select"
                                                             : "  the bus failed");
    co_return;
  }
  const auto text = done.buffer.bytes().subspan(4);
  std::printf("  %.*s\n", static_cast<int>(text.size()),
              reinterpret_cast<const char*>(text.data()));
}
```

<!-- example: examples/designware_flash.cpp#selects -->
```cpp
std::puts("the block's own select:");
block.connect_native(0, part);
designware::ssi_controller own(ssi_model::bus(block), block.clock,
                               {.clock_hz = 200'000'000, .native_selects = 1});
if (!own.start())
  return 1;
read(own, 28);
read(own, 107);

std::puts("a pin:");
block.connect_gpio(0, part);
designware::ssi_controller bus(ssi_model::bus(block), block.clock, {.clock_hz = 200'000'000},
                               pin_select{&block});
if (!bus.start())
  return 1;
read(bus, 107);
```

<!-- output: examples/designware_flash.out -->
```text
the block's own select:
  The freezer is in the cellar
  too long for this select
a pin:
  The freezer is in the cellar. The key to the cellar is in the kitchen, behind the clock that does not work.
```

`read` attaches the chip and runs `show_text`; the model has room for 32 bytes. On the
block's own wire a transfer that does not fit is refused before anything is sent. Otherwise
the wire could go up in the middle, and the flash chip would take the rest for a new
command.

With a pin as select there is no such limit. The driver moves it through a class of yours:

<!-- example: examples/designware_flash.cpp#pin -->
```cpp
// A chip select that the program moves. On a board, drive() writes to a pin.
struct pin_select {
  ssi_model* block;
  std::uint32_t count() const noexcept { return 1; }
  void drive(std::uint32_t select, bool high) noexcept { block->drive_cs(select, high); }
};
```

- **With a pin as select, connect nothing to the block's select 0.** The block moves that
  wire too, in every such transfer, and a chip there would answer at the same time as yours.
- **Attach every chip before the first transfer.** `attach` puts the pin at its resting
  level. Until then its chip may listen to what is meant for another.
- **The block's own selects come first in the count.** With `.native_selects = 2`, the
  first pin is `.chip_select = 2`.
- **`start()` finds out how much the block holds.** After it, `bus.tx_depth()` says so.
- The header is `vtr/designware/ssi.hpp`.

## When it goes wrong

Everything comes back in the transfer's `status`, as an `i2c::error` or an `spi::error`:

| What happens | What you see |
|---|---|
| nobody has this address, or the cable is out | `nack_address` |
| the sensor refuses a byte | `nack_data`; `transferred` says how many it took |
| the data wire is held down when a transfer begins | nothing, when at most nine pulses free it; else `bus_stuck` |
| the data wire is lost in the middle of a transfer | `arbitration_lost`, even when the pulses freed it: ask again |
| the clock wire is held for more than 25 ms | `clock_stretch_timeout`, then `bus_stuck` until it is free; without the wires, `timeout` |
| the block does not move | `timeout` |
| the I²C block is another one, or keeps its size secret | `start()` returns `fault` |
| the SPI block is another one | `fault` if you are lucky: `start()` has to write there to find out |
| you call `start()` during a transfer | `in_use`, and the transfer goes on |
| an SPI transfer is too long for the block's own select | `unsupported`, before anything is sent |
| no chip on the SPI bus | no error: SPI cannot tell. Often the bytes are all 0xff or all 0 |

After an error you can ask again, with two exceptions:

- After a failed `start()` everything is `fault`, until another `start()` succeeds.
- When `timeout` comes every time, the block itself hangs. Reset it the way your chip does
  that, and call `start()`.

`bus.stats().recoveries` counts the transfers that met a held wire, so one fault can count
several times. When the number grows, look at the cable.

What a real block reports when the data wire is held, only our model has shown so far.

A transfer that has begun cannot be canceled. It ends by itself as long as you call
`poll()`: at its time limit, or up to 25 ms later if the I²C block is slow to stop.

## What else is in it

These have no examples here. The comment at the top of each header says how to use it:

| For | Header | |
|---|---|---|
| [sound](../../libraries/platform/i2s/USAGE.md) | `vtr/designware/i2s.hpp` | the clock for the samples has to come from elsewhere on the chip |
| copying memory while the program works | `vtr/designware/axi_dma_queue.hpp` | `co_await queue.copy(from, to)`, over an `axi_dmac` |
| long SPI transfers without the processor | `vtr/designware/ssi_dma.hpp` | also on the block's own select |

Synopsys does not publish the registers of the sound and DMA blocks. What the drivers know
about them comes from reading what Linux does, and only our own models have confirmed it.

## Testing your program

Write the part that asks and decides against `i2c::device auto&`, as `ask` does. If you only
want to know whether that part is right, the simulated bus of
[`i2c`'s guide](../../libraries/platform/i2c/USAGE.md) needs less. Take the models here to
see what this driver does with the block:

- **`i2c_model`**: `connect(address, sensor)` puts a sensor on the bus. `set_sda_hold(n)`
  has something hold the data wire for `n` pulses, or for good with -1.
  `set_scl_stuck(true)` does it with the clock. `stall_next = true` stops the block.
  `advance_to(t)` lets time pass between two tasks.
- **`ssi_model`**: `connect_native(0, chip)` and `connect_gpio(0, chip)`, for the two kinds
  of select.
- **`testing::drive(bus, block, task)`** runs a `vtr::task<void>` to its end and returns
  true, or false if it cannot end.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `{.clock_hz = clock_hz, .fifo_depth = 16}, wires);` breaks 1: two numbers that a program
  copies from the chip's manual. Wanted: `rp2350` hands out the block with them, as
  `rp1::i2c_block` does with its clock.
- `while (!now.has_value())` breaks 3: each program writes this loop, and the sleep and the
  time limit too if it wants them. Wanted: one task that serves a bus beside the others.
- `std::puts(done.status.error() == spi::error::unsupported ? "  too long for this select"`
  breaks 2: the same word is for a mode that the block cannot do, and it does not say how
  long is too long. Wanted: an error of its own.
- "no public register list" breaks 4: nothing has shown yet that the real sound and DMA
  blocks do what the models do. Wanted: a run on a board.
