# skyworks: a clock that you can steer, from an Si5340

One crystal, and a board that needs 10 MHz here and 156.25 MHz there: that is what clock
chips like the Si5340 are for. They forget everything when the power goes, start only in a
strict order with exact waits, and hide a useful trick, a frequency that you can nudge
while it runs, behind divider registers. This library does the order, the waits and the
nudge. When the chip never needs steering, have its plan burnt into it or bought in it, and
no program has to do anything.

| Where it works today | |
|---|---|
| A model of the chip, on a simulated bus | tried: everything on this page |
| An RP2350, the chip of a Raspberry Pi Pico 2 | compiled, not tried |
| Another board | yours to connect: a class with one function, [below](#put-it-on-a-board) |

It is written for the Si5340. Steering needs a chip of grade A or B, the letter after the
number: the dividers of the others take whole numbers only.

## A first program

A clock chip is started, and then trimmed, because the clock on the wall that it drives
gains a second a day.

<!-- example: examples/skyworks_first.cpp -->
```cpp
// A clock chip that starts, and is then trimmed: an Si5340 on a simulated bus, with a model
// of the chip on it.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/skyworks/si534x.hpp>
#include <vtr/skyworks/testing/si5340_model.hpp> // the model: only main needs it

namespace si534x = vtr::skyworks::si534x;

// The program. On a board, `bus` is the chip on your I2C controller and `delay` your timer;
// `plan` is what the chip is to do, `trim` how much faster its first output is to run.
bool start_clock(auto& bus, auto& delay, std::span<const si534x::reg_write> plan, double trim) {
  si534x::synth chip(bus, delay);
  auto done = chip.bring_up(plan).and_then([&](auto) { return chip.enable_outputs(true); });
  if (done) {
    if (auto output = si534x::dco<decltype(chip)>::open(chip, 0, 20e-6)) // at most 20 ppm off
      done = output->set_offset(trim).transform([](double) {});
    else
      done = std::unexpected(output.error());
  }
  if (!done)
    std::printf("the clock chip: %s\n", describe(done.error()));
  return done.has_value();
}

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::skyworks::testing::si5340_model part(clock);
  controller.attach(0x74, part);
  vtr::serial_bus::i2c_device bus(controller, 0x74);

  // Three registers, for the model. A real plan has hundreds, and a program writes it for you.
  constexpr std::array<si534x::reg_write, 3> plan{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3b}}};

  if (start_clock(bus, clock, plan, 0))
    std::printf("%.3f Hz\n", part.frequency());
  if (start_clock(bus, clock, plan, -1.0 / 86'400)) // the clock it drives gains a second a day
    std::printf("%.3f Hz\n", part.frequency());
  part.nak = true;
  start_clock(bus, clock, plan, 0);
}
```

<!-- output: examples/skyworks_first.out -->
```text
10000000.000 Hz
9999884.259 Hz
the clock chip: nobody answers at this address: check the wiring and the address pins
```

`bring_up` returns when the chip has locked, about 0.4 s here, most of it a wait that the
chip asks for. The trim changes the frequency without a gap or a short pulse in the output.
Link `vtr::skyworks` and, for the bench, `vtr::serial-bus`.

The plan is a list of registers and values. Skyworks' program ClockBuilder Pro computes it
from the crystal and the frequencies that you want, and exports it as text, a register and
a value on each line. Those lines become the elements of the array. Leave out what the
export calls preamble and postamble, the lines at its beginning and end: `bring_up` writes
them itself, at the right time, and refuses a list that holds them.

`dco` steers one of the chip's four N dividers, by its number, 0 in the program above.
Which outputs hang on which divider is in the plan. Give a frequency that you want to steer
a divider of its own, and have ClockBuilder Pro make that divider a fractional one.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a board

<!-- example: examples/skyworks_board.cpp#board -->
```cpp
// Brings the Si5340 up. SDA is on GPIO 2 and SCL on GPIO 3, at the chip's fastest, 400 kHz.
bool start_clock(std::span<const si534x::reg_write> plan) {
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb),
                                resets});
  if (!clocks.start(rp::plan_12mhz) || // from the board's 12 MHz crystal
      !rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::i2c1)))
    return false;

  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);
  timer_delay delay{&timer};
  rp::gpio<registers> pins(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::i2c_master controller(registers(rp::base::i2c1), resets, rp::block_reset::i2c1,
                            rp::gpio_i2c_lines(pins, 2, 3), delay, clock_hz, 400'000);
  if (!controller.open())
    return false;

  // From here on, as on the bench.
  vtr::serial_bus::i2c_device bus(controller, si534x::i2c_address(0, 0));
  si534x::synth chip(bus, delay);
  return chip.bring_up(plan) && chip.enable_outputs(true);
}
```

[ti's guide](../ti/USAGE.md#put-it-on-a-board) has the same board with the lines that are
missing here, the delay and the names. The build compiles this for the chip and does not
link it, and it has not run on one yet. For a board that `hal/` does not know, `controller`
is a class with `write_read(address, write, read) noexcept`, which returns a
`serial_bus::bus_result<void>`, and `delay` one with `wait_us(n) noexcept`.

The driver takes it that the bus runs at 3.3 V, and tells the chip so. At 1.8 V, make it
with `si534x::synth chip(bus, delay, {.io_3v3 = false});`.

## Move the edges, not the frequency

Two clocks have the same frequency, but the edges of one come 25 ns after the other's. Run
it a little fast for a moment, and they meet.

<!-- example: examples/skyworks_slide.cpp#slide -->
```cpp
// Makes the output's edges come `seconds` earlier, or later if it is negative; at most 100 ns
// at a time. It runs a tenth of a millionth faster or slower, 10 ms for each nanosecond.
vtr::serial_bus::result<void> slide(auto& output, auto& delay, double seconds) {
  using vtr::serial_bus::device_error;
  if (!(seconds >= -100e-9 && seconds <= 100e-9))
    return std::unexpected(device_error::out_of_range);
  const double before = output.offset(); // it may be trimmed already
  const double step = seconds > 0 ? 1e-7 : -1e-7;
  if (output.resolution() > 1e-9)
    return std::unexpected(device_error::unsupported); // its steps are too coarse for this
  const auto moving = output.set_offset(before + step);
  if (moving)
    delay.wait_us(static_cast<std::uint32_t>(seconds / (*moving - before) * 1e6 + 0.5));

  // Back to its frequency, whatever happened: a write that failed may have been taken too.
  auto back = output.set_offset(before);
  for (int tries = 1; !back && tries < 20; ++tries) {
    delay.wait_us(1000); // each costs 0.1 ns
    back = output.set_offset(before);
  }
  if (!back)
    return std::unexpected(back.error()); // it may be fast or slow still: bring the chip up again
  return moving.transform([](double) {});
}
```

The end matters more than the beginning. When it is lost, the clock runs away, 0.1 ns each
millisecond, so `slide` tries it again and says when it had no success. On the bench the
bus fails three times at that moment, and then for good:

<!-- example: examples/skyworks_slide.cpp#use -->
```cpp
auto output = si534x::dco<decltype(chip)>::open(chip, 0, 1e-6);
if (!output)
  return 1;
// How much earlier the edges come than those of a 10 MHz clock that nobody touched.
const auto gained = [&, start = part.phase_cycles(), from = clock.now_us()] {
  return static_cast<double>(part.phase_cycles() - start -
                             static_cast<long double>(clock.now_us() - from) * 10) *
         100; // ns in a cycle
};
const auto report = [&](const char* what, auto done) {
  std::printf("%-15s %+8.3f ns, %s\n", what, gained(), done ? "done" : describe(done.error()));
};
report("25 ns earlier:", slide(*output, clock, 25e-9));
report("40 ns later:", slide(*output, clock, -40e-9));

// The bus fails when the slide is to end, three times.
controller.inject({.transaction = controller.transactions() + 2,
                   .error = vtr::serial_bus::bus_error::arbitration,
                   .count = 3});
report("15 ns earlier:", slide(*output, clock, 15e-9));

controller.inject({.transaction = controller.transactions() + 2,
                   .error = vtr::serial_bus::bus_error::timeout,
                   .count = 0}); // and now for good
report("a dead bus:", slide(*output, clock, 25e-9));
```

<!-- output: examples/skyworks_slide.out -->
```text
25 ns earlier:   +25.000 ns, done
40 ns later:     -15.000 ns, done
15 ns earlier:    +0.300 ns, done
a dead bus:      +27.200 ns, the transfer did not finish in time: on I2C, a device may hold the clock line
```

The third line is 0.3 ns off for its three failures. After the last one the output runs
fast still. How well the edges land depends on your delay as well: an interrupt of 10 us in
the wait costs a picosecond.

## Start it without stopping the program

`bring_up` waits, for up to a second when something is wrong. Its steps are functions of
their own, so a program with other things to do calls one, goes on, and calls the next when
it is time. This class also looks at the chip ten times a second, and starts it again when
it has to:

<!-- example: examples/skyworks_loop.cpp#keeper -->
```cpp
template <class Chip>
class clock_keeper {
public:
  // Both must outlive the keeper.
  clock_keeper(Chip& chip, std::span<const si534x::reg_write> plan) : chip_(&chip), plan_(plan) {}

  // Once per turn of the loop. A call takes as long as the bus does for its part, and at most
  // 22 ms more when the chip has just got its power.
  void poll(std::uint64_t now_ms) {
    if (now_ms < next_ms_)
      return;
    switch (step_) {
    case step::begin:
      if (go(now_ms, chip_->wait_ready()) && go(now_ms, chip_->select_io_3v3()) &&
          go(now_ms, chip_->identify()) && go(now_ms, chip_->preamble()))
        then(step::load, now_ms + 330); // the chip needs 300 ms, and the start took up to 22
      break;
    case step::load:
      if (go(now_ms, chip_->write_registers(plan_)) && go(now_ms, chip_->postamble()))
        then(step::lock, now_ms + 10);
      lock_by_ms_ = now_ms + 500;
      break;
    case step::lock:
    case step::run:
      watch(now_ms);
      break;
    }
  }
  [[nodiscard]] bool running() const { return step_ == step::run; }

private:
  enum class step : std::uint8_t { begin, load, lock, run };

  void then(step next, std::uint64_t at_ms) {
    step_ = next;
    next_ms_ = at_ms;
  }
  // Whether a step was done; if not, all of them again in a second.
  bool go(std::uint64_t now_ms, const auto& done) {
    if (!done) {
      std::printf("%5llu ms: %s\n", static_cast<unsigned long long>(now_ms),
                  describe(done.error()));
      then(step::begin, now_ms + 1000);
    }
    return done.has_value();
  }
  void watch(std::uint64_t now_ms) {
    const step now = step_;
    const auto status = chip_->read_status();
    if (!go(now_ms, status)) {
      then(now, now_ms + 1000); // the bus failed, not the clock: it may run on, so look again
      return;
    }
    if (now == step::lock && !status->locked() && now_ms < lock_by_ms_) {
      then(step::lock, now_ms + 10);
      return;
    }
    // The sticky flags stay up when it was unlocked between two looks, or without power.
    constexpr auto unlocked = si534x::status_bit::sysincal | si534x::status_bit::lol;
    if (!status->locked() || (now == step::run && (status->sticky & unlocked) != 0)) {
      std::printf("%5llu ms: not locked, so from the beginning\n",
                  static_cast<unsigned long long>(now_ms));
      then(step::begin, now_ms + 1);
      return;
    }
    if (now == step::lock) {
      if (!go(now_ms, chip_->clear_sticky()) || !go(now_ms, chip_->enable_outputs(true)))
        return;
      std::printf("%5llu ms: the clock runs\n", static_cast<unsigned long long>(now_ms));
    }
    then(step::run, now_ms + 100); // and look again
  }

  Chip* chip_;
  std::span<const si534x::reg_write> plan_;
  step step_ = step::begin;
  std::uint64_t next_ms_ = 0;
  std::uint64_t lock_by_ms_ = 0; // when it is too late to lock
};
```

The bench takes the power away for a moment after 2 s, and pulls the bus's connector from 4 s
to 5.5 s:

<!-- example: examples/skyworks_loop.cpp#world -->
```cpp
si534x::synth chip(bus, clock);
clock_keeper keeper(chip, plan);
int turns = 0;
while (clock.now_us() < 8'000'000) { // 8 s
  keeper.poll(clock.now_us() / 1000);
  ++turns; // the program's own work, a millisecond of it
  clock.advance(1000);
  if (turns == 2000)
    part.power_on();                        // the power was gone for a moment
  part.nak = turns >= 4000 && turns < 5500; // a loose connector
}
std::printf("%d turns of the loop, and the clock %s\n", turns,
            keeper.running() ? "runs" : "does not run");
```

<!-- output: examples/skyworks_loop.out -->
```text
  430 ms: the clock runs
 2030 ms: not locked, so from the beginning
 2461 ms: the clock runs
 4061 ms: nobody answers at this address: check the wiring and the address pins
 5061 ms: nobody answers at this address: check the wiring and the address pins
7988 turns of the loop, and the clock runs
```

The clock ran on while the bus was away, so nothing was started again. The step with the
plan is the longest: 400 registers take about 30 ms at 400 kHz.

If you steer as well, make the `dco` again after each start. It keeps the divider that it
found, and it cannot tell that the chip lost its power: a `set_offset` then reports success
and does nothing.

## When it goes wrong

Every call returns its result or a `serial_bus::device_error`, which `describe` puts into
words. No wait is without an end:

<!-- example: examples/skyworks_faults.cpp#faults -->
```cpp
const auto start = [&](const char* when, std::span<const si534x::reg_write> list) {
  part.power_on();
  si534x::synth chip(bus, clock);
  const auto from = clock.now_us();
  const auto found = chip.bring_up(list);
  std::printf("%-12s %s (%llu ms)\n", when, found ? "the clock runs" : describe(found.error()),
              static_cast<unsigned long long>((clock.now_us() - from) / 1000));
};
start("healthy:", plan);

part.nak = true;
start("not there:", plan);
part.nak = false;

part.never_ready = true;
start("not ready:", plan);
part.never_ready = false;

part.never_locks = true; // no crystal, or a plan for another one
start("no lock:", plan);
part.never_locks = false;

const std::array<si534x::reg_write, 2> whole{{{0x0b24, 0xc0}, {0x0112, 0x06}}};
start("wrong plan:", whole); // the export's preamble is still in it
```

<!-- output: examples/skyworks_faults.out -->
```text
healthy:     the clock runs (412 ms)
not there:   nobody answers at this address: check the wiring and the address pins (0 ms)
not ready:   the device did not get ready in time (22 ms)
no lock:     the device did not get ready in time (814 ms)
wrong plan:  the device does not accept this value (0 ms)
```

"Did not get ready" has two causes, which the time tells apart: at once, the chip itself
does not start; after most of a second, it started and did not lock, for want of a crystal,
or because the plan is for another one. Calling `bring_up` again is right after any of these
errors, and it interrupts the outputs.

When `set_offset` fails, the output has the old frequency or the new one, and
`output->known()` is false until a call succeeds.

## Testing your program

The model is on the bench in all of these programs. `frequency()` and `phase_cycles()` are
what an instrument on its first output would show, `power_on()` takes the power away for a
moment, and `nak`, `never_ready` and `never_locks` are what can be wrong. Time is simulated:
the 8 s of the loop above take none.

It counts what the chip would not forgive, too: `body_early` and `out_of_order` are 0 when
your steps came in the right order and not too soon.

The model has a plan of its own, 10 MHz, whatever list you give it. That the frequencies are
those that you wanted, only the chip can show.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The driver knows the chip's order and never leaves a half-written divider behind. It has run
on a model only, not yet on the chip, and a plan has to be made into C++ by hand.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `if (auto output = si534x::dco<decltype(chip)>::open(chip, 0, 20e-6)) // at most 20 ppm off`
  breaks 1: the type is spelled out, and it is `chip` twice. Wanted: `chip.dco(0, 20e-6)`.
- `done = output->set_offset(trim).transform([](double) {});` breaks 1: the offset that was
  set is a result that most programs drop. Wanted: `output->offset()` for it.
- "the program holds the plan as a list of registers" breaks 4: hundreds of lines are changed
  by hand or by a script. Wanted: `chip.bring_up(si534x::clockbuilder(text))`.
- `then(step::load, now_ms + 330); // the chip needs 300 ms, and the start took up to 22`
  breaks 4: the order and the waits, which the driver knows, are the program's again as soon
  as it cannot stop. Wanted: `chip.poll(now)`.
- `const double step = seconds > 0 ? 1e-7 : -1e-7;` breaks 4: a phase is moved by hand.
  Wanted: `output->slide(25e-9)`.
