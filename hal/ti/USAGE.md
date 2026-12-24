# ti: temperature in, voltage out, on TI chips

A TMP117 reads a temperature in steps of 0.008 degrees, and a DAC8830 holds a voltage in
one of 65536 steps. Each hangs on a few wires and a data sheet. This library has read the
data sheets: you write `measure()` and `write(code)`, and try the whole program on models
of the chips before the board exists. (The models come with this repository's tests, so
for now that program has to live here too: [Where it stands](#where-it-stands).)

## A first program

A thermometer. The first function is the program; the second is a bench with a sensor
model on a simulated bus, which stands in for the board.

<!-- example: examples/ti_thermometer.cpp -->
```cpp
// A thermometer on a TMP117, run on a simulated bus with a model of the sensor on it.
#include "../tests/tmp117_model.hpp" // the model: only this file's main needs it
#include <cstdio>
#include <vtr/serial_bus/sim.hpp>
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
  vtr::ti::model::tmp117_model part(clock);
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
over it as the data sheet says. Link `vtr::ti` and, for the bench, `vtr::serial_bus`.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a board

What talks to the sensor stays as it is; what the bench made, the board now makes. Here it
is for an RP2350, the chip of a Raspberry Pi Pico 2: a delay, the clocks and blocks to
start, the pins and the I2C controller, all set up once. The loop at the end is the
program.

<!-- example: examples/ti_board.cpp#board -->
```cpp
namespace rp = vtr::rp2350;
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

// Sets the board up once, then shows a temperature every second. The TMP117 is at address
// 0x48, with SDA on GPIO 2 and SCL on GPIO 3. Returns false when the board does not start.
bool thermometer(void (*show)(std::optional<double>)) {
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
  vtr::serial_bus::i2c_device bus(controller, 0x48);
  vtr::ti::tmp117::sensor sensor(bus, delay);
  while (true) {
    const auto found = sensor.probe(); // each time: the sensor may have been away
    const auto reading = found ? sensor.measure() : std::unexpected(found.error());
    show(reading ? std::optional(reading->celsius()) : std::nullopt);
    delay.wait_us(1'000'000);
  }
}
```

The build compiles this for the chip and does not link it: an image also needs start-up
code and a memory map, and this has not run on a chip yet. For one that `hal/` does not
know, `controller` is a class with `write_read(address, write, read) noexcept`, which
returns a `serial_bus::bus_result<void>`, and `delay` one with `wait_us(n) noexcept`.

## Read it without stopping the program

`measure()` waits, 124 ms at the default of eight averages (`averaging::x8`). A program
with other things to do starts the conversion and looks in on it, for as long as it cares
to.

<!-- example: examples/ti_loop.cpp#loop -->
```cpp
// The program's loop, a millisecond of other work a turn; `work` is that work.
void read_meanwhile(auto& sensor, auto work) {
  if (!sensor.probe() ||
      !sensor.configure(
          {.conversion_mode = tmp117::mode::shutdown, .average = tmp117::averaging::x32}) ||
      !sensor.start_one_shot()) {
    std::puts("the sensor does not start");
    return;
  }
  for (int turn = 1; turn <= 1000; ++turn) { // a second, twice what the conversion takes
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
turned 496 times meanwhile. (On the bench, `work` moves the simulated clock on by a
millisecond.) `tmp117` is short for `vtr::ti::tmp117`. With `mode::continuous` the sensor
converts by itself, once a second unless `cycle` says otherwise: leave out
`start_one_shot()` and look for `data_ready()` as here.

Several sensors share one controller: give each its own `i2c_device`, with its address,
and its own `sensor`.

## Set a voltage

The DAC sits on SPI, and its bench is made the same way: a simulated controller, and the
model from `tests/dac8830_model.hpp`, whose `volts(reference)` is what a meter on the pin
would show. The driver's header, `vtr/ti/dac8830.hpp`, knows the mode and the clock it
takes (`dac8830` is `vtr::ti::dac8830`).

<!-- example: examples/ti_voltage.cpp#bus -->
```cpp
vtr::serial_bus::sim::spi_controller<1> controller; // the bench: one chip select
vtr::ti::model::dac8830_model part;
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

bool set_volts(auto& dac, double volts) {
  const double code = std::round(volts / reference * 65536);
  return dac.write(static_cast<std::uint16_t>(std::clamp(code, 0.0, 65535.0))).has_value();
}
```

<!-- output: examples/ti_voltage.out -->
```text
asked for 0.5000 V, the pin holds 0.5000 V
asked for 2.5000 V, the pin holds 2.5000 V
asked for 3.3000 V, the pin holds 3.3000 V
asked for 5.0000 V, the pin holds 4.0959 V
```

The highest code is one step below the reference, which is where 5 V ends up. When a write
fails, the pin holds an unknown mix of old and new: `dac.code()` is then empty until a
write succeeds.

## When it goes wrong

A call returns its result or a `serial_bus::device_error`. The driver's own waits all end:
a sensor that never finishes costs `measure()` 142 ms at eight averages. A loop of
yours needs a bound of its own, like the 1000 turns above.

<!-- example: examples/ti_faults.cpp#why -->
```cpp
const char* why(device_error e) {
  switch (e) {
  case device_error::nak_address:
    return "nothing at this address: check the wiring and the address pin";
  case device_error::wrong_id:
    return "another part answers at this address";
  case device_error::not_ready:
    return "the sensor answers but does not get ready";
  case device_error::bad_value:
    return "a temperature that no TMP117 measures: check the wiring";
  case device_error::verify_failed:
    return "the sensor did not keep the settings: configure it again";
  case device_error::out_of_range:
    return "the program asked for a setting that the part does not have";
  default:
    return "the bus failed: try again";
  }
}
```

`device_error` is `vtr::serial_bus::device_error`. `not_ready` comes from `probe()` when
the part does not finish starting, and from `measure()` when it does not finish a
conversion. After either, a refused address or a glitch, wait as long as your program can
afford, then `probe()` and `configure()` again: a sensor that lost its power has lost its
settings too. After `wrong_id`, look at the schematic.

## Testing your program

The model is the bench's sensor, and its public members are the world: set `celsius` and
the next conversion sees it, set `nak` and the wire is off, in the middle of a program
too. The simulated controller can break any transfer.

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
unplugged:   nothing at this address: check the wiring and the address pin
other part:  another part answers at this address
stuck:       the sensor answers but does not get ready
nonsense:    a temperature that no TMP117 measures: check the wiring
bus glitch:  the bus failed: try again
```

`report` is a few lines of the example: it probes, measures and prints `why()`. An
`i2c_controller<3>` takes three parts, each at its address, all on one clock.

Time is simulated as well. A half-second conversion takes no time to test, and
`clock.now_us()` says how long your program would have waited.

What the model shows is that your program is right about the data sheet. It says nothing
about pull-up resistors, noise or a sensor warmed by its neighbour.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The drivers are thorough about what a bus can do to them. They have run on models only,
not yet on the chips, and the models are not yet yours to use.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `#include "../tests/tmp117_model.hpp"` breaks 5: the model that this guide runs on is in
  the library's own tests, where a program outside this repository cannot include it.
  Wanted: `#include <vtr/ti/testing/tmp117_model.hpp>`.
- `std::round(volts / reference * 65536)` breaks 4: the driver turns codes into volts and
  not volts into codes. Wanted: `dac.write_volts(3.3)`.
- `{.chip_select = 0, .mode = dac8830::spi_mode_required, .max_hz = dac8830::max_hz}`
  breaks 1: two settings the driver knows, handed back to it. Wanted:
  `dac8830::dac dac(controller, 0);`.
- `return "nothing at this address: check the wiring and the address pin";` breaks 2: the
  errors have names in the source and no text. Wanted: `describe(reading.error())`.
