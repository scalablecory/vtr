# rp2350: the chip of a Raspberry Pi Pico 2

A strip of coloured lights hangs on one wire. It wants a pulse every 1.2 millionths of a
second, and whether the pulse is short or long says which color. A processor that also
does something else hardly keeps that beat. This chip has small helpers for it, called
PIO: each runs a program of a few steps, to the clock, while your program does other
things. This library lets you write such programs in C++, and has drivers for the chip's
other parts.

**Where it works today:**

| Where | |
|---|---|
| a PC, on models of the chip | yes: all examples below |
| a Raspberry Pi Pico 2 or Pico 2 W | not tried. The drivers compile for it, but [the start is missing](#put-it-on-a-board) |
| QEMU | no, it does not have this chip |
| a first Pico (RP2040) | no, that is another chip |

The models are ours, written from the chip's data sheet. Where we read it wrong, the
driver and its model are wrong together, and only a real chip will tell.

If your lights must work this evening, take the
[Pico SDK](https://github.com/raspberrypi/pico-sdk): it comes from the chip's makers, and
`ws2812` among their examples is this very strip. What you get here instead is that a PC
can run the steps of your program and measure the wire.

## A first program

Eight lights show how full a rainwater tank is. This runs on a PC:

<!-- example: examples/rp2350_tank.cpp -->
```cpp
// The tank of rp2350_tank.hpp on a PC: a model of the chip's PIO runs the program step by
// step, and `seen` reads the wire as the lights would.
#include "rp2350_tank.hpp"

#include <cstddef>
#include <cstdio>
#include <vector>
#include <vtr/rp2350/testing/pio_model.hpp> // the model: only this file needs it

constexpr std::uint8_t pin = 2;

// Every light the wire told a color, as one letter: Blue, Red or - for dark.
void seen(const vtr::rp2350::testing::pio_model& chip) {
  const std::vector<std::uint64_t> up = chip.rises(pin), down = chip.falls(pin);
  std::uint32_t bits = 0;
  for (std::size_t i = 0; i < down.size(); ++i) {
    const bool one = down[i] - up[i] > 90; // cycles of the 150 MHz clock: longer than 0.6 us
    bits = bits << 1 | (one ? 1u : 0u);
    if (i % 24 == 23) {
      const bool red = (bits >> 8 & 0xff) != 0, blue = (bits & 0xff) != 0;
      std::putchar(red ? 'R' : blue ? 'B' : '-');
    }
  }
  std::putchar('\n');
}

int main() {
  for (const int percent : {80, 45, 6}) {
    vtr::rp2350::testing::pio_model chip;
    tank::pio::block block(chip.s.bus());
    tank::strip lights(block);
    if (!lights.start(pin))
      return 1;
    for (int i = 0; i < tank::lights; ++i)
      while (!lights.send(tank::light_for(percent, i)))
        chip.run(150); // the queue is full: let a microsecond go by
    chip.run(150 * 200);
    std::printf("%2d%%: ", percent);
    seen(chip);
  }
}
```

<!-- output: examples/rp2350_tank.out -->
```text
80%: BBBBBBB-
45%: BBBB----
 6%: R-------
```

`B` is a blue light, `R` a red one, `-` a dark one. The letters come from the length of
each pulse on the modeled wire, not from what the program meant to send.

This is `rp2350_tank.hpp`, the part that a board uses too:

<!-- example: examples/rp2350_tank.hpp -->
```cpp
// Eight coloured lights on one wire show how full a rainwater tank is. rp2350_tank.cpp runs
// this on a model of the chip, rp2350_tank_pico2.cpp has the lines for a Raspberry Pi Pico 2.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/pio_asm.hpp>
#include <vtr/rp2350/pio_programs.hpp>

namespace tank {
namespace pio = vtr::rp2350::pio;

// The lights (WS2812B) want 24 bits each. A bit is a pulse: 0.4 us high for a 0, 0.8 us for
// a 1. One step here takes 0.1 us, and `delay` adds steps: 2 + 4 + 4 + 2 for each bit.
inline constexpr pio::program one_wire = [] {
  pio::assembler a;
  a.out(pio::out_dst::x, 1, {.delay = 1});                  // the next bit; without one, wait
  a.set(pio::set_dst::pins, 1, {.delay = 3});               // high
  a.mov(pio::mov_dst::pins, pio::mov_src::x, {.delay = 3}); // the bit: high or low
  a.set(pio::set_dst::pins, 0, {.delay = 1});               // low, and again from the start
  return a.finish();
}();
static_assert(one_wire.ok());

struct color {
  std::uint8_t red, green, blue;
};

// The lights on `pin`, driven by the first of the block's four state machines.
template <class Bus>
class strip {
public:
  explicit strip(pio::block<Bus>& block) : block_(block) {}

  std::expected<void, pio::pio_error> start(std::uint8_t pin) {
    const auto at = block_.load(one_wire, 0);
    if (!at)
      return std::unexpected(at.error());
    const auto set = block_.configure(0,
                                      {.clkdiv_int = 15, // 150 MHz / 15: a step is 0.1 us
                                       .autopull = true, // the next word after 24 bits
                                       .out_shift_right = false,
                                       .pull_threshold = 24,
                                       .out_base = pin,
                                       .out_count = 1,
                                       .set_base = pin,
                                       .set_count = 1},
                                      one_wire, *at);
    if (!set)
      return set;
    block_.exec(0, pio::ins_set_pins_0);
    block_.exec(0, pio::ins_set_pindirs_1); // the pin is an output
    block_.enable(1u << 0);
    return {};
  }

  // Queues the color of the next light. False: the queue has four already, ask again.
  bool send(color c) {
    return block_.put(0, std::uint32_t{c.green} << 24 | std::uint32_t{c.red} << 16 |
                             std::uint32_t{c.blue} << 8);
  }

private:
  pio::block<Bus>& block_;
};

inline constexpr int lights = 8;

// The color of light 0 to 7. Blue is water; the lowest light is red when that is all there is.
constexpr color light_for(int percent, int light) {
  const int lit = (percent * lights + 99) / 100;
  if (light >= lit)
    return {0, 0, 0};
  return lit == 1 ? color{40, 0, 0} : color{0, 0, 40};
}

} // namespace tank
```

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a board

This replaces the model. The strip's data wire is on GPIO 2 of a Pico 2:

<!-- example: examples/rp2350_tank_pico2.cpp#board -->
```cpp
namespace rp = vtr::rp2350;
using registers = vtr::regs::mmio_bus<>;

// Shows what `percent` says, twenty times a second. Returns false if the chip does not start.
bool show_tank(int (*percent)()) {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb), resets,
                                registers(rp::base::rosc)});
  if (!clocks.start(rp::plan_12mhz)) // the board's 12 MHz crystal; the processor gets 150 MHz
    return false;
  if (!rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::pio0)))
    return false;

  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);

  tank::pio::block<registers> block{registers(rp::base::pio0)};
  tank::strip lights(block);
  if (!lights.start(2))
    return false;
  rp::gpio<registers> pins(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  pins.configure(2, rp::function::pio0); // from here on the wire is the program's

  while (true) {
    const int now = percent();
    for (int i = 0; i < tank::lights; ++i)
      while (!lights.send(tank::light_for(now, i))) {
      }
    const auto next = timer.count() + 7'500'000; // 50 ms; the lights change in this pause
    while (timer.count() < next) {
    }
  }
}
```

**It needs a start-up of yours.** The chip starts a program only if a small block of data
in front of it says what it is, and this library does not have that.
[`rp2350-gpsdo-hat`](../../platforms/rp2350-gpsdo-hat/README.md), firmware for another
board with this chip, has one in `src/startup.cpp` and `link.ld`. That has not run either.

- **Release each part before you use it.** The chip holds all of them in reset at first.
  The drivers do not check it for you.
- **Three numbers belong to 150 MHz.** `plan_12mhz` makes that speed from the crystal of a
  Pico 2, `.clkdiv_int = 15` divides it, and the pause counts it. With another plan the
  pulses have another length.
- **The strip wants 5 V,** and nearly 3.5 V on its data wire for a 1. The chip gives 3.3
  V. Many strips take it. A level shifter is the sure way. The other way round, before you
  connect a device that sends 5 V, look up in the chip's data sheet what its inputs bear.

## Write a signal of your own

You write the steps of the chip's data sheet (its chapter 11), as C++ calls. In `one_wire`
above, `out` takes the next bit from the queue that `put` fills. While the queue is empty
the program waits in this step, and the wire stays low; after 0.28 ms of that the lights
show their new colors.

A servo motor wants another signal: every 20 ms or so a pulse, 1 ms long for one end and 2
ms for the other. It has to go on while your program does something else, so this one
never waits for the queue, and it counts:

<!-- example: examples/rp2350_gate.cpp#program -->
```cpp
namespace pio = vtr::rp2350::pio;

// A step takes 10 us here. The queue has the length of the pulse, in steps, less 2.
constexpr pio::program servo = [] {
  pio::assembler a;
  const auto high = a.make_label(), low = a.make_label();
  a.pull(false, false);                         // the next word; if there is none, x again
  a.mov(pio::mov_dst::x, pio::mov_src::osr);    // x keeps it for the next round
  a.mov(pio::mov_dst::y, pio::mov_src::osr);    // y counts it down
  a.set(pio::set_dst::pins, 1);                 // the pulse begins
  a.bind(high).jmp(pio::jmp_cond::y_dec, high); // here y + 1 times
  a.set(pio::set_dst::pins, 0);
  a.set(pio::set_dst::y, 29);
  a.bind(low).nop({.delay = 31}); // 30 times 64 steps: about 19 ms
  a.jmp(pio::jmp_cond::y_dec, low, {.delay = 31});
  return a.finish(); // and again from the start
}();
static_assert(servo.ok());

constexpr std::uint32_t width(unsigned microseconds) { return microseconds / 10 - 2; }
```

- **Each step takes one tick of the divided clock,** plus its `delay`, which is 31 at
  most. Count the ticks and you know the signal.
- **`x` and `y` are the two variables that can count.** `jmp(y_dec, high)` goes to the
  label `high` unless `y` is 0, and takes 1 from `y`.
- **`static_assert(servo.ok())` checks it before the chip does.** A `delay` of 40, or a
  jump to a label that has no place, does not compile.

Then a helper gets it:

<!-- example: examples/rp2350_gate.cpp#start -->
```cpp
constexpr unsigned helper = 1; // 0 to 3: which of the block's four runs it
constexpr unsigned place = 0;  // 0 to 31: where its first step goes
if (!block.load(servo, place) ||
    !block.configure(helper, {.clkdiv_int = 1500, .set_base = pin, .set_count = 1}, servo, place))
  return 1;
block.exec(helper, pio::ins_set_pins_0);
block.exec(helper, pio::ins_set_pindirs_1);
block.put(helper, width(1000)); // shut: a pulse of 1 ms
block.enable(1u << helper);
```

- **`set_base` is the pin for `set`,** and `out_base` the one for `mov` and `out`. The
  lights need both.
- **`clkdiv_int`** divides the 150 MHz, by up to 65535.
- **`autopull` with `pull_threshold = 24`** fetches the next word by itself after 24 bits,
  and `out_shift_right = false` begins with the highest bit. A program with a `pull` of
  its own needs neither.

A block has four helpers, which share 32 places for steps; the chip has three such blocks.
Two helpers can run one program from the same place. Three things that `load` says:

<!-- example: examples/rp2350_gate.cpp#faults -->
```cpp
if (block.load(servo, place).error() == pio::pio_error::no_room)
  std::puts("these places are taken");
if (block.load(servo, place + servo.length))
  std::puts("behind it there is room");

pio::assembler hasty;
hasty.set(pio::set_dst::pins, 1, {.delay = 40});
const pio::program wrong = hasty.finish();
if (block.load(wrong, 30).error() == pio::pio_error::bad_program &&
    wrong.error == pio::asm_error::delay)
  std::puts("a delay of 40 does not fit into a step");
```

All of it together says this. The width changes from one pulse to the next, and no pulse
is cut:

<!-- output: examples/rp2350_gate.out -->
```text
  0.0 ms: a pulse of 1.00 ms
 20.3 ms: a pulse of 1.00 ms
 40.5 ms: a pulse of 1.00 ms
 60.8 ms: a pulse of 2.00 ms
 82.0 ms: a pulse of 2.00 ms
these places are taken
behind it there is room
a delay of 40 does not fit into a step
```

For a servo or a dimmer alone, PWM does the same with less, and the Pico SDK has it; this
library has no driver for the chip's PWM. The other steps (`in`, `push`, `wait`, `irq`)
are in `vtr/rp2350/pio_asm.hpp`.

## Two tasks at once

A thermometer is read once a second, and a button switches a lamp in between. Each is a
task of its own, and neither has to know of the other:

<!-- example: examples/rp2350_house.hpp#tasks -->
```cpp
namespace house {

// Shows the temperature, or what went wrong, once a second until `stop`. The sensor, a TMP117,
// has it in register 0, in steps of 1/128 of a degree.
vtr::task<void> watch_room(vtr::io::timer_service auto& time, vtr::i2c::chip auto& sensor,
                           void (*show)(vtr::i2c::result<double>), vtr::io::cancel_token stop) {
  for (;;) {
    const auto bytes = co_await vtr::i2c::read_register<2>(sensor, 0x00);
    if (bytes)
      show(vtr::from_be<std::int16_t>(*bytes) / 128.0);
    else
      show(std::unexpected(bytes.error()));
    const auto slept = co_await time.sleep_until(time.now() + vtr::time::seconds(1), stop);
    if (!slept)
      co_return;
  }
}

// Mirrored in libraries/platform/gpio/examples/gpio_lamp.hpp: change both.
vtr::task<vtr::gpio::error> lamp_switch(vtr::io::timer_service auto& time,
                                        vtr::gpio::edge_input auto& pin,
                                        vtr::gpio::digital_output auto& lamp,
                                        vtr::io::cancel_token stop) {
  vtr::gpio::button button(pin, time);
  for (bool on = true;; on = !on) {
    if (const auto press = co_await button.pressed(stop); !press)
      co_return press.error();
    lamp.write(on);
  }
}

// Both at once.
vtr::task<void> live(auto& time, auto& sensor, auto& button, auto& lamp,
                     void (*show)(vtr::i2c::result<double>), vtr::io::cancel_token stop = {}) {
  co_await vtr::when_all(watch_room(time, sensor, show, stop),
                         lamp_switch(time, button, lamp, stop));
}

} // namespace house
```

Nothing in it names the chip. `rp2350_house.cpp` runs it on the models; the button is held
down twice, and later somebody unplugs the thermometer:

<!-- output: examples/rp2350_house.out -->
```text
         21.50 C
 120 ms: the lamp is on
         21.50 C
1220 ms: the lamp is off
         nobody answers at this address: check the wiring and the address pins
```

On a Pico 2 the same tasks get the real pins. The button is between GPIO 4 and ground, the
lamp on GPIO 17, the thermometer's data and clock on GPIO 2 and 3:

<!-- example: examples/rp2350_house_pico2.cpp#board -->
```cpp
namespace rp = vtr::rp2350;
using registers = vtr::regs::mmio_bus<>;

constexpr std::uint32_t clock_hz = 150'000'000;

// Returns false when the board does not start, and otherwise not at all.
bool live_on_pico2(void (*show)(vtr::i2c::result<double>)) {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb), resets,
                                registers(rp::base::rosc)});
  if (!clocks.start(rp::plan_12mhz) || // from the board's 12 MHz crystal
      !rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::i2c1)))
    return false;

  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);
  rp::timer_clock clock(timer, clock_hz);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};

  rp::gpio<registers> gpio(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::gpio_bank pins(gpio); // pins that are taken once, and that a task can wait for
  auto button = pins.take_input<4>(vtr::gpio::pull::up);
  auto lamp = pins.take_output<17>(false);

  rp::i2c_master controller(registers(rp::base::i2c1), resets, rp::block_reset::i2c1,
                            rp::gpio_i2c_lines(gpio, 2, 3), clock, clock_hz, 400'000);
  if (!controller.open())
    return false;
  vtr::fixed_buffer_pool<16, 2> buffers; // of a fixed size; before the bus
  vtr::i2c::immediate bus(controller);   // a call is done when it returns
  auto sensor = vtr::i2c::chip_at(bus, buffers, 0x48, 400'000);
  if (!button || !lamp || !sensor)
    return false;

  vtr::exec::run(time, house::live(time, *sensor, *button, *lamp, show), pins, bus);
  return true;
}
```

Every task needs a little memory while it runs, and there is no `malloc` here. **Your
start-up hands it over,** before anything else runs, with
`vtr::alloc::install_system_pages(memory);` from `vtr/allocators/pages.hpp`. For these two
tasks 32 KB is enough: `alignas(16 * 1024) std::byte memory[32 * 1024];`. We ran them with
that on another Cortex-M33, in QEMU, on simulated pins and a simulated bus. With too
little, the program stops with a panic.

- **Reading the thermometer holds everything up** for 0.12 ms: the driver waits for its
  bus. A button does not notice. A long transfer to a display would.
- **Use `pull::up` for a button.** With the pull-down an input of this chip can stay high
  after the button is released (its erratum E9).
- **The loop does not sleep.** It asks the pins, the bus and the clock again and again, so
  the processor is always awake.

## When it goes wrong

`describe` says each of these errors in words.

| What happens | What you see |
|---|---|
| you send faster than the wire | `send` gives false when four colors wait. Ask again. If the helper does not run, it stays false for ever: a loop like the one above then hangs, and says nothing |
| your program is busy between two lights | nothing, for about 0.11 ms: so long the four colors in the queue last. If the wire is then still for 0.28 ms (0.05 ms with old strips), the strip takes that for the end, and the next color goes to the first light |
| two programs want the same place of a block | `load` gives `pio_error::no_room`. Load the second one behind the first; `unload` makes room |
| the helper runs already | `configure` gives `pio_error::running`. Call `disable` first |
| the program has a mistake, and nothing checked it | `load` gives `pio_error::bad_program`; the `error` of the `pio::program` is an `asm_error`, and says what kind |
| the crystal does not start | `clocks.start` gives `clock_error::xosc_not_stable`, and the chip stays on its own slow clock |
| the pin was not given to the block with `pins.configure` | nothing: the wire stays as it was. The model does not show this one |

## What else is in it

All of it has run on models only.

| Part | Header | |
|---|---|---|
| GPIO pins | `gpio.hpp` | `output`, `input`, `read`, `write`, interrupts. For a button pass `pull::up`: with the pull-down, which is the default, an input of this chip can stick at high (its erratum E9) |
| I²C, SPI | `i2c.hpp`, `spi.hpp` | for drivers of sensors and converters: [`ti`](../ti/USAGE.md) has a thermometer on a Pico 2 |
| serial port | `uart.hpp` | [`arm`](../arm/USAGE.md)'s driver, which fits this chip |
| timer | `timer.hpp` | a 64-bit count, and four alarms |
| DMA | `dma.hpp` | moves data between memory and a part of the chip, without the processor |
| ready PIO programs | `pio_programs.hpp` | `edge_capture` says when a wire went high, to two ticks; `pps_divider` makes a slow, exact pulse |

None of these works with `co_await` by itself. [For tasks](#two-tasks-at-once) there are
`gpio_bank`, `timer_clock` and the two `immediate`s.

There is no driver for the analog inputs, PWM, USB, the second processor or the wireless
chip of a Pico 2 W.

## Testing your program

The library has a model of each block it drives, in `vtr/rp2350/testing/`. For PIO it is
`testing::pio_model`, in `vtr/rp2350/testing/pio_model.hpp`:

- **`run(n)`** lets `n` ticks of the 150 MHz clock go by. Time stands still otherwise, so
  a loop that waits for the chip has to call it.
- **`rises(pin)`, `falls(pin)`** say at which ticks your program changed the wire.
- **`stimulus.push_back({tick, pin, level})`** changes a wire from outside.
- **`unsupported`** counts steps that the model cannot run, such as an `irq` for a
  neighboring block. It should stay 0.

Test the wire, not the words that you put in, as `seen` does. That finds a wrong delay.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `block_.exec(0, pio::ins_set_pindirs_1); // the pin is an output` breaks 1: making a pin
  an output takes a step sent by hand, and the pin is given to the block elsewhere.
  Wanted: `configure` takes the pins it drives, and hands them over.
- `.clkdiv_int = 15, // 150 MHz / 15: a step is 0.1 us` breaks 3: with another clock the
  pulses have another length, and nothing says so. Wanted: the time of a step.
- "every block is tested against a model written" breaks 4: nothing shows yet that the
  chip does what the models do, and a Pico 2 has no start-up here. Wanted: a run on a
  board.
- Held by the release check: `vtr/rp2350/clocks.hpp pll_config`,
  `vtr/rp2350/dma.hpp dma_config`, `vtr/rp2350/gpio.hpp pad_config`,
  `vtr/rp2350/pio.hpp sm_config`, `tests/clocks_test.cpp`, `tests/dma_test.cpp`,
  `tests/i2c_test.cpp`, `tests/pio_test.cpp`, `tests/spi_test.cpp`,
  `tests/target_probe.cpp`, `tests/timer_gpio_test.cpp`, `tests/uart_test.cpp`.
