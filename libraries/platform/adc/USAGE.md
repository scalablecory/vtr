# adc: voltages as numbers, one at a time or a thousand in a row

A battery, a light sensor and a turning knob all speak in volts. A converter turns a
voltage into a number, but which one? The number depends on the converter's bits and on
the voltage it compares with. One reading also catches every hum on the wire, and a series
of readings is worth nothing if some were lost and nobody said so.

Here a reading is a line with `co_await` in it, and it is in volts. A series has all its
samples, or says that it has a hole.

## A first program

<!-- example: examples/adc_battery.cpp -->
```cpp
// Reads the voltage of a battery on a simulated converter.
#include <cstdio>
#include <vtr/adc/sim.hpp>
#include <vtr/adc/volts.hpp>
#include <vtr/exec/run.hpp>

namespace adc = vtr::adc;

// Two equal resistors halve the battery's voltage, which is more than the converter takes.
vtr::task<void> show(adc::channel auto& input) {
  const auto volts = co_await adc::read_volts(input);
  if (!volts)
    std::puts(describe(volts.error()));
  else if (*volts >= adc::most_volts(input)) // the converter cannot count higher
    std::printf("the battery has %.2f V or more\n", 2.0 * *volts);
  else
    std::printf("the battery has %.2f V\n", 2.0 * *volts);
}

int main() {
  adc::sim::converter<4> converter; // 4 inputs, 12 bits, 3.3 V
  auto input = converter.attach(0);
  if (!input)
    return 1;
  for (const unsigned microvolts : {1'850'000, 3'400'000}) {
    converter.set_input(0, microvolts); // the bench: 1.85 V on the pin, then 3.4
    vtr::exec::run(show(*input), converter);
  }
}
```

<!-- output: examples/adc_battery.out -->
```text
the battery has 3.70 V
the battery has 6.60 V or more
```

`read_volts` gives the voltage **at the pin**. What is in front of the pin is yours to
undo, here two resistors. `exec::run` runs a task to its end and drives the converter
meanwhile.

**A voltage above the converter's own supply can destroy the pin**, so size the resistors
for a full battery, 4.2 V for a lithium cell. Two of about 10,000 ohms are a start: much
larger ones give wrong readings, and much smaller ones empty the battery. A converter does
not say that the voltage is too high, either: it gives its highest number.
`most_volts(input)` is the voltage of that number, and means "this or more".

The converter must outlive its channels. Link `vtr::adc` and `vtr::executor`. The programs
here run on the simulated converter. There is one driver for a real one so far, and it has
never run on a board: see "Where it stands" before you buy parts.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Average the hum away

A long wire near a power line carries a wave of 50 or 60 Hz. A single reading catches it
somewhere, and here it is 100 mV off. The mean over whole periods is not:

<!-- example: examples/adc_average.cpp#average -->
```cpp
// 100 ms are 5 whole periods of 50 Hz and 6 of 60 Hz: over them the hum adds up to nothing.
// `memory` outlives the converter, which writes to it.
vtr::task<adc::result<float>> average(adc::channel auto& input, adc::samples<100>& memory) {
  const auto got = co_await adc::measure(input, memory, 1000); // a thousand a second
  if (!got)
    co_return std::unexpected(got.error());
  float sum = 0;
  for (const float volts : *got)
    sum += volts;
  co_return sum / 100;
}
```

`measure` takes the readings at an even pace, without your program. The converter writes
them into the `samples`, so that memory must outlive the converter, and serves one
`measure` at a time. The volts are worked out as you go through them.

**A series is whole or an error.** A converter holds a few samples for you, four on the Pi
5. If the loop does not take them in time, the next ones are lost, and `measure` returns
`samples_lost`. For a mean, that hole matters. If you can use a series with a hole, take
`input.capture(...)`, which gives the numbers as they came and a flag, `discontinuity`.
`input.read()` gives a single number, which `to_microvolts` turns into a voltage without
floating point.

## Look once a second

A pause needs a clock, and an [executor](../../io/executor/README.md) has one:

<!-- example: examples/adc_watch.cpp#watch -->
```cpp
// Warns below 3.3 V, and once: a battery near the limit must climb 0.1 V to count as well again.
vtr::task<void> watch(vtr::exec::executor& time, adc::channel auto& input,
                      vtr::io::cancel_token stop) {
  for (bool low = false; !stop.requested();) {
    if (const auto volts = co_await adc::read_volts(input, stop)) {
      const float battery = 2 * *volts; // two equal resistors halve it
      if (!low && battery < 3.3f) {
        std::printf("%3d s: the battery is low\n", static_cast<int>(time.now().ns / 1'000'000'000));
        low = true;
      }
      low = low && battery < 3.4f;
    } else if (volts.error() != adc::error::canceled) {
      std::puts(describe(volts.error())); // and another try in a second
    }
    co_await time.sleep_for(vtr::time::seconds(1), stop);
  }
}
```

The battery loses 10 mV a second from 3.6 V on, and one reading fails on the way:

<!-- output: examples/adc_watch.out -->
```text
the converter does not answer
 31 s: the battery is low
100 s: stopped
```

Each of these tasks has a frame that comes from the heap when it is called. A reading, a
series and a pause allocate nothing.

## When it goes wrong

Nothing here throws. `read_volts` and `measure` return an `adc::error` instead of volts.
`describe` has a text for each to show, and they mean:

- `samples_lost`: the program came too late for some of the series.
- `timeout`: no reading came in time. The converter is not running.
- `timed_out`: a limit of your own, from [`io::within`](../../io/async-io/README.md),
  passed.
- `conversion`: the converter says that this reading is bad.
- `unsupported`: the rate is higher than the converter can go, or lower: the Pi 5's
  slowest is about 730 samples a second.
- `invalid_argument`: a rate of 0, or for `capture` no samples or no room for them.
- `no_buffer_space`: too many requests are waiting; the simulated one takes 4 as it comes.
- `fault`: the controller failed in another way.
- `canceled`: its token was requested.

`attach` returns `in_use` for an input that somebody has, and `invalid_argument` for one
that is not there.

What no error tells you: a pin with nothing on it. It reads some voltage, often the one of
the input before it.

## Testing your program

The test sets the voltage, at any moment, and the converter reads it then. `world` is the
simulated time, in `vtr::simulation`:

<!-- example: examples/adc_average.cpp#bench -->
```cpp
vtr::sim::world world;
vtr::sim::virtual_clock clock(world);
vtr::exec::executor time{vtr::time::clock_ref(clock)};
adc::samples<100> memory; // before the converter, which writes to it
adc::sim::converter<1> converter;
auto input = converter.attach(0);
if (!input)
  return 1;
// 1.2 V with 100 mV of 50 Hz on it, a new value each half millisecond.
for (int i = 0; i < 1000; ++i)
  world.after(vtr::time::microseconds(500 * i), [&converter, i] {
    const double wave = std::cos(2 * std::numbers::pi * 50 * i * 0.0005);
    converter.set_input(0, static_cast<std::uint64_t>(1'200'000 + 100'000 * wave));
  });
vtr::exec::run(time, show(*input, memory), world, converter);
```

Then things break. `fail_next` makes the next series one with a hole, a converter that
does not answer, or one that says that a reading is bad:

<!-- example: examples/adc_average.cpp#faults -->
```cpp
using enum adc::error;
for (const adc::error fault : {samples_lost, timeout, conversion}) {
  converter.fail_next(fault);
  vtr::exec::run(time, show(*input, memory), world, converter);
}
```

<!-- output: examples/adc_average.out -->
```text
once 1.30 V, on average 1.20 V
samples were lost: the program did not take them in time
the converter does not answer
the converter says that a measurement failed
```

`exec::run` keeps the converter's time in step with the world's, so a day of readings
takes no time. This is the once-a-second task's test:

<!-- example: examples/adc_watch.cpp#together -->
```cpp
vtr::sim::world world;
vtr::sim::virtual_clock clock(world);
vtr::exec::executor time{vtr::time::clock_ref(clock)};
adc::sim::converter<1> converter;
auto input = converter.attach(0);
if (!input)
  return 1;

// The battery loses 10 mV a second from 3.6 V on, and is charged after a minute.
for (int s = 0; s <= 100; ++s)
  world.after(vtr::time::seconds(s), [&converter, s] {
    converter.set_input(0, static_cast<std::uint64_t>(s < 60 ? 1'800'000 - 5000 * s : 2'000'000));
  });
world.after(vtr::time::milliseconds(10'500), [&] { converter.fail_next(adc::error::timeout); });
vtr::io::cancel_source stop;
world.after(vtr::time::seconds(100), [&] { stop.request_cancel(); });

vtr::exec::run(time, watch(time, *input, stop.token()), world, converter);
std::printf("%3d s: stopped\n", static_cast<int>(time.now().ns / 1'000'000'000));
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

A reading and a series are a line each, in volts, and losing samples is never silent.

**There is one driver for a real converter**, the Raspberry Pi 5's, in
[hal/rp1](../../../hal/rp1/README.md), and it has never run on one. The chip's data sheet
does not say how this converter is programmed, so the driver follows the manual of an
older chip. The functions above take its channels as they are.

As far as we know, the Pi 5 does not have these inputs on its header, and the Pi 3 and 4
have no converter. So for a sensor on any Pi, take a chip on SPI: [the spi
guide](../spi/USAGE.md) reads an MCP3008, which gives you a number and not an
`adc::channel`.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `adc::samples<100> memory; // before the converter, which writes to it` breaks 5: only
  the comment keeps the order of two lines. Wanted: the wrong order refused by the
  compiler.
- `std::printf("the battery has %.2f V\n", 2.0 * *volts);` breaks 1: the two resistors are
  undone at each use. Wanted: `adc::read_volts(input, adc::divided_by(2))`.
