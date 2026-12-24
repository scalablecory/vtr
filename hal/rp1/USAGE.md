# rp1: the pins of a Raspberry Pi 5

On a Pi 5 the 40-pin header does not belong to the processor. It hangs on a chip of its
own, the RP1, and the processor reaches that chip over PCI Express. So a lamp on a pin
needs more than the address of a register: somebody has to find the chip, open its
windows and take the pins out of it. This library does that. Then the pins, buses and
fans are used as on any other chip.

**You cannot run this on a Pi 5 yet.** Nothing here starts on that board, and QEMU has no
Pi 5, so all of it has run only on a model of the chip. For a program on a real Pi 5 take
Linux, with `libgpiod` for the pins. This page is for you if you write a start-up for the
Pi 5, or want to try your program for its pins on a PC first.

## What you get

- **The pins of the header,** GPIO 0 to 27, as [`gpio`](../../libraries/platform/gpio/USAGE.md)
  describes them: outputs, inputs, and a task that waits until a button moves.
- **The buses on those pins:** `i2c_block`, `spi_block` and `i2s_block`, for the guides of
  [`i2c`](../../libraries/platform/i2c/USAGE.md),
  [`spi`](../../libraries/platform/spi/USAGE.md) and
  [`i2s`](../../libraries/platform/i2s/USAGE.md). `pwm_block` is for
  [`pwm`](../../libraries/platform/pwm/USAGE.md), and `adc_block` measures voltages, and
  the heat of the chip.
- **Each part is handed out once.** `chip.claim(...)` gives a part of the chip to one
  driver. The next one that asks for it gets `in_use`.
- **Interrupts, or none.** A part can raise an interrupt of the processor. Without that
  you ask it with `poll()`, as below, and nothing else changes.
- **A model of the chip and its bus,** `rp1::testing::rp1_model`, for tests on a PC.

It allocates nothing. The processor waits for the bus at each read, not at a write.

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

If both press between two calls of `poll()`, the one with the lower pin number wins. Link
`vtr::rp1`, `vtr::gpio`, `vtr::pci` and `vtr::coro`.

### On a board

Your start-up brings the link to the chip up and gives it addresses, with
[`pci::assign`](../../libraries/platform/pci/README.md). Then the chip's own firmware has
to have run: `wait_for_firmware` waits for it, one second at most. After that, this
replaces the bench. It compiles for a 64-bit Arm processor and has never run on one:

<!-- example: examples/rp1_quiz_pi5.cpp#board -->
```cpp
namespace rp1 = vtr::rp1;
using registers = rp1::mmio_window<>;

// Returns who was first, or nothing if the chip or its pins cannot be used. `map` makes
// physical addresses usable, as device memory.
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
- **If the chip is gone, a pin reads as high.** `read()` has no error, so a lost link and
  a button that nobody presses look the same. `pins.gone()` counts the polls that found no
  chip, and taking a pin says `fault` then.
- **`identify` says what is wrong:** `not_rp1` for another device, and
  `firmware_not_running` when you ask too early.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `if (!found || !chip.start(bench.dev, *found, bench.rp1.windows()))` breaks 1: five
  steps, each with an error of its own, before the first pin. Wanted: one call that gives
  the chip or says why not.
- `rp1_tests::gpio_model wires(bench.rp1);` breaks 3: the wires on the pins are a model in
  this library's tests. Wanted: it is part of the library, as the chip's model is.
- "QEMU has no Pi 5" breaks 4: nothing has shown yet that the real chip does what the
  model does. Wanted: a run on a board.
