# rp1: the pins of a Raspberry Pi 5

On a Pi 5 the 40-pin header does not belong to the processor. It hangs on a chip of its
own, the RP1, and the processor reaches that chip over PCI Express. So a lamp on a pin
needs more than the address of a register: somebody has to find the chip, open its
windows and take the pins out of it. This library does that. Then the pins, buses and
fans are used as on any other chip.

**Where it works today:**

| Where | |
|---|---|
| a PC, on a model of the chip | yes: all examples below |
| a Raspberry Pi 5 | **no: nothing here starts on that board** |
| QEMU | no, it has no Pi 5 |
| a Raspberry Pi 4 or older | no, they do not have this chip; [`bcm2835`](../bcm2835/USAGE.md) is for the Pi 3 |

For a program on a real Pi 5 take Linux, with `libgpiod` for the pins. This page is for
you if you write a start-up for the Pi 5, or want to try your program for its pins on a PC
first.

## What you get

- **The pins of the header,** GPIO 0 to 27, as
  [`gpio`](../../libraries/platform/gpio/USAGE.md) describes them: outputs, inputs, and a
  task that waits until a button moves.
- **The buses on those pins:** `i2c_block`, `spi_block` and `i2s_block`, for the guides of
  [`i2c`](../../libraries/platform/i2c/USAGE.md),
  [`spi`](../../libraries/platform/spi/USAGE.md) and
  [`i2s`](../../libraries/platform/i2s/USAGE.md). `pwm_block` is for
  [`pwm`](../../libraries/platform/pwm/USAGE.md), and `adc_block` measures voltages, and
  the heat of the chip.
- **Each part is handed out once.** `chip.claim(...)` gives a part of the chip to one
  driver. The next one that asks for it gets `rp1::error::in_use`. `claim_gpio(chip)`
  claims the three parts that the pins need. `describe(error)` says each error in words.
- **Interrupts, or none.** `pins.route(...)` makes the chip raise an interrupt of the
  processor. The examples here do without, and call `poll()` in a loop.
- **A model of the chip and its bus,** `rp1::testing::rp1_model`, for tests on a PC. The
  examples run on it.

It allocates nothing. The processor waits for the bus at each read, not at a write, so a
write never says that it failed.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## What then works

Two players have a button each. Whose lamp lights?

<!-- example: examples/rp1_quiz.hpp -->
```cpp
// Two players, two buttons, two lamps: who was first? rp1_quiz.cpp plays it on a model of the
// Pi 5's I/O chip, rp1_quiz_pi5.cpp has the lines for a board.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/io/cancel.hpp>

namespace quiz {

struct question {
  const char* winner = nullptr;
  int playing = 0;               // who still waits
  vtr::io::cancel_source solved; // ends the wait of whoever was slower
};

// The button connects its pin to ground, so pressed is low.
vtr::task<void> player(const char* name, vtr::gpio::edge_input auto& button,
                       vtr::gpio::digital_output auto& lamp, question& now) {
  ++now.playing;
  if (button.arm(vtr::gpio::edge::falling)) {
    const auto pressed = co_await button.wait_edge(now.solved.token());
    if (pressed && now.winner == nullptr) {
      now.winner = name;
      lamp.write(true);
      now.solved.request_cancel();
    }
  }
  --now.playing;
}

} // namespace quiz
```

Nothing in it is about the RP1. The first lines of `main` are what a Pi 5 needs that other
boards do not:

<!-- example: examples/rp1_quiz.cpp -->
```cpp
// The quiz of rp1_quiz.hpp on a model of the Pi 5's I/O chip, which sits behind a model of
// PCI Express as it does on the board.
#include "rp1_quiz.hpp"

#include "../tests/fixture.hpp" // the models: only this file needs them
#include "../tests/gpio_model.hpp"
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/rp1/gpio.hpp>
#include <vtr/rp1/rp1.hpp>

namespace rp1 = vtr::rp1;
using vtr::gpio::pull;

int main() {
  rp1_tests::fixture bench; // the chip on its bus, and wires on its pins
  rp1_tests::gpio_model wires(bench.rp1);

  const auto found = rp1::identify(bench.dev);
  rp1::chip<rp1_tests::window> chip;
  if (!found || !chip.start(bench.dev, *found, bench.rp1.windows()))
    return 1;
  auto blocks = rp1::claim_gpio(chip); // the pins of the 40-pin header
  if (!blocks)
    return 1;
  rp1::gpio_bank<rp1_tests::window, true> pins(std::move(*blocks), rp1::bank_voltage::v3_3);

  auto red_button = pins.take_input(5, pull::up), blue_button = pins.take_input(6, pull::up);
  auto red_lamp = pins.take_output(23, false), blue_lamp = pins.take_output(24, false);
  if (!red_button || !blue_button || !red_lamp || !blue_lamp)
    return 1;
  quiz::question now;
  vtr::start_detached(quiz::player("red", *red_button, *red_lamp, now));
  vtr::start_detached(quiz::player("blue", *blue_button, *blue_lamp, now));

  wires.drive(6, false); // blue presses
  while (now.playing != 0)
    pins.poll();
  std::printf("%s was first; the red lamp is %s, the blue one %s\n", now.winner,
              wires.wire(23) ? "on" : "off", wires.wire(24) ? "on" : "off");
}
```

<!-- output: examples/rp1_quiz.out -->
```text
blue was first; the red lamp is off, the blue one on
```

If both press between two calls of `poll()`, the one with the lower pin number wins. The
`true` in `gpio_bank<..., true>` is for pins that can wait; without it they only read and
write. Link `vtr::rp1`, `vtr::gpio`, `vtr::pci` and `vtr::coro`.

The bench has two parts. `fixture` is the chip on its bus, and `bench.rp1.link_down()`
takes it away. `gpio_model` is the wires: `drive` puts a level on one, `wire` says what
is on it. If you only want to know whether your program is right, the simulated pins of
`gpio`'s guide need less. Take this bench to test the start and the loss of the chip.

### On a board

Your start-up brings the link to the chip up. Then the chip's own firmware has to run:
`wait_for_firmware` waits for it, one second at most. **Only then give the chip its
addresses,** with [`pci::assign`](../../libraries/platform/pci/README.md): before that it
asks for too few. After that, this replaces the bench. It compiles for a 64-bit Arm
processor and has never run on one:

<!-- example: examples/rp1_quiz_pi5.cpp#board -->
```cpp
namespace rp1 = vtr::rp1;
using registers = rp1::mmio_window<>;

// Returns who was first, or nothing if the chip or its pins cannot be used, or are lost
// during the game. It waits until somebody presses. `map` makes physical addresses usable,
// as device memory.
const char* quiz_on_pi5(vtr::pci::ecam_access bus, const vtr::pci::host_bridge& bridge,
                        volatile void* (*map)(vtr::phys_addr, std::uint64_t)) {
  vtr::pci::device device(bus, {1, 0, 0}); // the only one behind that link
  const auto found = rp1::identify(device);
  if (!found)
    return nullptr;
  const auto windows = rp1::map_bars(*found, bridge, map);
  rp1::chip<registers> chip;
  if (!windows || !chip.start(device, *found, *windows))
    return nullptr;
  auto blocks = rp1::claim_gpio(chip);
  if (!blocks)
    return nullptr;
  rp1::gpio_bank<registers, true> pins(std::move(*blocks), rp1::bank_voltage::v3_3);
```

- **`bank_voltage::v3_3` is right for a Pi 5.** The other value, on pins that have 3.3 V,
  may damage the chip.
- **More than 3.3 V on a pin can destroy it.** A device with 5 V needs a level converter.
- **`identify` says what is wrong:** `not_rp1` for another device, and
  `firmware_not_running` when you ask too early.

### When the chip is lost, or a pin is taken

<!-- example: examples/rp1_lost.cpp#taken -->
```cpp
if (rp1::claim_gpio(chip).error() == rp1::error::in_use)
  std::puts("the pins have an owner already");
if (pins.take_input(23).error() == gpio::error::in_use)
  std::puts("pin 23 is taken");
```

<!-- example: examples/rp1_lost.cpp#lost -->
```cpp
bench.rp1.link_down(); // from here on the processor does not reach the chip
std::printf("%d task waits for the button\n", now.playing);
pins.poll(); // finds no chip, and ends every wait with gpio::error::fault
std::printf("%d tasks wait\n", now.playing);
if (!pins.present()) // asks the chip, at any time
  std::puts("the chip is gone");
if (button->level().error_or(gpio::error::busy) == gpio::error::fault)
  std::printf("the button cannot be read; read() says %s\n", button->read() ? "open" : "pressed");
lamp->write(false); // goes nowhere, and says nothing
std::printf("the lamp is %s\n", wires.wire(23) ? "still on" : "off");
if (pins.take_input(7).error() == gpio::error::fault)
  std::puts("no more pins can be taken");
```

<!-- output: examples/rp1_lost.out -->
```text
the pins have an owner already
pin 23 is taken
1 task waits for the button
0 tasks wait
the chip is gone
the button cannot be read; read() says open
the lamp is still on
no more pins can be taken
```

- **A lost chip sends no interrupt.** So call `poll()` from time to time too, not only
  after an interrupt. The first one that finds no chip ends every wait with
  `gpio::error::fault`.
- **`read()` cannot tell a lost chip from an open button:** both are true. `level()` asks
  the same and gives `fault` for the lost chip.
- **`poll()` looks at the chip only while a pin is armed or a task waits.** A program that
  has outputs alone asks `pins.present()`.
- **An output may stay as it was,** as the lamp does here. Your program cannot reach it
  any more. A motor needs a stop that does not depend on this chip.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `if (!found || !chip.start(bench.dev, *found, bench.rp1.windows()))` breaks 1: five
  steps, each with an error of its own, before the first pin. Wanted: one call that gives
  the chip or says why not.
- `rp1_tests::gpio_model wires(bench.rp1);` breaks 3: the wires on the pins are a model in
  this library's tests. Wanted: it is part of the library, as the chip's model is.
- `lamp->write(false); // goes nowhere, and says nothing` breaks 2: a write to a lost chip
  looks like any other, and so does `read()`. Wanted: code that takes any library's pin
  can ask whether the pin still answers, as `level()` does here.
- "QEMU has no Pi 5" breaks 4: nothing has shown yet that the real chip does what the
  model does. Wanted: a run on a board.
