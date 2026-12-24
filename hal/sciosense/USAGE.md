# sciosense: picoseconds between two edges, with an AS6500

Light needs 6.7 picoseconds to go a millimetre there and back. A microcontroller's timer
counts in steps of some nanoseconds, a metre. ScioSense's AS6500 is a stopwatch for what
lies between: four inputs, and for each edge a time in steps of 1 ps. This library starts
the chip, checks that it is there and set up, and hands you the edges. When microseconds
are enough, a timer of your microcontroller does it without another chip.

| Where it works today | |
|---|---|
| A model of the chip, on a simulated bus | tried: everything on this page |
| An RP2350, the chip of a Raspberry Pi Pico 2 | compiled, not tried |
| Another board | yours to connect: a class with one function, [below](#put-it-on-a-board) |

## A first program

A laser rangefinder. The electronics send an edge to STOP1 when the pulse leaves and one
to STOP2 when the echo comes. Here a model of the converter, on a simulated bus, stands in
for the board:

<!-- example: examples/sciosense_range.cpp -->
```cpp
// The rangefinder on a simulated bus, with a model of the converter on it.
#include "sciosense_range.hpp"

#include <cstdio>
#include <vtr/sciosense/testing/as6500_model.hpp> // the model: only this file needs it
#include <vtr/serial_bus/sim.hpp>

namespace as6500 = vtr::sciosense::as6500;

int main() {
  // The bench: a clock, an SPI controller with one chip select, the converter behind it.
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::spi_controller<1> controller;
  vtr::sciosense::testing::as6500_model part(clock);
  controller.attach(0, part);

  // From here on, as on a board.
  vtr::serial_bus::spi_device bus(
      controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});
  as6500::tdc tdc(bus, clock);
  if (const auto started = tdc.start({}); !started) {
    std::puts(describe(started.error()));
    return 1;
  }

  // The laser, and what stands in its way: a step of the converter is 0.15 mm.
  std::uint32_t period = 0;
  const auto aim = [&](const char* at, double metres) {
    const auto fire = [&] {
      period += 1000;
      part.stop(0, period, 40'000);
      const auto back = 40'000 + static_cast<std::uint32_t>(metres / 149.896'229e-6 + 0.5);
      if (metres > 0)
        part.stop(1, period + back / 100'000, back % 100'000);
    };
    if (const auto away = distance(tdc, clock, fire))
      std::printf("%-14s %9.4f m\n", at, *away);
    else
      std::printf("%-14s %s\n", at, away.error());
  };
  aim("a wall", 12.345);
  aim("1 mm further", 12.346);
  aim("a church", 853.2);
  aim("the sky", 0);
  part.absent = true;
  aim("a loose wire", 12.345);
}
```

<!-- output: examples/sciosense_range.out -->
```text
a wall           12.3450 m
1 mm further     12.3461 m
a church        853.2000 m
the sky        no echo
a loose wire   the converter did not see the pulse leave
```

`distance` is the program itself. It has a header of its own, because the board below uses
it too:

<!-- example: examples/sciosense_range.hpp#distance -->
```cpp
using vtr::gpsdo::tdc_raw; // an edge: `refid`, a period of the 10 MHz clock, and `stop` in it

// From one edge to a later one, in picoseconds. The converter cuts each period of its clock
// into 100,000 steps. It counts the periods up to 2^24, 1.7 s, and starts again.
inline std::int64_t picoseconds(tdc_raw from, tdc_raw to) {
  const std::int64_t periods = (to.refid - from.refid) & 0xff'ffff;
  return periods * 100'000 + to.stop - from.stop;
}

// The way to the first echo in metres, or why there is none. `fire` sends the pulse.
std::expected<double, const char*> distance(auto& tdc, auto& delay, auto fire) {
  constexpr std::int64_t longest = 10'000'000;                        // ps, there and back: 1.5 km
  constexpr double metres_per_picosecond = 299'792'458.0 / 2 * 1e-12; // light, one way of two

  fire();
  delay.wait_us(20);

  std::optional<tdc_raw> left;
  std::optional<double> metres;
  const auto read = tdc.drain([&](unsigned channel, tdc_raw edge) {
    if (channel == 1) {
      left = edge;
    } else if (channel == 2 && left && !metres) {
      const std::int64_t flight = picoseconds(*left, edge);
      if (flight >= 0 && flight <= longest) // or it is the echo of a pulse before this one
        metres = static_cast<double>(flight) * metres_per_picosecond;
    }
  });
  if (!read)
    return std::unexpected(describe(read.error()));
  if (!left)
    return std::unexpected("the converter did not see the pulse leave");
  if (!metres)
    return std::unexpected("no echo");
  return *metres;
}
```

`drain` empties the chip's queues into the function that you give it, so every shot starts
with empty ones. An echo that comes too late for its own shot is still told from the next
one's, by the period in which it came. Link `vtr::sciosense`, `vtr::gpsdo` for the type of
an edge and, for the bench, `vtr::serial-bus`.

The steps are fine; the chip's noise is not as small. Its data sheet gives 20 ps for a
single measurement, some millimetres here, so measure often and take the mean. A setting
halves the noise, `{.high_resolution = as6500::resolution::x4}` in `start`, for shorter
queues.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a board

`distance` stays as it is. What the bench made, the board now makes: here an RP2350, with
the laser on a pin.

<!-- example: examples/sciosense_board.cpp#board -->
```cpp
namespace rp = vtr::rp2350;
namespace as6500 = vtr::sciosense::as6500;
using registers = vtr::regs::mmio_bus<>;

constexpr std::uint32_t clock_hz = 150'000'000;

// The delay a driver asks for: a timer that counts the 150 MHz clock.
struct timer_delay {
  rp::timer<registers>* timer;
  void wait_us(std::uint32_t us) noexcept {
    const auto end = timer->count() + std::uint64_t{us} * (clock_hz / 1'000'000);
    while (timer->count() < end) {
    }
  }
};

// Measures ten times a second. The converter's data output is on GPIO 8, its select on 9,
// clock on 10 and data input on 11; GPIO 14 fires the laser. Returns false when the board or
// the converter does not start.
bool rangefinder(void (*show)(std::expected<double, const char*>)) {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb),
                                resets});
  if (!clocks.start(rp::plan_12mhz) || // from the board's 12 MHz crystal
      !rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::spi1)))
    return false;

  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);
  timer_delay delay{&timer};

  rp::gpio<registers> pins(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::gpio_chip_selects<registers, 1> selects(pins, {9});
  if (!pins.output(14, false) || !selects.open() || !pins.configure(8, rp::function::spi) ||
      !pins.configure(10, rp::function::spi) || !pins.configure(11, rp::function::spi))
    return false;
  rp::spi_master controller(registers(rp::base::spi1), resets, rp::block_reset::spi1, selects,
                            clock_hz);
  if (!controller.open())
    return false;

  vtr::serial_bus::spi_device bus(
      controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});
  as6500::tdc tdc(bus, delay);
  if (!tdc.start({.stops = 0b0011, .rstidx_pin = false})) // STOP1 and STOP2; RSTIDX not used
    return false;
  while (true) {
    show(distance(tdc, delay, [&] {
      pins.write(14, true);
      delay.wait_us(1);
      pins.write(14, false);
    }));
    delay.wait_us(100'000);
  }
}
```

The build compiles this for the chip and does not link it: an image also needs start-up
code and a memory map, and this has not run on a chip yet. For one that `hal/` does not
know, `controller` is a class with `transfer(config, write, read) noexcept`, which returns
a `serial_bus::bus_result<void>`, and `delay` one with `wait_us(n) noexcept`.

The chip needs a clock of its own on REFCLK, and all times are as good as that clock. The
numbers here are for 10 MHz. For another frequency, set `divisions` to its period in
picoseconds, and use it in the place of 100,000. RSTIDX, a pin that restarts the count of
periods, is on unless you turn it off, as here; when it is on, something has to drive it.

A second converter shares the bus: give it a `spi_device` with its own `chip_select`, and a
`tdc`.

## Ask how good your oscillator is

A GPS receiver gives a pulse each second. Let your oscillator clock the converter, count
how much of its time passes from one pulse to the next, and the difference to a second is
its error.

<!-- example: examples/sciosense_pps.cpp#late -->
```cpp
// How much later than `seconds` after `from` the edge `to` came, in picoseconds by the
// oscillator. It is right as long as they are less than 0.8 s off, however long ago `from` was.
std::int64_t late_by(tdc_raw from, tdc_raw to, std::int64_t seconds) {
  auto periods = (std::int64_t{to.refid} - from.refid - seconds * 10'000'000) & 0xff'ffff;
  if (periods >= 0x80'0000)
    periods -= 0x100'0000;
  return periods * 100'000 + to.stop - from.stop;
}
```

This one runs in a program's loop, which has other things to do. The converter's INTERRUPT
pin is low while an edge waits, so a turn without one costs a look at a pin.

<!-- example: examples/sciosense_pps.cpp#gauge -->
```cpp
class oscillator_gauge {
public:
  // One turn of the program's loop. `waiting`: the converter's INTERRUPT pin is low.
  void poll(auto& tdc, bool waiting, std::int64_t now_ms) {
    if (waiting) {
      const auto read = tdc.drain([&](unsigned, tdc_raw pulse) { take(pulse, now_ms); });
      if (!read) // a pulse may be lost with it; the next one is as good
        std::printf("%5lld ms: %s\n", static_cast<long long>(now_ms), describe(read.error()));
    }
    if (now_ms - heard_ms_ < 3000)
      return;
    // Nothing for 3 s. A converter that is gone looks as if it had no edges, so ask it.
    heard_ms_ = now_ms;
    last_.reset(); // starting it clears its count
    const auto started = tdc.start({.stops = 0b0001});
    std::printf("%5lld ms: %s\n", static_cast<long long>(now_ms),
                started ? "no pulse: is the antenna connected?" : describe(started.error()));
  }

private:
  void take(tdc_raw pulse, std::int64_t now_ms) {
    const std::int64_t seconds = (now_ms - heard_ms_ + 500) / 1000; // more than 1 after a gap
    if (last_ && seconds > 0) {
      const std::int64_t late = late_by(*last_, pulse, seconds);
      if (late > -100'000'000 && late < 100'000'000) // 0.1 ms: beyond it, a stray edge
        std::printf("%5lld ms: %+.1f parts in a billion\n", static_cast<long long>(now_ms),
                    static_cast<double>(late) / 1000 / static_cast<double>(seconds));
    }
    last_ = pulse;
    heard_ms_ = now_ms;
  }

  std::optional<tdc_raw> last_;
  std::int64_t heard_ms_ = 0;
};
```

The oscillator on the bench runs 37.2 parts in a billion fast. It meets a pulse that does
not come, an antenna without a view of the sky, a spark at 11.3 s, and a plug that comes
out at 13.5 s:

<!-- example: examples/sciosense_pps.cpp#world -->
```cpp
oscillator_gauge gauge;
for (int ms = 1; ms <= 17'000; ++ms) { // 17 s, a millisecond a turn
  const int second = ms / 1000;
  const bool heard = second != 3 && (second < 5 || second > 9); // the antenna comes off twice
  if (ms % 1000 == 0 && heard)
    edge_at(123'456'789 + static_cast<std::uint64_t>(second) * 1'000'000'037'200);
  if (ms == 11'300) // a spark
    edge_at(11'300'123'456'789);
  part.absent = ms >= 13'500; // the converter's plug comes out
  gauge.poll(tdc, part.interrupt_low(), ms);
}
```

<!-- output: examples/sciosense_pps.out -->
```text
 2000 ms: +37.2 parts in a billion
 4000 ms: +37.2 parts in a billion
 7000 ms: no pulse: is the antenna connected?
11000 ms: +37.2 parts in a billion
13000 ms: +37.2 parts in a billion
16000 ms: another part answers here, or nothing is connected: check the wiring
```

A real receiver's pulses come some nanoseconds early or late, each of which is a part in a
billion over one second. Over 100 seconds it is a hundredth of that: keep an older pulse as
`from`, and tell `late_by` how many seconds it is back.

To place edges on one long time scale, or to correct the converter's own errors, go on with
`gpsdo`: `tdc.converter()` is the configuration that its `tdc_converter` takes.

## When it goes wrong

`start` and `drain` return a `serial_bus::device_error` instead of a result, and `describe`
puts it into words. `start` writes the settings and reads them back, so it notices a chip
that is missing or half connected. After that, silence has two meanings: the chip gives
the same answer when nothing happened as a wire that hangs loose. A program that expects
edges notices that they stop, and calls `start` again, as the gauge does after 3 s. It has
to: a chip that lost its power for a moment has lost its settings too.

The queues hold 16 edges for each input, 8 or 4 at the higher resolutions. What comes when
one is full is lost, and so are the next two after it was read. `drain` reports the first
in `full`; nobody reports the second.

<!-- example: examples/sciosense_faults.cpp#read -->
```cpp
void read(const char* when, auto& tdc) {
  unsigned edges = 0;
  const auto drained = tdc.drain([&](unsigned, tdc_raw) { ++edges; });
  std::printf("%-15s %u edges", when, edges); // those that came before a failure count too
  if (!drained)
    std::printf(", then: %s", describe(drained.error()));
  else if (drained->full != 0)
    std::printf(", and more may be lost");
  std::puts("");
}
```

After an error, edges that the failed transfer had fetched are lost; those that your
function got before it are good.

## Testing your program

The model is the bench's converter. `stop(input, period, steps)` is an edge, with the
inputs counted from 0, and the other members are what can be wrong with the wiring. The
simulated controller breaks any transfer that you name:

<!-- example: examples/sciosense_faults.cpp#faults -->
```cpp
part.absent = true;
start("not there:", tdc);
part.absent = false;

part.ignore_config_writes = true; // its data input is not connected
start("deaf:", tdc);
part.ignore_config_writes = false;

start("connected:", tdc);
const auto edges = [&](unsigned count) {
  for (unsigned i = 0; i < count; ++i)
    part.stop(0, 100 * i, 0);
};
edges(3);
read("three edges:", tdc);
edges(50);
read("fifty at once:", tdc);

edges(2); // these two are not taken either
read("right after:", tdc);

edges(3);
controller.inject(
    {.transaction = controller.transactions() + 1, .error = vtr::serial_bus::bus_error::timeout});
read("bus trouble:", tdc);

part.absent = true;
edges(3);
read("unplugged:", tdc);
```

<!-- output: examples/sciosense_faults.out -->
```text
not there:      another part answers here, or nothing is connected: check the wiring
deaf:           the device did not keep what was written to it
connected:      it measures
three edges:    3 edges
fifty at once:  16 edges, and more may be lost
right after:    0 edges
bus trouble:    1 edges, then: the transfer did not finish in time: on I2C, a device may hold the clock line
unplugged:      0 edges
```

The time that passes is simulated too: `clock.now_us()` tells it, and nothing waits.

The model says whether your program is right about the data sheet. It knows no noise, no
reference clock and no RSTIDX pin: each edge gets the period and the steps that you give.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The driver is thorough about a chip that is missing, half connected or flooded. It has run
on a model only, not yet on the chip, and what you do with two edges is still arithmetic of
your own.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `return periods * 100'000 + to.stop - from.stop;` breaks 1: every program that measures an
  interval writes this line and the one above it, with the numbers of its own clock.
  Wanted: `tdc.picoseconds(from, to)`.
- `controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});`
  breaks 1: the mode is the driver's to know. Wanted: `as6500::tdc tdc(controller, 0, clock);`.
- `if (now_ms - heard_ms_ < 3000)` breaks 2: a chip that is gone reads as one without edges,
  so the program has to guess by the time. Wanted: `tdc.check()`, which reads the settings
  back.
- Held by the release check: `vtr/sciosense/as6500.hpp config`.
