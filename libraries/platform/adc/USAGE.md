# adc: voltages as numbers, one at a time or a thousand in a row

A battery, a light sensor and a turning knob all speak in volts. A converter turns a
voltage into a number, but which one? The number depends on the converter's bits and on
the voltage it compares with. One reading also catches every hum on the wire, and a series
of readings is worth nothing if some were lost and nobody said so.

Here a reading is a line with `co_await` in it, the channel knows its own scale, and a
series says if it has a hole.

## A first program

<!-- example: examples/adc_battery.cpp -->
```cpp
// Reads the voltage of a battery on a simulated converter.
#include <cstdio>
#include <vtr/adc/sim.hpp>
#include <vtr/coro/detached.hpp>

namespace adc = vtr::adc;

// Two equal resistors halve the battery's voltage, which is more than the converter takes.
vtr::task<void> show(adc::channel auto& input) {
  const auto code = co_await input.read();
  if (!code) {
    std::puts("no reading");
    co_return;
  }
  const auto at_pin = adc::to_microvolts(*code, input.bits(), input.reference_uv());
  std::printf("code %u: the battery has %u mV\n", *code, static_cast<unsigned>(2 * at_pin / 1000));
}

int main() {
  adc::sim::converter<4> converter; // 4 inputs, 12 bits, 3.3 V
  auto input = converter.attach(0);
  if (!input)
    return 1;
  converter.set_input(0, 1'850'000); // the bench: 1.85 V on the pin

  vtr::start_detached(show(*input));
  while (converter.next_due() != vtr::time::instant::max()) {
    converter.advance_to(converter.next_due()); // simulated time
    converter.poll();                           // finishes what is due, and the task runs
  }
}
```

<!-- output: examples/adc_battery.out -->
```text
code 2296: the battery has 3700 mV
```

`read()` gives the converter's number, the code. `to_microvolts` turns it into the voltage
**at the pin**. What is in front of the pin is yours to undo, here two resistors.

**A voltage above the converter's own supply can destroy the pin**, so size the resistors
for a full battery, 4.2 V for a lithium cell. Two of about 10,000 ohms are a start: much
larger ones give wrong readings, and much smaller ones empty the battery. A converter does
not say that the voltage is too high, either: it returns its highest number. So `4095`
from 12 bits means "3.3 V or more".

The converter must outlive its channels. Link `vtr::adc`. The programs here run on the
simulated converter. There is one driver for a real one so far, and it has never run on a
board: see "Where it stands" before you buy parts.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Average the hum away

A long wire near a power line carries a wave of 50 or 60 Hz. A single reading catches it
somewhere, and here it is 100 mV off. The mean over whole periods is not:

<!-- example: examples/adc_average.cpp#average -->
```cpp
// 100 ms are 5 whole periods of 50 Hz and 6 of 60 Hz: over them the hum adds up to nothing.
constexpr std::uint32_t samples = 100, rate_hz = 1000;
using sample_memory = std::array<std::byte, samples * adc::sample_bytes>;

// The mean in microvolts. `memory` outlives the converter, which writes to it.
vtr::task<adc::result<std::uint64_t>> average(adc::channel auto& input, sample_memory& memory) {
  const auto got = co_await input.capture(vtr::lease::borrow(memory), samples, rate_hz);
  if (!got.status)
    co_return std::unexpected(got.status.error());
  if (got.discontinuity) // samples were lost, so these are not 100 ms
    co_return std::unexpected(adc::error::fault);
  std::uint64_t sum = 0;
  const auto bytes = got.buffer.bytes(); // two for each sample, the low one first
  for (std::size_t i = 0; i < bytes.size(); i += 2)
    sum += adc::to_microvolts(std::to_integer<std::uint32_t>(bytes[i]) |
                                  std::to_integer<std::uint32_t>(bytes[i + 1]) << 8,
                              input.bits(), input.reference_uv());
  co_return sum / samples;
}
```

`capture` takes the readings at an even pace, without your program. It moves a buffer: the
lease goes in, and comes back full in `got.buffer`. The memory behind it must outlive the
converter that writes to it.

**Look at `discontinuity`.** A converter holds a few samples for you, four on the Pi 5. If
the loop does not take them in time, the next ones are lost, and the capture still ends
well. For a mean, that hole matters.

## Look once a second

A pause needs a clock, and an [executor](../../io/executor/README.md) has one. Link
`vtr::executor` too:

<!-- example: examples/adc_watch.cpp#watch -->
```cpp
// Warns below 3.3 V, and once: a battery near the limit must climb 100 mV to count as well again.
vtr::task<void> watch(vtr::exec::executor& time, adc::channel auto& input,
                      vtr::io::cancel_token stop) {
  for (bool low = false; !stop.requested();) {
    if (const auto code = co_await input.read(stop)) {
      const auto at_pin = adc::to_microvolts(*code, input.bits(), input.reference_uv());
      const auto battery_mv = 2 * at_pin / 1000; // two equal resistors halve it
      if (!low && battery_mv < 3300) {
        std::printf("%3d s: the battery is low\n", static_cast<int>(time.now().ns / 1'000'000'000));
        low = true;
      }
      low = low && battery_mv < 3400;
    } else if (code.error() != adc::error::canceled) {
      std::puts("no reading"); // and another try in a second
    }
    co_await time.sleep_for(vtr::time::seconds(1), stop);
  }
}
```

The battery loses 10 mV a second from 3.6 V on, and one reading fails on the way:

<!-- output: examples/adc_watch.out -->
```text
no reading
 31 s: the battery is low
100 s: stopped
```

Each of these tasks has a frame that comes from the heap when it is called. A reading, a
capture and a pause allocate nothing.

## When it goes wrong

Nothing here throws. `read()` returns an `adc::error` instead of a number, and a capture
has it in `status`, with the samples that came before in its buffer:

- `timeout`: no reading came in time. The converter is not running.
- `conversion`: the converter says that this reading is bad.
- `unsupported`: the rate is higher than the converter can go, or lower: the Pi 5's
  slowest is about 730 samples a second.
- `invalid_argument`: no samples asked for, a rate of 0, or no room in the buffer.
- `no_buffer_space`: too many requests are waiting; the simulated one takes 4 as it comes.
- `fault`: the controller failed in another way.
- `canceled`: its token was requested.

`attach` returns `in_use` for an input that somebody has, and `invalid_argument` for one
that is not there.

What no error tells you: a pin with nothing on it. It reads some voltage, often the one of
the input before it.

## Testing your program

The test sets the voltage, at any moment, and the converter reads it then:

<!-- example: examples/adc_average.cpp#bench -->
```cpp
sample_memory memory;
adc::sim::converter<1> converter;
auto input = converter.attach(0);
if (!input)
  return 1;
// 1.2 V with 100 mV of 50 Hz on it. `late` is by how much each poll misses its time.
const auto run = [&](vtr::time::duration late = {}) {
  while (converter.next_due() != vtr::time::instant::max()) {
    converter.advance_to(converter.next_due() + late);
    const double t = static_cast<double>(converter.now().ns) * 1e-9;
    converter.set_input(0, static_cast<std::uint64_t>(
                               1'200'000 + 100'000 * std::cos(2 * std::numbers::pi * 50 * t)));
    converter.poll();
  }
};
vtr::start_detached(show(*input, memory));
run();
```

The same loop with a delay loses samples, and two calls make the other faults:

<!-- example: examples/adc_average.cpp#faults -->
```cpp
vtr::start_detached(show(*input, memory));
run(vtr::time::milliseconds(6)); // the converter holds 4 samples, and 7 came
converter.fail_next(adc::error::timeout);
vtr::start_detached(show(*input, memory));
run();
converter.fail_next(adc::error::conversion);
vtr::start_detached(show(*input, memory));
run();
```

<!-- output: examples/adc_average.out -->
```text
once 1299 mV, on average 1199 mV
samples were lost, or the controller failed
the converter does not answer
the converter says that a conversion failed
```

The mean is 1 mV below 1.2 V because the program drops the rest of the division: it is
1199.9. A single reading comes out low in the same way, by less than one step of the
converter, which is 0.8 mV here.

The simulated converter has a time of its own, and so do the simulated `i2c`, `spi`, `pwm`
and `i2s` controllers. When a task also uses an executor, tie the two together with
`in_step`, once for each device. Without it the program hangs. Link `vtr::simulation` for
the world:

<!-- example: examples/adc_watch.cpp#together -->
```cpp
// Moves a simulated device's time along with the executor's.
template <class Device>
struct in_step {
  Device& device;
  vtr::exec::executor& time;
  bool poll() {
    device.advance_to(time.now());
    return device.poll();
  }
  vtr::time::instant next_deadline() const { return device.next_due(); }
};

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  adc::sim::converter<1> converter;
  auto input = converter.attach(0);
  if (!input)
    return 1;

  // The battery loses 10 mV a second from 3.6 V on, and is charged after a minute.
  for (int s = 0; s <= 100; ++s)
    world.at(vtr::time::instant{} + vtr::time::seconds(s), [&converter, s] {
      converter.set_input(0, static_cast<std::uint64_t>(s < 60 ? 1'800'000 - 5000 * s : 2'000'000));
    });
  world.after(vtr::time::milliseconds(10'500), [&] { converter.fail_next(adc::error::timeout); });
  vtr::io::cancel_source stop;
  world.after(vtr::time::seconds(100), [&] { stop.request_cancel(); });

  in_step converter_in_step{converter, time};
  vtr::exec::run(time, watch(time, *input, stop.token()), world, converter_in_step);
  std::printf("%3d s: stopped\n", static_cast<int>(time.now().ns / 1'000'000'000));
}
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The two operations are right, and losing samples is never silent. What comes out is raw:
codes in bytes, that each program turns into volts itself.

**There is one driver for a real converter**, the Raspberry Pi 5's, in
[hal/rp1](../../../hal/rp1/README.md), and it has never run on one. The chip's data sheet
does not say how this converter is programmed, so the driver follows the manual of an
older chip. Both functions above take its channels as they are.

As far as we know, the Pi 5 does not have these inputs on its header, and the Pi 3 and 4
have no converter. So for a sensor on any Pi, take a chip on SPI: [the spi
guide](../spi/USAGE.md) reads an MCP3008, which gives you a number and not an
`adc::channel`.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const auto at_pin = adc::to_microvolts(*code, input.bits(), input.reference_uv());`
  breaks 1: the channel knows both numbers, and the program passes them. Wanted:
  `const auto volts = co_await input.read_microvolts();`.
- `sum += adc::to_microvolts(std::to_integer<std::uint32_t>(bytes[i]) |` breaks 1: samples
  come as pairs of bytes. Wanted: `for (const auto uv : got.microvolts(input))`.
- `co_return std::unexpected(adc::error::fault);` breaks 2: there is no error for lost
  samples, so a program that wants all or nothing has to borrow one. Wanted:
  `adc::error::samples_lost`, for callers who ask for it.
- `while (converter.next_due() != vtr::time::instant::max()) {` breaks 4: each program
  writes the loop that drives the converter. Wanted: `converter.run_until_idle()`.
- `struct in_step {` breaks 4: a simulated device in the executor's loop needs an adapter,
  and a loop without it hangs. Wanted: `exec::run(time, task, world, converter)` works.
- `const char* say(adc::error why) {` breaks 2: the errors have names in the source and no
  text. Wanted: `describe(why)`.
