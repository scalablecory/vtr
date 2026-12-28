# ti: temperature in, voltage out, on TI chips

A TMP117 reads a temperature in steps of 0.008 degrees, and a DAC8830 holds a voltage in
one of 65536 steps. Each hangs on a few wires and a data sheet. This library has read the
data sheets: you write `measure()` and `write(code)`, and try the whole program on models
of the chips before the board exists.

Two bytes from a TMP117, taken as one signed number and multiplied by 0.0078125, are a
temperature too, and for a quick look that is enough. What this adds is the rest: another
chip at the address, a reading before there is one, a wire that comes off, a conversion
that never ends, and a bench on which you can make each of them happen. The DAC needs less
help: its driver is one 16-bit write, and remembers whether it went through. On a board
that runs Linux, use Linux's own `tmp117` driver.

| Where it works today | |
|---|---|
| Models of both chips, on simulated buses | tried: the programs whose output is shown here |
| The TMP117 on an RP2350, the chip of a Raspberry Pi Pico 2 | compiled, not tried |
| The DAC8830 on a board | not shown, not tried |
| Another board | yours to connect: two small classes, [below](#put-it-on-a-board) |

## A first program

A thermometer. The first function is the program; the second is a bench with a sensor
model on a simulated bus, which stands in for the board.

<!-- example: examples/ti_thermometer.cpp -->
```cpp
// A thermometer on a TMP117, run on a simulated bus with a model of the sensor on it.
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/ti/testing/tmp117_model.hpp> // the model: only this file's main needs it
#include <vtr/ti/tmp117.hpp>

// The program. On a board, `bus` is the sensor on your I2C controller and `delay` your timer.
void show_temperature(auto& bus, auto& delay) {
  vtr::ti::tmp117::sensor sensor(bus, delay);
  if (!sensor.probe()) {
    std::puts("no TMP117 answers");
    return;
  }
  if (const auto reading = sensor.measure())
    std::printf("%.2f C\n", reading->celsius());
  else
    std::puts("the TMP117 gives no reading");
}

// The bench: a room, a finger on the sensor, a broken sensor, a loose wire.
int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::ti::testing::tmp117_model part(clock);
  controller.attach(0x48, part);
  vtr::serial_bus::i2c_device bus(controller, 0x48);

  part.celsius = 21.5;
  show_temperature(bus, clock);
  part.celsius = 31.25;
  show_temperature(bus, clock);
  part.never_converts = true;
  show_temperature(bus, clock);
  part.nak = true;
  show_temperature(bus, clock);
}
```

<!-- output: examples/ti_thermometer.out -->
```text
21.50 C
31.25 C
the TMP117 gives no reading
no TMP117 answers
```

The driver believes that it is talking to a real part: it checks the identity, waits for
the start-up, starts a conversion and polls for the result, and the model takes as long
over it as a typical part. Link `vtr::ti` and, for the bench, `vtr::serial-bus`.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a board

This is a whole device: a lamp that is lit when it gets too warm, and a button for the
limit. A short press puts the limit up by a degree, a long one puts it back to 30. The
limit ends at 40, so that a wet button cannot switch the warning off.

<!-- example: examples/ti_lamp.hpp#lamp -->
```cpp
constexpr double first_limit = 30, highest_limit = 40; // degrees

// Once a second: the lamp goes dark only for a new temperature that is not over `limit`. When
// nobody watches any more it is lit.
vtr::task<void> watch(auto& time, auto& sensor, vtr::gpio::digital_output auto& lamp,
                      const double& limit, void (*say)(const char*), vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    const auto now = co_await sensor.latest({.cycle = 2}); // four measurements a second
    lamp.write(!now || now->celsius() > limit);
    if (!now)
      say(describe(now.error()));
    co_await vtr::io::pause_until(time, time.now() + vtr::time::seconds(1), stop);
  }
  lamp.write(true);
}

// A short press puts the limit up by a degree, up to the highest, a long one puts it back.
vtr::task<void> set_limit(auto& time, vtr::gpio::edge_input auto& pin, double& limit,
                          void (*say)(const char*), vtr::io::cancel_token stop) {
  vtr::gpio::button button(pin, time);
  for (;;) {
    auto got = co_await button.pressed(stop);
    if (got)
      got = co_await vtr::io::within(time, vtr::time::milliseconds(800), stop,
                                     [&](auto end) { return button.released(end); });
    if (got)
      limit = std::min(limit + 1, highest_limit);
    else if (got.error() == vtr::gpio::error::timed_out) // it is still down
      limit = first_limit;
    else
      co_return say(describe(got.error()));
  }
}

// Both at once. A button that fails ends its own task, and the lamp goes on with the limit.
vtr::task<void> guard(auto& time, auto& sensor, auto& pin, auto& lamp, void (*say)(const char*),
                      vtr::io::cancel_token stop = {}) {
  double limit = first_limit;
  co_await vtr::when_all(watch(time, sensor, lamp, limit, say, stop),
                         set_limit(time, pin, limit, say, stop));
}
```

`latest` sets the sensor up when it has to, so a sensor that is plugged in later is found
by the same line that reads it. While there is no new temperature, the lamp is lit. A new
temperature or a new limit shows at the next look, up to a second later.

The board is a Raspberry Pi Pico 2 with no operating system. The sensor's SDA is on GPIO 2
and SCL on GPIO 3, the button is between GPIO 4 and ground, and the lamp on GPIO 17:

<!-- example: examples/ti_lamp_pico2.cpp#board -->
```cpp
namespace rp = vtr::rp2350;
using registers = vtr::regs::mmio_bus<>;

constexpr std::uint32_t clock_hz = 150'000'000;

// Runs the lamp. Returns only when a part of the board did not start, and then its name.
const char* run_guard(const registers& resets, auto& gpio, auto& pins, auto& lamp,
                      void (*say)(const char*)) {
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb),
                                resets});
  if (!clocks.start(rp::plan_12mhz)) // from the board's 12 MHz crystal
    return "the clocks did not start";
  if (!rp::resets<registers>(resets).release(rp::reset_bit(rp::block_reset::timer0) |
                                             rp::reset_bit(rp::block_reset::i2c1)))
    return "the timer or the I2C block did not start";
  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);
  rp::timer_clock clock(timer, clock_hz);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};

  rp::i2c_master controller(registers(rp::base::i2c1), resets, rp::block_reset::i2c1,
                            rp::gpio_i2c_lines(gpio, 2, 3), clock, clock_hz, 400'000);
  if (!controller.open())
    return "the thermometer's bus did not start";
  vtr::paged_buffer_pool<> buffers(16); // before the bus
  vtr::i2c::immediate bus(controller);
  auto chip = vtr::i2c::chip_at(bus, buffers, 0x48, 400'000);
  auto button = pins.template take_input<4>(vtr::gpio::pull::up);
  if (!chip || !button)
    return "the button's pin cannot be used";
  vtr::ti::tmp117::thermometer sensor(*std::move(chip), time);

  vtr::exec::run(time, guard(time, sensor, *button, lamp, say), pins, bus);
  return "the lamp's program ended";
}

// Lights the lamp before all else. It stays on when something does not start.
[[noreturn]] void lamp_on_pico2(void (*say)(const char*)) {
  const registers resets(rp::base::resets);
  const bool there = rp::resets<registers>(resets).release(
      rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0));
  rp::gpio<registers> gpio(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::gpio_bank pins(gpio);
  auto lamp = pins.take_output<17>(true);
  say(there && lamp ? run_guard(resets, gpio, pins, *lamp, say) : "the lamp's pin did not start");
  vtr::cortex_m::halt(); // the lamp keeps its pin
}
```

The lamp's pin comes first and is kept to the end, so the lamp is lit from the first
moment, and stays lit when a part of the board does not start. `say` is told which.

The build compiles this for the chip, with `vtr::rp2350`, `vtr::cortex_m`, `vtr::gpio` and
`vtr::executor` linked too. It does not make an image, which also needs start-up code and
a memory map, and this has not run on a chip yet.

On the bench the same lamp goes through what can happen to it: the sensor is plugged in
late, it gets warm, the button is pressed, held and then fails, and the sensor comes off.

<!-- output: examples/ti_lamp.out -->
```text
      nobody answers at this address: check the wiring and the address pins
 0 s: 25.0 C, the lamp is on
      the device has nothing to read yet
 1 s: 25.0 C, the lamp is on
 2 s: 25.0 C, the lamp is off
 3 s: 30.5 C, the lamp is on
 4 s: 30.5 C, the lamp is off
 5 s: 30.5 C, the lamp is off
 6 s: 30.5 C, the lamp is on
 7 s: 25.0 C, the lamp is off
      the pin was switched off for waiting while a task waited
 8 s: 25.0 C, the lamp is off
      nobody answers at this address: check the wiring and the address pins
 9 s: 25.0 C, the lamp is on
10 s: 25.0 C, the lamp is off
```

To read the sensor alone on a chip that `hal/` does not know, write two classes. `delay`
has `wait_us(n) noexcept`. `controller` has `write_read(address, write, read) noexcept`
and returns a `serial_bus::bus_result<void>`: it sends `write`, then a repeated start,
then fills `read`, which is empty when there is nothing to read. It must come back with an
error when the bus hangs, because the driver cannot end a transfer for it.

What the wires need:

- **The address** is set by the sensor's pin ADD0: 0x48 when it is tied to ground, 0x49 to
  the supply, 0x4a to SDA, 0x4b to SCL.
- **SDA and SCL** want a pull-up resistor each, about 5 kilohms. The chip's own, which
  this code turns on, are too weak for the 400 kHz it asks for.

## Read it without stopping the program

`measure()` waits, typically 124 ms at the default of eight averages (`averaging::x8`). A
program with other things to do starts the conversion and looks in on it, for as long as
it cares to.

<!-- example: examples/ti_loop.cpp#loop -->
```cpp
// The program's loop; `work` is what else it does, and takes a millisecond here.
void read_meanwhile(auto& sensor, const auto& clock, auto work) {
  if (!sensor.probe() ||
      !sensor.configure(
          {.conversion_mode = tmp117::mode::shutdown, .average = tmp117::averaging::x32}) ||
      !sensor.start_one_shot()) {
    std::puts("the sensor does not start");
    return;
  }
  const auto give_up = clock.now_us() + 1'000'000; // a second, twice what a conversion takes
  for (int turn = 1; clock.now_us() < give_up; ++turn) {
    work(turn);
    const auto ready = sensor.data_ready();
    if (ready && !*ready)
      continue;
    if (const auto reading = ready ? sensor.read() : std::unexpected(ready.error()))
      std::printf("%.3f C, after %d turns of the loop\n", reading->celsius(), turn);
    else
      std::printf("reading failed in turn %d\n", turn);
    return;
  }
  std::puts("no reading within a second");
}
```

Run on a healthy sensor, on one whose wire comes off, on one that never finishes, and with
the wire still off:

<!-- output: examples/ti_loop.out -->
```text
-4.125 C, after 496 turns of the loop
reading failed in turn 100
no reading within a second
the sensor does not start
```

Averaging 32 conversions takes half a second and quiets the last digit, and the loop
turned 496 times meanwhile. On the bench, `work` is `clock.advance(1000)`, a millisecond
of simulated time. On a board, `clock` is anything whose `now_us()` counts microseconds.
`tmp117` is short for `vtr::ti::tmp117`.

- **Give up by a clock**, as here, and not after a number of turns. A conversion takes up
  to 17.5 ms for each average: 560 ms at `x32`, 1.12 s at `x64`.
- **Each look** is a transfer of five bytes, about 0.1 ms on a 400 kHz bus. With less time
  than that, look less often.
- **For the next reading**, call `start_one_shot()` again; `probe()` and `configure()`
  only after an error. `probe()` waits up to 10 ms for a sensor that is starting, and no
  time for one that is not there.
- **In a program of tasks**, as the lamp above, take `tmp117::thermometer` and
  `co_await sensor.latest({.cycle = 2})` now and then. It needs no start. When there is no
  new measurement its error is `empty`. Cycle 2 measures four times a second; look less
  often.

A sensor that lost its power for a moment is back to its stored settings, the factory's
unless somebody changed them. `latest` sees that and sets it up again. After a
`configure()` of your own for `mode::continuous` nothing tells you, and it goes on with
those. `start_one_shot()` sends the averaging along each time.

Several sensors share one controller: give each its own `i2c_device`, with its address,
and its own `sensor`.

## Set a voltage

The DAC sits on SPI, and its bench is made the same way: a simulated controller, from the
same `vtr/serial_bus/sim.hpp`, and the model from `vtr/ti/testing/dac8830_model.hpp`,
whose `volts(reference)` is the voltage of a pin with nothing connected. The driver's
header, `vtr/ti/dac8830.hpp`, knows the mode and the clock it takes (`dac8830` is
`vtr::ti::dac8830`).

<!-- example: examples/ti_voltage.cpp#bus -->
```cpp
vtr::serial_bus::sim::spi_controller<1> controller; // the bench: one chip select
vtr::ti::testing::dac8830_model part;
controller.attach(0, part);

// From here on, as on a board.
vtr::serial_bus::spi_device bus(
    controller,
    {.chip_select = 0, .mode = dac8830::spi_mode_required, .max_hz = dac8830::max_hz});
dac8830::dac dac(bus);
```

The chip takes a 16-bit code, a fraction of its reference voltage, so volts are yours to
turn into one.

<!-- example: examples/ti_voltage.cpp#volts -->
```cpp
constexpr double reference = 4.096; // volts, on the DAC's VREF pin

// False: the DAC cannot give this voltage and the pin keeps what it has, or the write failed.
bool set_volts(auto& dac, double volts) {
  if (!(volts >= 0 && volts <= reference)) // written so that it also refuses NaN
    return false;
  const double code = std::round(volts / reference * 65536);
  return dac.write(static_cast<std::uint16_t>(std::min(code, 65535.0))).has_value();
}
```

<!-- output: examples/ti_voltage.out -->
```text
asked for 0.5000 V, the pin holds 0.5000 V
asked for 2.5000 V, the pin holds 2.5000 V
asked for 3.3000 V, the pin holds 3.3000 V
asked for 4.0960 V, the pin holds 4.0959 V
asked for 5.0000 V: not set, the pin holds 4.0959 V
asked for -1.0000 V: not set, the pin holds 4.0959 V
```

The highest code is one step below the reference. When a write fails, the pin may hold the
old voltage, the new one or a mix: `dac.code()` is then empty until a write succeeds.
Write again before you rely on the voltage.

- **The chip never answers.** It has no data output, so a write to a DAC that is not there
  succeeds. If the voltage matters, measure it. What must not overheat needs a cut-off of
  its own, which works without this program.
- **The pin is not a supply.** It has about 6 kilohms in series and wants 60 or more to
  feed: an op-amp's input, not a motor or a lamp. The reference needs a buffer, too,
  because the load on it changes with the code.
- **The reference** lies between 1.25 V and the DAC's own supply: 4.096 V needs a DAC on
  5 V.
- When the DAC gets its power, the pin is at 0 V, and the chip wants 10 µs before the
  first write. When only your processor restarts, the pin keeps its old voltage.

## When it goes wrong

Every call returns its result or a `serial_bus::device_error`. The driver's own waits all
end, as long as your delay and your controller come back: a sensor that never finishes
costs `measure()` 140 ms at eight averages, and the bus time of 141 looks. A loop of yours
needs a bound of its own, like the second above. `describe` puts an error into words for
the person in front of the program:

<!-- example: examples/ti_faults.cpp#why -->
```cpp
void report(const char* fault, auto& bus, auto& delay) {
  vtr::ti::tmp117::sensor sensor(bus, delay);
  const auto found = sensor.probe();
  const auto reading = found ? sensor.measure() : std::unexpected(found.error());
  std::printf("%-12s %s\n", fault, reading ? "a temperature" : describe(reading.error()));
}
```

What the sensor's own errors mean:

- `wrong_id`: the chip at this address did not name itself a TMP117. It is another one, or
  the line is bad.
- `not_ready`: `probe()` found a part that does not finish starting, `measure()` one that
  does not finish a conversion, or `read()` came before the first conversion.
- `bad_value`: `read()` or `measure()` got something outside -60 to 160 °C.
- `verify_failed`: the sensor did not keep what `configure()` wrote.
- `out_of_range`: a `cycle` over 7. This one is in your program.

After any but the last, wait as long as your program can afford, then `probe()` and
`configure()` again: a sensor that lost its power has lost its settings too. The texts are
the same for every device on a bus, so say in yours which one it was.

## Testing your program

The model is the bench's sensor, and its public members are the world: set `celsius` and
the next conversion sees it, set `nak` and the wire is off, in the middle of a program
too. `power_on()` is a sensor that lost its power and its settings. The simulated
controllers, I2C and SPI, can each break any transfer with `inject`.

<!-- example: examples/ti_faults.cpp#faults -->
```cpp
part.nak = true;
report("unplugged:", bus, clock);
part.nak = false;

part.device_id = 0x0190;
report("other part:", bus, clock);
part.device_id = 0x0117;

part.never_converts = true;
report("stuck:", bus, clock);
part.never_converts = false;

part.celsius = 200;
report("nonsense:", bus, clock);
part.celsius = 25;

controller.inject(
    {.transaction = controller.transactions(), .error = vtr::serial_bus::bus_error::arbitration});
report("bus glitch:", bus, clock);
```

<!-- output: examples/ti_faults.out -->
```text
healthy:     a temperature
unplugged:   nobody answers at this address: check the wiring and the address pins
other part:  another part answers here, or nothing is connected: check the wiring
stuck:       the device did not get ready in time
nonsense:    the device gave a value that it never gives: check the wiring
bus glitch:  another controller took the bus, or a line is held low: look for a short, a missing pull-up or a stuck device
```

`report` is the function above, called once for each fault. An `i2c_controller<3>` takes
three parts, each at its address, all on one clock.

Time is simulated as well. A half-second conversion takes no time to test, and
`clock.now_us()` says how long your program would have waited, without the time on the
bus.

Your own task can use the model without this library's driver. Put
[`i2c::immediate`](../../libraries/platform/i2c/include/vtr/i2c/immediate.hpp) over the
simulated controller, with the rate of the bus, and
`co_await i2c::read_register<2>(sensor, 0x00)` reads the temperature.
[`ti_tasks_test.cpp`](tests/ti_tasks_test.cpp) does it.

What the model shows is that your program is right about the data sheet. It says nothing
about pull-up resistors, noise or a sensor warmed by its neighbour.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The drivers are thorough about what a bus can do to them. They have run on models only,
not yet on the chips.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::round(volts / reference * 65536)` breaks 4: the driver turns codes into volts and
  not volts into codes. Wanted: `dac.write_volts(3.3)`.
- `{.chip_select = 0, .mode = dac8830::spi_mode_required, .max_hz = dac8830::max_hz}`
  breaks 1: two settings the driver knows, handed back to it. Wanted:
  `dac8830::dac dac(controller, 0);`.
