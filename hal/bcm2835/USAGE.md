# bcm2835: a Raspberry Pi 3 without Linux

A Pi sits in a box on a mast and counts birds. Nobody comes by to look at it. So it must
say how it is, and it must restart by itself when its program hangs. With Linux that is
`vcgencmd` and `/dev/watchdog`. This library is for a program that runs on the Pi without
an operating system: it has the drivers for the parts of the chip that Linux would drive,
from the pins to the SD card.

**Where it works today:**

| Your board | |
|---|---|
| a PC, on models of the chip | yes: the first program |
| QEMU's `raspi3b` | yes, most of it; [the table below](#what-else-is-in-it) says what |
| a real Raspberry Pi 3 or Zero 2 W | not tried |
| a Raspberry Pi 1, Zero or first 2 | no: a 32-bit processor, and nothing here starts on it |
| a Raspberry Pi 4 or 5 | no: other chips. [`rp1`](../rp1/USAGE.md) is about the Pi 5's |

QEMU's Pi never gets hot, has no weak power supply and no buttons, so what the drivers do
about those only models have shown. If Linux is fine on your Pi, use it. Without Linux,
[Circle](https://github.com/rsta2/circle) has run on real Pis for years. What you get here
instead is a program that you can try on a PC, over models that you can make fail.

## A first program

This runs on your PC. Models play the Pi: its firmware, and the block that restarts it.

<!-- example: examples/bcm2835_mast.cpp -->
```cpp
// The Pi on a mast of bcm2835_mast.hpp, on a PC: a model of the Pi's firmware, and one of the
// block that restarts the board.
#include "bcm2835_mast.hpp"

#include "../tests/firmware_model.hpp" // the models: only this file needs them
#include "../tests/models.hpp"
#include <array>
#include <cstdio>

namespace model = vtr::bcm2835::model;

void show(const std::expected<mast::health, mast::pi::firmware_error>& now) {
  if (!now) {
    std::puts(mast::reason(now.error()));
    return;
  }
  std::printf("%.*s, %u MB, %d C%s\n", static_cast<int>(now->board.size()), now->board.data(),
              now->memory_mb, now->celsius, now->weak_supply ? ", weak power supply" : "");
}

int main() {
  // The bench: the firmware reads its questions from `memory`, and answers in it.
  alignas(64) static std::array<std::uint32_t, 32> memory{};
  model::test_memory::base = reinterpret_cast<std::uint8_t*>(memory.data());
  model::firmware_model answers;
  model::mailbox_model mailbox;
  mailbox.ram = model::test_memory::base;
  mailbox.ram_size = sizeof memory;
  mailbox.ram_bus = 0xc000'1000; // where the firmware sees address 0x1000, the memory's
  mailbox.firmware = [&](std::uint32_t* words, std::uint32_t count) { answers(words, count); };

  mast::pi::firmware<model::bus, model::test_memory> firmware(mailbox.s.bus(), memory, 0xc000'0000);
  show(mast::ask(firmware));
  answers.temperature_mc = 81'900;
  answers.throttle_sticky = 1u << 16; // the voltage was too low, a while ago
  show(mast::ask(firmware));
  answers.unknown_tags = true;
  show(mast::ask(firmware));
  mailbox.answer = false;
  show(mast::ask(firmware));

  model::pm_model chip;
  mast::pi::pm<model::bus> power(chip.s.bus());
  int round = 0;
  mast::work_guarded(power, [&] {
    ++round;
    const unsigned seconds = round == 3 ? 60 : 2; // the third one hangs
    chip.run(seconds * mast::pi::watchdog_ticks_per_s);
    std::printf("round %d: %s\n", round, chip.resets == 0 ? "done" : "the board restarts");
    return chip.resets == 0;
  });
}
```

<!-- output: examples/bcm2835_mast.out -->
```text
Raspberry Pi 3 Model B, 1024 MB, 47 C
Raspberry Pi 3 Model B, 1024 MB, 81 C, weak power supply
the firmware does not know the question
the firmware does not answer
round 1: done
round 2: done
round 3: the board restarts
```

The part that goes onto the Pi is in the header:

<!-- example: examples/bcm2835_mast.hpp -->
```cpp
// A Raspberry Pi in a box on a mast, where nobody comes by to look at it. It has to say how
// it is, and to restart by itself when its program hangs. bcm2835_mast.cpp runs this on
// models of the chip, bcm2835_mast_pi.cpp on a Raspberry Pi 3.
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/pm.hpp>
#include <vtr/bcm2835/revision.hpp>

namespace mast {
namespace pi = vtr::bcm2835;

struct health {
  std::string_view board;
  std::uint32_t memory_mb;
  int celsius;
  bool weak_supply; // now, or earlier: the firmware remembers it
};

// Asks the Pi's own firmware. A question can wait for a second, so ask before the work.
std::expected<health, pi::firmware_error> ask(auto& firmware) {
  const auto code = firmware.board_revision();
  if (!code)
    return std::unexpected(code.error());
  const auto heat = firmware.temperature(); // in thousandths of a degree
  if (!heat)
    return std::unexpected(heat.error());
  const auto limits = firmware.throttled();
  if (!limits)
    return std::unexpected(limits.error());
  const pi::board_revision board = pi::decode_revision(*code);
  return health{.board = pi::board_name(board.type),
                .memory_mb = board.memory_mb,
                .celsius = static_cast<int>(*heat / 1000),
                .weak_supply = limits->under_voltage() ||
                               (limits->occurred() & pi::throttle_state::under_voltage_bit) != 0};
}

constexpr const char* reason(pi::firmware_error error) {
  if (error == pi::firmware_error::of(pi::mailbox_error::no_answer))
    return "the firmware does not answer";
  if (error == pi::firmware_error::of(pi::property_error::tag_unanswered))
    return "the firmware does not know the question";
  return "the firmware cannot be asked";
}

// Works round by round until `work` says that it is done. If a round takes longer than ten
// seconds, or `work` hangs, the chip restarts the board. After a crash it stays off.
void work_guarded(auto& power, auto&& work) {
  while (power.watchdog_start(10'000)) // milliseconds; each call begins again
    if (!work())
      break;
  power.watchdog_stop();
}

} // namespace mast
```

Every Pi has a second processor with a program of its own, the firmware. It knows which
board this is, and whether the power supply is too weak, which is a common cause of a Pi
that fails now and then.

Link `vtr::bcm2835`. The models are not part of it: the example takes them from this
library's tests.
[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a board

On a Raspberry Pi 3 the models go, and the addresses of the chip come in. `aarch64` is for
the memory that two processors share:

<!-- example: examples/bcm2835_mast_pi.cpp#ask -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;
using clock_1mhz = pi::system_clock<registers>;

std::expected<mast::health, pi::firmware_error> health_of_pi() {
  // The firmware runs on another processor, which does not see this one's caches.
  alignas(64) static std::uint32_t words[32];
  static pi::firmware<registers, vtr::aarch64::noncoherent_memory, clock_1mhz> firmware(
      registers(0x3f00'b880), words, 0xc000'0000, // where that processor finds address 0
      clock_1mhz{registers(0x3f00'3000)});
  return mast::ask(firmware);
}

// Says it on the serial port. False if the firmware could not be asked.
bool tell_health_of_pi() {
  const auto health = health_of_pi();
  if (!health) {
    vtr::aarch64::print("bcm2835: %s\n", mast::reason(health.error()));
    return false;
  }
  char board[40] = {}; // print takes no string_view
  health->board.copy(board, sizeof board - 1);
  vtr::aarch64::print("bcm2835: %s, %u MB, %d C%s\n", board, health->memory_mb, health->celsius,
                      health->weak_supply ? ", weak power supply" : "");
  return true;
}
```

This boots it on QEMU's Pi, among the programs of other guides:
`tools/check.py test --show "bcm2835:" -p qemu-aarch64-kernel kernel_guides_raspi3b_qemu`.

<!-- expected: ../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_raspi3b_qemu -->
```text
bcm2835: Raspberry Pi 3 Model B, 1024 MB, 25 C
bcm2835: the sensor says 25 C
```

How a program of yours gets into such an image is in
[`aarch64`'s guide](../aarch64/USAGE.md#a-program-of-your-own).
`kernel_guides_pi_demo`, beside the image named there, is the one to copy for a Pi. Its
`app_main` makes the chip's addresses usable first, with
`map_mmio(phys_addr{0x3f00'0000}, 0x100'0000)`.

- **Ask at the start.** The processor does nothing else until the firmware answers. That
  can take a second for each question.
- **Make one `firmware` for the whole program,** as the `static` above does. It owns the
  mailbox through which the two processors talk.
- **The memory for the questions** has to be a multiple of 64 bytes and begin at one, as
  `words` does.

The headers are `vtr/bcm2835/firmware.hpp`, `revision.hpp` and `system_timer.hpp` for this
part, `pm.hpp` and `thermal.hpp` for the next two, and `vtr/aarch64/aarch64.hpp`.

### What you can ask

| Question | Answer |
|---|---|
| `board_revision()` | a code; `decode_revision` makes the board, its memory and its chip of it |
| `board_serial()`, `mac_address()` | the board's serial number; its network address, six bytes |
| `clock_rate(pi::clock_id::arm)` | how fast a clock runs, in Hz. Others are `core`, `uart`, `emmc` |
| `temperature()`, `max_temperature()` | thousandths of a degree: now, and where the firmware begins to slow the chip down |
| `throttled()` | `under_voltage()` and `throttled()` are now; `occurred()` has the same as bits, for earlier |
| `arm_memory()` | where this processor's memory begins, and its size in bytes |

Each gives a `std::expected`: a value, or a `firmware_error`. Compare the error as
`reason` does above.

## Restart when the program hangs

<!-- example: examples/bcm2835_mast_pi.cpp#guard -->
```cpp
// Calls `work` again and again, until it returns false.
void work_on_pi(bool (*work)()) {
  pi::pm<registers> power(registers(0x3f10'0000));
  mast::work_guarded(power, work);
}
```

A round that takes longer than ten seconds restarts the board. **A crash does not.** After
a null pointer or a panic the platform turns the board off, and that takes the watchdog
away: the Pi on the mast stays dark. If yours must come back, change `finish` in [the
platform's `board.cpp`](../../platforms/aarch64-kernel/src/board.cpp), so that it calls
`reset()` and not `power_off()`. Nobody has tried that.

**The chip cannot count to 16 seconds.** Above `pi::watchdog_max_ms`, which is 15,999,
`watchdog_start` returns false and starts nothing. QEMU cannot show the watchdog at work:
it restarts its Pi at once when the watchdog starts.

`power.reset()` restarts the board now, and `power.power_off()` turns it off.

## Watch the heat while it works

A question to the firmware can stop the whole program for a second. The chip has a sensor
that the program can read itself, by looking at one address:

<!-- example: examples/bcm2835_mast_pi.cpp#sensor -->
```cpp
// The temperature from the chip's own sensor, in degrees, without asking the firmware.
std::optional<int> heat_of_pi() {
  pi::thermal<registers> sensor(registers(0x3f21'2000), pi::thermal_bcm2837);
  sensor.init(); // starts it, unless the firmware did
  const auto heat = sensor.read();
  if (!heat)
    return std::nullopt;
  return *heat / 1000;
}
```

This is the heat of the chip, not of the box. Give it the numbers of your chip. With
`thermal_bcm2835`, which is for the Pi 1 and the first Pi 2, a Pi 3 seems to be 5 degrees
colder than it is.

## When it goes wrong

| What happens | What you see |
|---|---|
| the firmware does not answer | after one second `mailbox_error::no_answer`. The next question waits a second for the late answer and gives `mailbox_error::abandoned`, and those after it give the same at once. As soon as the late answer has come, they work again |
| the mailbox stays full | `mailbox_error::busy`: nothing was sent |
| the program crashes | a report on the serial port; then the board is off, with or without the watchdog |
| the firmware does not know the question | `property_error::tag_unanswered`, at once |
| the firmware answers something else, or does not do what it was asked | another `property_error`, or a `firmware_refusal` |
| the memory for the questions shares 64 bytes with something else | `mailbox_error::misaligned`, at once |
| the board is newer than this library | `board_name` gives "unknown board" |
| the sensor has no value | `thermal_error::not_valid`, after 10,000 looks |

An answer that comes late still goes into `words`. That is why this memory must live as
long as the program. **If one question was lost and you want to ask again,** make a second
`firmware` object with memory of its own, and leave the first alone. If the firmware has
stopped, no question helps. Then restart the board, with `power.reset()`.

## What else is in it

Most of the drivers fit an interface that other chips have, too. The guide of that
interface shows the driver at work on a Pi:

| For | Driver | Has run on |
|---|---|---|
| [lamps, buttons](../../libraries/platform/gpio/USAGE.md) | `gpio_bank` | QEMU; buttons only on a model |
| [sensors on two wires](../../libraries/platform/i2c/USAGE.md) | `bsc` | QEMU |
| [chips on four wires](../../libraries/platform/spi/USAGE.md) | `spi0`; `aux_spi` for SPI1 and SPI2 | QEMU; `aux_spi` on a model |
| [fans, dimmers, servos](../../libraries/platform/pwm/USAGE.md) | `pwm_block` | a model |
| [sound](../../libraries/platform/i2s/USAGE.md) | `pcm_controller` | a model |

**The pins take 3.3 V; more can destroy the chip.** A sensor or a serial port with 5 V
needs a level converter, and an RS-232 plug does, too.

These have no guide. The comment at the top of each header says how to use it:

- **`framebuffer.hpp`**: a picture on the HDMI screen, by asking the firmware for memory
  that it shows.
- **`rng.hpp`**: random numbers from the chip.
- **`aux_uart.hpp`**: the Pi 3's second serial port, which is the one on the header's pins
  while Bluetooth has the first. The first one is a PL011: [`arm`](../arm/USAGE.md) reads
  it.
- **`sdhost.hpp`**: the SD card, when the other controller is taken by Wi-Fi.
- **`dma.hpp`**: copies memory while the program does something else.
- **`gpclk.hpp`**: a clock on a pin, for a chip that needs one.
- **`cprman.hpp`, `intc.hpp`, `system_timer.hpp`**: clocks, interrupts and a timer, for
  whoever writes a start-up.

**Hold the chip's main clock still.** Many of these divide it, and the firmware changes it
to save power. Then a serial port or an SD card runs at the wrong speed, and nothing says
so. Put `core_freq` and `core_freq_min` with the same number into `config.txt`, and give
the driver what `clock_rate(pi::clock_id::core)` says.

A Pi 4 has many of these parts at other addresses, and some that are different. This
library has only the older ones.

## Testing your program

Write the part that decides something against `auto&`, as `ask` does, and give it an
object of yours with the same functions. Or take this library's own models from its tests,
as the first program does:

- **`firmware_model`**, in `tests/firmware_model.hpp`. `revision` is the board's code,
  `throttle_now` and `throttle_sticky` are the troubles of now and of earlier,
  `set_clock(...)` sets a clock, and `unknown_tags` makes it know no question.
- **`mailbox_model`** and **`pm_model`**, in `tests/models.hpp`. With `answer = false` the
  first gives no answer. `run(ticks)` lets the time of the second go by, and `resets`
  counts the restarts.
- **`thermal_model`**, in `tests/clock_models.hpp`: the sensor of a Pi 3, with
  `temperature_mc`.

They may change without notice. Only `testing/sdhost_model.hpp` is meant for other
programs.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `registers(0x3f00'b880), words, 0xc000'0000, // where that processor finds address 0`
  breaks 1: four numbers that a program copies. Wanted: a Pi 3 that hands out its parts.
- `while (power.watchdog_start(10'000)) // milliseconds; each call begins again` breaks 2:
  whoever thinks in seconds and writes 10 has a board that restarts all the time. Wanted:
  it takes a duration.
- `mast::work_guarded(power, work);` breaks 4: it brings the board back after a hang, and
  not after a crash. Wanted: a program can choose that it starts again.
- `#include "../tests/firmware_model.hpp" // the models: only this file needs them` breaks
  3: a program of yours cannot test itself like this. Wanted: the models are part of the
  library.
- "Firmware calls beside live work" breaks 4: a program that serves a network cannot ask
  whether the supply is weak. Wanted: a question that is awaited.
- Held by the release check: `vtr/bcm2835/aux_spi.hpp aux_spi_config`,
  `vtr/bcm2835/bsc.hpp bsc_config`, `vtr/bcm2835/dma.hpp dma_channel_config`,
  `vtr/bcm2835/spi0.hpp spi0_config`, `tests/aux_spi_test.cpp`, `tests/bsc_test.cpp`,
  `tests/dma_test.cpp`, `tests/firmware_test.cpp`, `tests/gpio_asm_probe.cpp`,
  `tests/gpio_test.cpp`, `tests/soc_test.cpp`, `tests/spi0_test.cpp`.
