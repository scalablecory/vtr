# rp2350: the chip of a Raspberry Pi Pico 2

A strip of coloured lights hangs on one wire. It wants a pulse every 1.2 millionths of a
second, and whether the pulse is short or long says which color. A processor that also
does something else hardly keeps that beat. This chip has small helpers for it, called PIO: each
runs a program of a few steps, to the clock, while your program does other things. This
library lets you write such programs in C++, and has drivers for the chip's other parts.

**Has it run on a real Pico 2? No, not yet.** QEMU does not have this chip either. All of
it is tested on models written from the chip's data sheet, and compiled for the chip. If
your lights must work this evening, take the [Pico
SDK](https://github.com/raspberrypi/pico-sdk): it comes from the chip's makers, and
`ws2812` among their examples is this very strip. What you get here instead is that a PC
can run the steps of your program and measure the wire.

## A first program

Eight lights show how full a rainwater tank is. This runs on a PC:

<!-- example: examples/rp2350_tank.cpp -->
```cpp
// The tank of rp2350_tank.hpp on a PC: a model of the chip's PIO runs the program step by
// step, and `seen` reads the wire as the lights would.
#include "rp2350_tank.hpp"

#include "../tests/pio_model.hpp" // the model: only this file needs it
#include <cstddef>
#include <cstdio>
#include <vector>

constexpr std::uint8_t pin = 2;

// Every light the wire told a color, as one letter: Blue, Red or - for dark.
void seen(const vtr::rp2350::model::pio_model& chip) {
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
    vtr::rp2350::model::pio_model chip;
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
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb),
                                resets});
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
- **The two places with 150 MHz go together.** `plan_12mhz` makes that speed from the
  crystal of a Pico 2, and `.clkdiv_int = 15` divides it. With another plan the pulses
  have another length.
- **The strip wants 5 V,** and nearly 3.5 V on its data wire for a 1. The chip gives 3.3
  V. Many strips take it. A level shifter is the sure way.

## Write a signal of your own

The program for the lights has four steps, and you have seen all of it above:

<!-- example: examples/rp2350_tank.hpp#program -->
```cpp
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
```

- **`out` takes the next bit** from the queue that `put` fills. While the queue is empty
  the program waits in this step, and the wire stays low. After 0.28 ms of that the
  lights show their new colors.
- **`set` and `mov` put a level on the pin.** After the last step it begins again.
- **Each step takes one tick of the divided clock,** plus its `delay`. Count the ticks and
  you know the signal.
- **`static_assert(one_wire.ok())` checks it before the chip does.** With `.delay = 40`,
  which does not fit into a step, this line does not compile.

A program has 32 steps at most, and a block runs four at the same time. The chip has three
such blocks. The other steps (`in`, `push`, `pull`, `wait`, `jmp`, `irq`) are in
`vtr/rp2350/pio_asm.hpp`, with the names that the data sheet has for them.

## When it goes wrong

| What happens | What you see |
|---|---|
| you send faster than the wire | `send` gives false when four colors wait. Ask again |
| your program is busy between two lights | nothing, for about 0.11 ms: so long the four colors in the queue last. If the wire is then still for 0.28 ms (0.05 ms with old strips), the strip takes that for the end, and the next color goes to the first light |
| two programs want the same place of a block | `load` gives `pio_error::no_room` |
| the helper runs already | `configure` gives `pio_error::running`. Call `disable` first |
| the program has a mistake, and nothing checked it | `load` gives `pio_error::bad_program`; its `error` says what kind |
| the crystal does not start | `clocks.start` gives `clock_error::xosc_not_stable`, and the chip stays on its own slow clock |
| the pin was not given to the block with `configure` | nothing: the wire stays as it was |

## What else is in it

All of it has run on models only.

| Part | Header | |
|---|---|---|
| GPIO pins | `gpio.hpp` | `output`, `input`, `read`, `write`, interrupts |
| I²C, SPI | `i2c.hpp`, `spi.hpp` | for drivers of sensors and converters: [`ti`](../ti/USAGE.md) has a thermometer on a Pico 2 |
| serial port | `uart.hpp` | [`arm`](../arm/USAGE.md)'s driver, which fits this chip |
| timer | `timer.hpp` | a 64-bit count, and four alarms |
| DMA | `dma.hpp` | moves data between memory and a part of the chip, without the processor |
| ready PIO programs | `pio_programs.hpp` | `edge_capture` says when a wire went high, to two ticks; `pps_divider` makes a slow, exact pulse |

`gpio` of this library is not the one that the guide of
[`gpio`](../../libraries/platform/gpio/USAGE.md) describes, and the I²C driver waits for
its bus: neither works with `co_await`.

There is no driver for the analog inputs, PWM, USB, the second processor or the wireless
chip of a Pico 2 W.

## Testing your program

The models are in this library's tests, and may change without notice. For PIO it is
`pio_model`, in `tests/pio_model.hpp`:

- **`run(n)`** lets `n` ticks of the 150 MHz clock go by. Time stands still otherwise, so
  a loop that waits for the chip has to call it.
- **`rises(pin)`, `falls(pin)`** say at which ticks your program changed the wire.
- **`stimulus.push_back({tick, pin, level})`** changes a wire from outside.
- **`unsupported`** counts steps that the model cannot run. It should stay 0.

Test the wire, not the words that you put in, as `seen` does. That finds a wrong delay.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `block_.exec(0, pio::ins_set_pindirs_1); // the pin is an output` breaks 1: making a pin
  an output takes a step sent by hand, and the pin is given to the block elsewhere.
  Wanted: `configure` takes the pins it drives, and hands them over.
- `#include "../tests/pio_model.hpp" // the model: only this file needs it` breaks 3:
  the model is in this library's tests. Wanted: it is part of the library.
- "every block is tested against a model written" breaks 4: nothing shows yet that the
  chip does what the models do, and a Pico 2 has no start-up here. Wanted: a run on a
  board.
- Held by the release check: `vtr/rp2350/clocks.hpp pll_config`,
  `vtr/rp2350/dma.hpp dma_config`, `vtr/rp2350/gpio.hpp pad_config`,
  `vtr/rp2350/pio.hpp sm_config`, `tests/clocks_test.cpp`, `tests/dma_test.cpp`,
  `tests/i2c_test.cpp`, `tests/pio_test.cpp`, `tests/spi_test.cpp`,
  `tests/target_probe.cpp`, `tests/timer_gpio_test.cpp`, `tests/uart_test.cpp`.
