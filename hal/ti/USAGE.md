# ti: temperature in, voltage out, on TI chips

A TMP117 reads a temperature in steps of 0.008 degrees, and a DAC8830 holds a voltage in
one of 65536 steps. Each hangs on a few wires and a data sheet. This library has read the
data sheets: you write `measure()` and `write(code)`, and try the whole program on models
of the chips before the board exists.

Two bytes read from a TMP117 and multiplied by 0.0078125 are a temperature too, and for a
quick look that is enough. What this adds is the rest: another chip at the address, a
reading before there is one, a wire that comes off, a conversion that never ends. Under
Linux, its own `tmp117` driver reads the sensor.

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
over it as the data sheet says. Link `vtr::ti` and, for the bench, `vtr::serial-bus`.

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

What the wires need:

- **The address** is set by the sensor's pin ADD0: 0x48 when it is tied to ground, 0x49 to
  the supply, 0x4a to SDA, 0x4b to SCL.
- **SDA and SCL** want a pull-up resistor each, a few kilohms. The chip's own, which this
  code turns on, are too weak for more than a short wire on a desk.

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
millisecond.) `tmp117` is short for `vtr::ti::tmp117`. Each look is a transfer of five
bytes, which hold a loop for about 0.1 ms on a 400 kHz bus: with less time than that, look
less often.

With `mode::continuous` the sensor converts by itself, once a second unless `cycle` says
otherwise: leave out `start_one_shot()` and look for `data_ready()` as here. A look that
says yes also clears the flag, so read then, and not a turn later. A sensor that lost its
power for a moment goes on with the factory's settings, and nothing tells you.

Several sensors share one controller: give each its own `i2c_device`, with its address,
and its own `sensor`.

## Set a voltage

The DAC sits on SPI, and its bench is made the same way: a simulated controller, and the
model from `vtr/ti/testing/dac8830_model.hpp`, whose `volts(reference)` is what a meter on
the pin would show. The driver's header, `vtr/ti/dac8830.hpp`, knows the mode and the
clock it takes (`dac8830` is `vtr::ti::dac8830`).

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

// False: the voltage is no number or below 0 and the pin keeps what it has, or the write failed.
bool set_volts(auto& dac, double volts) {
  if (!(volts >= 0))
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
asked for 5.0000 V, the pin holds 4.0959 V
asked for -1.0000 V: refused, the pin holds 4.0959 V
```

The highest code is one step below the reference, which is where 5 V ends up. When a write
fails, the pin holds an unknown mix of old and new: `dac.code()` is then empty until a
write succeeds. Write again before you rely on the voltage.

- **The chip never answers.** It has no data output, so a write to a DAC that is not there
  succeeds. If the voltage matters, measure it.
- **The pin is not a supply.** Its output has no amplifier behind it: it can steer
  another circuit, and not drive a motor or a lamp. The reference needs a buffer, too,
  because the load on it changes with the code.
- After power-on the pin is at 0 V, and the chip wants 10 µs before the first write.

## When it goes wrong

A call returns its result or a `serial_bus::device_error`. The driver's own waits all end:
a sensor that never finishes costs `measure()` 142 ms at eight averages. A loop of
yours needs a bound of its own, like the 1000 turns above. `describe` puts an error into
words for the person in front of the program:

<!-- example: examples/ti_faults.cpp#why -->
```cpp
void report(const char* fault, auto& bus, auto& delay) {
  vtr::ti::tmp117::sensor sensor(bus, delay);
  const auto found = sensor.probe();
  const auto reading = found ? sensor.measure() : std::unexpected(found.error());
  std::printf("%-12s %s\n", fault, reading ? "a temperature" : describe(reading.error()));
}
```

`device_error` is `vtr::serial_bus::device_error`. `wrong_id` is another chip at the
address, and `bad_value` a reading outside -60 to 160 °C. `not_ready` comes from `probe()` when
the part does not finish starting, and from `measure()` when it does not finish a
conversion. After either, a refused address or a glitch, wait as long as your program can
afford, then `probe()` and `configure()` again: a sensor that lost its power has lost its
settings too. The texts are the same for every device on a bus, so say in yours which one
it was.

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
unplugged:   nobody answers at this address: check the wiring and the address pins
other part:  another part answers here, or nothing is connected: check the wiring
stuck:       the device did not get ready in time
nonsense:    the device gave a value that it never gives: check the wiring
bus glitch:  another controller took the bus, or a line is held low: look for a short, a missing pull-up or a stuck device
```

`report` is the function above, called once for each fault. An `i2c_controller<3>` takes
three parts, each at its address, all on one clock.

Time is simulated as well. A half-second conversion takes no time to test, and
`clock.now_us()` says how long your program would have waited.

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
