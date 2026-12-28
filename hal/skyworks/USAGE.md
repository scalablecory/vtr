# skyworks: a clock that you can steer, from an Si5340

One crystal, and a board that needs 10 MHz here and 156.25 MHz there: that is what clock
chips like the Si5340 are for. They forget everything when the power goes, start only in a
strict order with exact waits, and hide a useful trick, a frequency that you can nudge
while it runs, behind divider registers. This library does the order, the waits and the
nudge. When the chip never needs steering, have its plan burnt into it or bought in it,
and no program has to do anything. When you need one frequency and a nudge, a crystal
oscillator with a control voltage and a DAC is simpler.

| Where it works today | |
|---|---|
| A model of the chip, on a simulated bus | tried: the programs whose output is shown here |
| An RP2350, the chip of a Raspberry Pi Pico 2 | compiled, not tried |
| Another board | yours to connect: two small classes, [below](#put-it-on-a-board) |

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

// Starts the chip and turns its outputs on. `plan` is what the chip is to do.
bool start_clock(auto& chip, std::span<const si534x::reg_write> plan) {
  const auto done = chip.bring_up(plan).and_then([&](auto) { return chip.enable_outputs(true); });
  if (!done)
    std::printf("the clock chip: %s\n", describe(done.error()));
  return done.has_value();
}

int main() {
  // The bench: a clock, an I2C controller, and the chip at its address.
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::skyworks::testing::si5340_model part(clock);
  controller.attach(0x74, part);

  // From here on, as on a board, but for the plan: these three registers are for the model. A
  // real plan has hundreds, and a program writes it for you.
  constexpr std::array<si534x::reg_write, 3> plan{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3b}}};
  vtr::serial_bus::i2c_device bus(controller, 0x74);
  si534x::synth chip(bus, clock);
  if (!start_clock(chip, plan))
    return 1;
  std::printf("%.3f Hz\n", part.frequency());

  // Divider 0, up to 20 ppm faster or slower than it runs now. Open it once, after the start.
  auto output = si534x::dco<decltype(chip)>::open(chip, 0, 20e-6);
  if (!output)
    return 1;
  if (const auto trimmed = output->set_offset(-1.0 / 86'400)) // the clock gains a second a day
    std::printf("%.3f Hz, %+.3f ppm\n", part.frequency(), *trimmed * 1e6);

  part.nak = true; // nobody answers
  start_clock(chip, plan);
}
```

<!-- output: examples/skyworks_first.out -->
```text
10000000.000 Hz
9999884.259 Hz, -11.574 ppm
the clock chip: nobody answers at this address: check the wiring and the address pins
```

`bring_up` returns when the chip has locked, about 0.4 s here, most of it a wait that the
chip asks for. After a power failure or an error, call it again. It stops the outputs for
that time, so don't call it for a new trim: `set_offset` changes the frequency without a
gap or a short pulse. Link `vtr::skyworks` and, for the bench, `vtr::serial-bus`.

The plan is a list of registers and values. Skyworks' program ClockBuilder Pro computes it
from the crystal and the frequencies that you want, and exports it as text, a register and
a value on each line. Choose 3.3 V for its I/O voltage. Those lines become the elements of
the array. Leave out what the export calls preamble and postamble, the lines at its
beginning and end: `bring_up` writes them itself, at the right time. It refuses a list
with their first two registers, 0x0B24 and 0x0B25, or with a reset, and does not notice
their other lines.

`dco` steers one of the chip's four N dividers, by its number, 0 in the program above.
Which outputs hang on which divider is in the plan. Give a frequency that you want to
steer a divider of its own, and have ClockBuilder Pro make that divider a fractional one.
The steps of another can be so coarse that the nearest one is no change at all:
`set_offset` returns the offset that it did set, so look at it, or at `resolution()`
before.

Offsets count from the frequency that the divider had when you opened the `dco`, not from
the last offset. So open it once, after `bring_up` with a plan that holds that divider,
and keep it; `chip` has to live as long and stay where it is. A `dco` opened on a clock
that is trimmed already takes the trimmed frequency for the right one, and the next trim
comes on top.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a board

<!-- example: examples/skyworks_board.cpp#board -->
```cpp
// Brings the Si5340 up. SDA is on GPIO 2 and SCL on GPIO 3, at the chip's fastest, 400 kHz.
bool start_clock(std::span<const si534x::reg_write> plan) {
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
missing here, the delay and the names. To steer as well, keep `controller`, `bus`, `delay`
and `chip` for as long as you do. The build compiles this for the chip and does not link
it, and it has not run on one yet.

The board has to have pull-ups of 1 to 4.7 kohm on SDA and SCL, and two of the chip's pins
right: RSTb high, and OEb low. With OEb high the outputs stay off, and `enable_outputs`
reports success all the same.

For a board that `hal/` does not know, write two classes:

- `controller` has `write_read(address, write, read) noexcept`, which returns a
  `serial_bus::bus_result<void>`. Either half can be empty, and `write` can be 33 bytes.
  It has to end by itself when a device holds a wire low.
- `delay` has `wait_us(n) noexcept`, which waits at least as long, up to 300,000 in one
  call.

The driver takes it that the bus runs at 3.3 V, and tells the chip so. At 1.8 V, make it
with `si534x::synth chip(bus, delay, {.io_3v3 = false});`, and see that the plan has 0 in
register 0x0943: a chip that expects 3.3 V does not hear a bus of 1.8 V any more.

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
  if (!output.known()) // the last slide did not end: call set_offset with your trim first
    return std::unexpected(device_error::sequence);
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
    return std::unexpected(back.error()); // it may be fast or slow still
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

// The bus fails when the slide is to end, three times. Its start takes 8 transfers.
controller.inject({.transaction = controller.transactions() + 8,
                   .error = vtr::serial_bus::bus_error::arbitration,
                   .count = 3});
report("15 ns earlier:", slide(*output, clock, 15e-9));

controller.inject({.transaction = controller.transactions() + 8,
                   .error = vtr::serial_bus::bus_error::timeout,
                   .count = 0}); // and now for good
report("a dead bus:", slide(*output, clock, 25e-9));

controller.clear(); // the bus works again
report("and again:", slide(*output, clock, 25e-9));
report("the trim:", output->set_offset(0)); // 0 here: this output has none
report("20 ns later:", slide(*output, clock, -20e-9));
```

<!-- output: examples/skyworks_slide.out -->
```text
25 ns earlier:   +25.000 ns, done
40 ns later:     -15.000 ns, done
15 ns earlier:    +0.300 ns, done
a dead bus:      +27.200 ns, the transfer did not finish in time: on I2C, a device may hold the clock line
and again:       +27.200 ns, the device needs another step before this one
the trim:        +27.200 ns, done
20 ns later:      +7.200 ns, done
```

The third line is 0.3 ns off for its three failures. After "a dead bus" the output runs
fast still, and `output.known()` is false. A second slide would take the fast frequency
for the right one, so `slide` refuses until `set_offset` has set your trim again.

On the bench a transfer takes no time. On a board, a slide is longer by about the time of
one `set_offset`, 0.6 ms at 400 kHz, which is 60 ps, and each failure costs as long as your
controller takes to give up. An interrupt of 10 us in the wait costs a picosecond.

## Start it without stopping the program

`bring_up` waits, for a second or more when something is wrong. Its steps are functions of
their own, so a program with other things to do calls one, goes on, and calls the next
when it is time. This class also looks at the chip ten times a second. When the chip lost
its lock or its power since the last look, it starts it again:

<!-- example: examples/skyworks_loop.cpp#keeper -->
```cpp
template <class Chip>
class clock_keeper {
public:
  // Both must outlive the keeper.
  clock_keeper(Chip& chip, std::span<const si534x::reg_write> plan) : chip_(&chip), plan_(plan) {}

  // Once per turn of the loop. True when the chip has just been started: its trim is gone. A
  // call takes as long as the bus does for its part, and at most 20 ms more when the chip has
  // just got its power.
  bool poll(std::uint64_t now_ms) {
    if (now_ms < next_ms_)
      return false;
    const bool ran = running();
    switch (step_) {
    case step::begin: // at 1.8 V, without select_io_3v3
      if (go(now_ms, chip_->wait_ready()) && go(now_ms, chip_->select_io_3v3()) &&
          go(now_ms, chip_->identify()) && go(now_ms, chip_->preamble()))
        then(step::load, now_ms + 400); // the chip needs 300 ms from the end of the preamble
      break;
    case step::load:
      lock_by_ms_ = now_ms + 500;
      if (go(now_ms, chip_->write_registers(plan_)) && go(now_ms, chip_->postamble()))
        then(step::lock, now_ms + 10);
      break;
    case step::lock:
    case step::run:
      watch(now_ms);
      break;
    }
    return running() && !ran;
  }
  // Whether it ran when it last answered.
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
    // A chip that has just got its power back must not be asked anything else before this.
    const auto status = chip_->wait_ready().and_then([&] { return chip_->read_status(); });
    if (!go(now_ms, status)) {
      then(now, now_ms + 1000); // the bus failed, and the clock may run on, so look again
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

The bench takes the power away for a moment after 2 s, and pulls the bus's connector from
4 s to 5.5 s. The clock is to run 5 parts in a million fast, so the program sets that
after each start:

<!-- example: examples/skyworks_loop.cpp#world -->
```cpp
constexpr std::array<si534x::reg_write, 3> plan{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3b}}};
static_assert(si534x::list_writable(plan, {})); // a plan that is refused does not compile
si534x::synth chip(bus, clock);
clock_keeper keeper(chip, plan);
int turns = 0;
while (clock.now_us() < 8'000'000) { // 8 s
  if (keeper.poll(clock.now_us() / 1000)) {
    const auto trimmed =
        si534x::dco<decltype(chip)>::open(chip, 0, 20e-6).and_then([](auto output) {
          return output.set_offset(5e-6);
        });
    std::printf("          %s\n", trimmed ? "trimmed" : describe(trimmed.error()));
  }
  ++turns; // the program's own work, a millisecond of it
  clock.advance(1000);
  if (turns == 2000)
    part.power_on();                        // the power was gone for a moment
  part.nak = turns >= 4000 && turns < 5500; // a loose connector
}
std::printf("%d turns of the loop, and %.0f Hz\n", turns, part.frequency());
```

<!-- output: examples/skyworks_loop.out -->
```text
  500 ms: the clock runs
          trimmed
 2100 ms: not locked, so from the beginning
 2601 ms: the clock runs
          trimmed
 4101 ms: nobody answers at this address: check the wiring and the address pins
 5101 ms: nobody answers at this address: check the wiring and the address pins
7988 turns of the loop, and 10000050 Hz
```

What the keeper cannot see:

- **A chip that does not answer.** On the bench the clock ran on while the bus was away. A
  chip without power looks the same, and `running()` stays true. If your program has to
  know, count the looks that failed.
- **A lost supply, until the next look.** For up to 100 ms `running()` stays true. A
  `set_offset` in that time looks for itself and gives `restarted`.
- **A lost supply between two steps of a start.** The chip then gets the plan without what
  has to come before it. It may lock all the same.
- **A lock that was lost for a moment and is back.** The flags look like those after a
  loss of power, so the chip is started again, and the outputs stop for half a second.

The step with the plan is the longest: 400 registers take about 30 ms at 400 kHz.

## When it goes wrong

Every call returns its result or a `serial_bus::device_error`, which `describe` puts into
words. No wait of the driver is without an end:

<!-- example: examples/skyworks_faults.cpp#faults -->
```cpp
const auto start = [&](const char* when, std::span<const si534x::reg_write> list) {
  part.power_on();
  si534x::synth chip(bus, clock);
  const auto from = clock.now_us();
  const auto found = chip.bring_up(list);
  std::printf("%-12s %s (%llu ms)\n", when, found ? "it has locked" : describe(found.error()),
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
healthy:     it has locked (412 ms)
not there:   nobody answers at this address: check the wiring and the address pins (0 ms)
not ready:   the device did not get ready in time (20 ms)
no lock:     the device did not get ready in time (812 ms)
wrong plan:  the device does not accept this value (0 ms)
```

"Did not get ready" has two causes, which the time tells apart: at once, the chip itself
does not start; after most of a second, it started and did not lock, for want of a
crystal, or because the plan is for another one. After an error of the bus, or one of
these, call `bring_up` again. A plan that is refused stays refused, and nothing was sent.
The program of the loop above has the compiler check it, with `list_writable`.

When `set_offset` fails on the bus, the output has the old frequency or the new one, and
`output->known()` is false until a call succeeds. `offset()` is still the last one that
was confirmed. Call `set_offset` again with the trim that you want, on the same `dco`: one
that is opened now may take a divider that was half written for the right one.

A chip that lost its power for a moment has forgotten the plan, and answers all the same.
`set_offset` looks for that before it writes, and so does `dco::open`:

<!-- example: examples/skyworks_power.cpp#power -->
```cpp
const auto trim = [&](const char* when, double offset) {
  const auto done = output->set_offset(offset);
  std::printf("%-12s %s\n", when, done ? "done" : describe(done.error()));
  return done.has_value();
};
trim("running:", 5e-6);

part.power_on(); // the bench: its power was gone for a moment
clock.wait_us(20'000);
if (!trim("power back:", 5e-6) && chip.bring_up(plan) && chip.enable_outputs(true))
  trim("again:", 5e-6);
```

<!-- output: examples/skyworks_power.out -->
```text
running:     done
power back:  the device lost its settings: start it again
again:       done
```

The outputs are off until `enable_outputs`, and the trim is gone. A program that trims once
an hour hears of it after an hour: call `chip.check_running()` more often, which is the
look alone. When you take the steps of the start one by one, call `clear_sticky` after the
last. The chip notes each start in flags that only this clears, and with them up every
look says `restarted`.

## Testing your program

The model is on the bench in all of these programs. `power_on()` takes the power away for
a moment, and `nak`, `never_ready` and `never_locks` are what can be wrong. Time is
simulated: the 8 s of the loop above take none.

`frequency()` and `phase_cycles()` are what divider 0 makes for the first output, whether
or not that output is on and the chip has locked. Look at `outputs_enabled()` too, or your
test passes without the clock ever coming out.

The model counts what the chip would not forgive: `early`, `before_io_vdd`, `body_early`
and `out_of_order` have to be 0 at the end of your test.

It starts with a divider of its own, for 10 MHz, and a list that you give it changes that
only when something steers divider 0. That the frequencies are those that you wanted, only
the chip can show.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The driver knows the chip's order and never makes a half-written divider active. It has
run on a model only, not yet on the chip, and a plan has to be made into C++ by hand.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `auto output = si534x::dco<decltype(chip)>::open(chip, 0, 20e-6);` breaks 1: the type is
  spelled out, and it is `chip` twice. Wanted: `chip.dco(0, 20e-6)`.
- `return moving.transform([](double) {});` breaks 1: the offset that was set is a result
  that a program has to drop. Wanted: `output->offset()` for it.
- "the program holds the plan as a list of registers" breaks 4: hundreds of lines are
  changed by hand or by a script. Wanted: `chip.bring_up(si534x::clockbuilder(text))`.
- `then(step::load, now_ms + 400); // the chip needs 300 ms from the end of the preamble`
  breaks 4: the order and the waits, which the driver knows, are the program's again as
  soon as it cannot stop. Wanted: `chip.poll(now)`.
- `const double step = seconds > 0 ? 1e-7 : -1e-7;` breaks 4: a phase is moved by hand.
  Wanted: `output->slide(25e-9)`.
