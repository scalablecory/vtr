# sciosense: picoseconds between two edges, with an AS6500

Light needs 6.7 picoseconds to go a millimetre there and back. A microcontroller's timer
counts in steps of some nanoseconds, which is a metre of that. ScioSense's AS6500 is a
stopwatch for what lies between: four inputs, and for each edge a time in steps of 1 ps.
This library sets the chip up, checks that it took its settings, and hands you the edges.
When some tens of nanoseconds are enough, a timer of your microcontroller does it without
another chip.

| Where it works today | |
|---|---|
| A model of the chip, on a simulated bus | tried: the programs whose output is shown here |
| An RP2350, the chip of a Raspberry Pi Pico 2 | compiled, not tried |
| Another board | yours to connect: two small classes, [below](#put-it-on-a-board) |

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
  // The inputs STOP1 and STOP2, a bit for each, and not the pin RSTIDX, which nothing drives.
  if (const auto started = tdc.start({.stops = 0b0011, .rstidx_pin = false}); !started) {
    std::puts(describe(started.error()));
    return 1;
  }

  // The laser, and what stands in its way: a step of the converter is 0.15 mm.
  std::uint32_t period = 0;
  const auto aim = [&](const char* at, double metres) {
    const auto fire = [&] {
      period += 1000;
      part.stop(0, period, 40'000); // an edge on STOP1: the model counts the inputs from 0
      const auto back = 40'000 + static_cast<std::uint32_t>(metres / 149.896'229e-6 + 0.5);
      if (metres > 0)
        part.stop(1, period + back / 100'000, back % 100'000);
    };
    if (const auto away = distance(tdc, clock, fire))
      std::printf("%-15s %9.4f m\n", at, *away);
    else
      std::printf("%-15s %s\n", at, away.error());
  };
  aim("a wall", 12.345);
  aim("1 mm further", 12.346);
  aim("a church", 853.2);
  aim("the sky", 0);
  part.absent = true;
  aim("a loose wire", 12.345);
  part.absent = false;
  part.miso_stuck_low = true; // the converter's data output touches ground
  aim("a short circuit", 12.345);
}
```

<!-- output: examples/sciosense_range.out -->
```text
a wall            12.3450 m
1 mm further      12.3461 m
a church         853.2000 m
the sky         no echo
a loose wire    the converter did not see the pulse leave
a short circuit another part answers here, or nothing is connected: check the wiring
```

`distance` is the program itself. It has a header of its own, because the board below uses
it too. Its includes are `vtr/sciosense/as6500.hpp`, the driver, and
`vtr/gpsdo/capture.hpp`, which has the type of an edge:

<!-- example: examples/sciosense_range.hpp#distance -->
```cpp
using vtr::gpsdo::tdc_raw; // an edge: `refid`, a period of the 10 MHz clock, and `stop` in it

// From one edge to a later one, in picoseconds. The converter cuts each period of its clock
// into 100,000 steps. The driver takes its count of periods as 24 bits: 1.7 s, then from 0.
inline std::int64_t picoseconds(tdc_raw from, tdc_raw to) {
  const std::int64_t periods = (to.refid - from.refid) & 0xff'ffff;
  return periods * 100'000 + to.stop - from.stop;
}

// The way to the first echo in metres, or why there is none. `fire` sends the pulse.
std::expected<double, const char*> distance(auto& tdc, auto& delay, auto fire) {
  constexpr std::int64_t longest = 10'000'000;                        // ps, there and back: 1.5 km
  constexpr double metres_per_picosecond = 299'792'458.0 / 2 * 1e-12; // light, one way of two
  constexpr const char* flooded = "too many edges: stray light, or noise on an input";

  // Edges that came since the last shot do not belong to this one.
  const auto emptied = tdc.drain([](unsigned, tdc_raw) {});
  if (!emptied)
    return std::unexpected(describe(emptied.error()));
  if (emptied->full != 0)
    return std::unexpected(flooded);

  fire();
  delay.wait_us(20);

  std::optional<tdc_raw> left;
  std::optional<double> metres;
  const auto read = tdc.drain([&](unsigned input, tdc_raw edge) { // the first of STOP1 comes first
    if (input == 1 && !left) {
      left = edge;
    } else if (input == 2 && left && !metres) {
      const std::int64_t flight = picoseconds(*left, edge);
      if (flight >= 0 && flight <= longest) // or it came before the pulse
        metres = static_cast<double>(flight) * metres_per_picosecond;
    }
  });
  if (!read)
    return std::unexpected(describe(read.error()));
  if (read->full != 0)
    return std::unexpected(flooded);
  if (!left)
    return std::unexpected("the converter did not see the pulse leave");
  if (!metres)
    return std::unexpected("no echo");
  return *metres;
}
```

`drain` empties the chip's queues into the function that you give it. It goes round the
inputs, one edge from each, until all are empty: each input's edges come in their order,
but an edge of STOP2 can come before an earlier one of STOP1. Compare their times, as
here. Your function must not throw, and must not call the same driver.

An echo that comes after its shot was read is thrown away by the next shot, if it is there
by then. So leave a pause between two shots, longer than the farthest echo takes: one that
comes just after the next pulse looks like something near.

Link `vtr::sciosense`, `vtr::gpsdo` and, for the bench, `vtr::serial-bus`.

The steps are fine; the chip's noise is not as small. Its data sheet gives 20 ps for a
single measurement, some millimetres here, so measure often and take the mean. The mean
does not remove what is always the same: one input can be 100 ps later than another, 15 mm
here, so measure a known distance once and subtract the difference. A setting halves the
noise, `.high_resolution = as6500::resolution::x4` in `start`. It wants a clock of at most
10 MHz, and its queues hold 4 edges in the place of 16.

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
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb), resets,
                                registers(rp::base::rosc)});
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
  // The pull-up on the data output makes a loose wire read as no edges, not as wrong ones.
  if (!pins.output(14, false) || !selects.open() ||
      !pins.configure(8, rp::function::spi, {.pull_mode = rp::pull::up}) ||
      !pins.configure(10, rp::function::spi) || !pins.configure(11, rp::function::spi))
    return false;
  rp::spi_master controller(registers(rp::base::spi1), resets, rp::block_reset::spi1, selects,
                            clock_hz);
  if (!controller.open())
    return false;

  vtr::serial_bus::spi_device bus(
      controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});
  as6500::tdc tdc(bus, delay);
  constexpr as6500::config setup{.stops = 0b0011, .rstidx_pin = false};
  if (!tdc.start(setup))
    return false;
  while (true) {
    const auto away = distance(tdc, delay, [&] {
      pins.write(14, true);
      delay.wait_us(1);
      pins.write(14, false);
    });
    show(away);
    if (!away) // it may have lost its power for a moment, and its settings with it
      if (const auto again = tdc.start(setup); !again)
        show(std::unexpected(describe(again.error())));
    delay.wait_us(100'000);
  }
}
```

The build compiles this for the chip and does not link it: an image also needs start-up
code and a memory map, and this has not run on a chip yet. For one that `hal/` does not
know, write two classes. `controller` has `transfer(config, write, read) noexcept`, which
returns a `serial_bus::bus_result<void>`: it pulls the select low, sends `write`, then
receives `read`, and lets go of the select. `delay` has `wait_us(n) noexcept`.

What the wires need:

- **REFCLK**: a clock, 2 to 12.5 MHz. All times are as good as it is. The numbers on this
  page are for 10 MHz. For another frequency, set `.divisions` to its period in
  picoseconds and use that in the place of 100,000, and in the next program its periods in
  a second in the place of 10,000,000. The period has to be a whole number of picoseconds,
  or the rounding is an error of its own.
- **STOP1 to STOP4**: `.stops` has a bit for each, the lowest for STOP1. Turn off those
  that are not connected. Which edge counts, the levels and the shortest pulse are in the
  chip's data sheet; a 3.3 V output does not always reach its high level.
- **RSTIDX** starts the count of periods again. It is on unless you turn it off, as here.
  When it is on, something has to drive it.
- **The data output** wants a pull-up, as here. [When it goes wrong](#when-it-goes-wrong)
  says why.

A second converter shares the bus: `gpio_chip_selects<registers, 2>` with a pin for each,
a second `spi_device` with `.chip_select = 1`, and a `tdc` on it. Times of one can be
compared with times of the other only when both have the same REFCLK and are reset
together through RSTIDX.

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
  static constexpr as6500::config setup{.stops = 0b0001, .rstidx_pin = false}; // STOP1 alone

  explicit oscillator_gauge(std::int64_t now_ms) : heard_ms_(now_ms) {}

  // One turn of the program's loop. `waiting`: the converter's INTERRUPT pin is low.
  void poll(auto& tdc, bool waiting, std::int64_t now_ms) {
    if (waiting) {
      const auto read = tdc.drain([&](unsigned, tdc_raw edge) { take(edge, now_ms); });
      if (!read) // a pulse may be lost with it; the next one is as good
        say(now_ms, describe(read.error()));
    }
    if (now_ms - heard_ms_ < 3000)
      return;
    // No pulse for 3 s. A converter that is gone looks as if it had no edges: start it again.
    const auto started = tdc.start(setup);
    say(now_ms, !started      ? describe(started.error())
                : strays_ > 0 ? "edges, but none a second after another: noise, or a bad clock"
                              : "no pulse: check the antenna, the converter's clock and INTERRUPT");
    last_.reset(); // starting it cleared its count of periods
    heard_ms_ = now_ms;
    strays_ = 0;
  }

private:
  static void say(std::int64_t now_ms, const char* what) {
    std::printf("%5lld ms: %s\n", static_cast<long long>(now_ms), what);
  }
  void take(tdc_raw edge, std::int64_t now_ms) {
    if (last_) {
      const std::int64_t seconds = (now_ms - heard_ms_ + 500) / 1000; // more than 1 after a gap
      const std::int64_t late = seconds > 0 ? late_by(*last_, edge, seconds) / seconds : 0;
      if (seconds == 0 || late < -100'000'000 || late > 100'000'000) { // over 0.1 ms a second
        ++strays_;
        return;
      }
      std::printf("%5lld ms: %+.1f parts in a billion\n", static_cast<long long>(now_ms),
                  static_cast<double>(late) / 1000);
    }
    last_ = edge;
    heard_ms_ = now_ms;
    strays_ = 0;
  }

  std::optional<tdc_raw> last_; // the last pulse, and when it came
  std::int64_t heard_ms_;
  unsigned strays_ = 0; // edges since then that are no pulses
};
```

The oscillator on the bench runs 37.2 parts in a billion fast. One pulse does not come,
then the antenna loses its view of the sky; there is a spark at 11.3 s, only sparks from
14 s on, and a plug that comes out at 17.5 s:

<!-- example: examples/sciosense_pps.cpp#world -->
```cpp
oscillator_gauge gauge(0);
for (int ms = 1; ms <= 21'000; ++ms) { // 21 s, a millisecond a turn
  const int second = ms / 1000;
  const bool heard = second != 3 && (second < 5 || second > 9); // the antenna comes off twice
  if (ms % 1000 == 0 && heard && second < 14)
    edge_at(123'456'789 + static_cast<std::uint64_t>(second) * 1'000'000'037'200);
  if (ms == 11'300 || (second >= 14 && ms % 700 == 50)) // a spark, and later many
    edge_at(static_cast<std::uint64_t>(ms) * 1'000'000'000 + 123'456'789);
  part.absent = ms >= 17'500; // the converter's plug comes out
  gauge.poll(tdc, part.interrupt_low(), ms);
}
```

<!-- output: examples/sciosense_pps.out -->
```text
 2000 ms: +37.2 parts in a billion
 4000 ms: +37.2 parts in a billion
 7000 ms: no pulse: check the antenna, the converter's clock and INTERRUPT
11000 ms: +37.2 parts in a billion
12000 ms: +37.2 parts in a billion
13000 ms: +37.2 parts in a billion
16000 ms: edges, but none a second after another: noise, or a bad clock
19150 ms: another part answers here, or nothing is connected: check the wiring
```

An oscillator that is more than 100 parts in a million off counts as "a bad clock" here.
The limit is what tells a pulse from a spark, so widen it if yours is worse.

A real receiver's pulses come some nanoseconds early or late, each of which is a part in a
billion over one second. Over 100 seconds it is a hundredth of that: keep an older pulse
as `from`, and tell `late_by` how many seconds it is back. Your program's own clock has to
know that number to half a second, and a pulse from before a `start` is of no use: the
count of periods began again.

That count is 24 bits wide for the driver, 1.7 s. The data sheet disagrees with itself
about it, and nobody has measured it yet. If your chip counts to less, this gauge says
"bad clock" about a good one: set `.refid_bits`, and use the same width in the two
functions above.

To place edges on one long time scale, or to correct the converter's own errors, go on
with [gpsdo](../../libraries/time/gpsdo/README.md): `tdc.converter()` begins the
configuration of its `tdc_converter`.

## When it goes wrong

`start`, `drain` and `check` return a `serial_bus::device_error` instead of a result, and
`describe` puts it into words. `start` writes the settings and reads them back. That
proves the four wires of the bus, and nothing else: a clock that is missing, or a loose
wire at an input or at INTERRUPT, looks like no edges.

After `start`, silence says little. With a pull-up on the data line, a wire that comes
loose reads as no edges, and so does a chip that lost its power for a moment, and its
settings with it. A program that expects edges and hears none asks with `tdc.check()`,
which reads the settings back and takes no edge. `restarted` means that they are gone:
call `start` again. Or call `start` at once, as both programs above do. That also clears
the count of periods, so no edge from before it can be compared with one after it.

A data line that is held low, by a short circuit for example, is an error of `drain`. The
chip has no other sign for it than four edges at period 0 and step 0 at once.

The queues hold 16 edges for each input, 8 or 4 at the higher resolutions. What comes when
one is full is lost, and so are the next two after it was read. `drain` returns a report,
in which `full` has a bit for each input whose queue was full, the lowest for STOP1.
Nobody reports the two that are lost after it.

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

After an error, take it that edges were lost: those that the failed transfer had fetched
are gone. Those that your function got before it are good, and the others still wait for
the next `drain`.

## Testing your program

The model is the bench's converter. `stop(input, period, steps)` is an edge, and it counts
the inputs from 0, where `drain` counts them from 1. `absent`, `ignore_config_writes` and
`miso_stuck_low` are faults of the wiring, and `power_on()` takes the power away for a
moment. The simulated controller breaks the transfer that you name, one fault at a time:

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

edges(3); // the second is lost: the transfer that fetches it fails after its last byte
controller.inject({.transaction = controller.transactions() + 1,
                   .at_byte = 25,
                   .error = vtr::serial_bus::bus_error::timeout});
read("bus trouble:", tdc);
read("once more:", tdc);

part.power_on(); // its power was gone for a moment
edges(3);
read("power back:", tdc); // an input without edges looks the same, so ask:
const auto still = tdc.check();
std::printf("%-15s %s\n", "asked:", still ? "it measures" : describe(still.error()));

start("started again:", tdc);
part.miso_stuck_low = true; // its data output touches ground
read("short circuit:", tdc);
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
once more:      1 edges
power back:     0 edges
asked:          the device lost its settings: start it again
started again:  it measures
short circuit:  0 edges, then: another part answers here, or nothing is connected: check the wiring
```

The time that passes is simulated too: `clock.now_us()` tells it, and nothing waits.

The model answers a wrong program as well, and counts what the chip would not forgive:
`wrong_mode`, `early` and `bad_opcode` have to be 0 at the end of your test. It knows no
noise, no reference clock and no RSTIDX pin: each edge gets the period and the steps that
you give.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The driver finds a chip that is missing, does not take its settings or has lost them, and
says when a queue was full. It has run on a model only, not yet on the chip, and what you
do with two edges is still arithmetic of your own.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `return periods * 100'000 + to.stop - from.stop;` breaks 1: every program that measures
  an interval writes this line and the one above it, with the numbers of its own clock.
  Wanted: `tdc.picoseconds(from, to)`.
- `controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});`
  breaks 1: the mode is the driver's to know. Wanted:
  `as6500::tdc tdc(controller, 0, clock);`.
- Held by the release check: `vtr/sciosense/as6500.hpp config`.
