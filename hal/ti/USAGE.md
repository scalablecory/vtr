# ti: temperature in, voltage out, on TI chips

A TMP117 reads a temperature in steps of 0.008 degrees, and a DAC8830 holds a voltage in
one of 65536 steps. Each hangs on a few wires and a data sheet. This library has read the
data sheets: you write `measure()` and `write(code)`, and you can write and test the whole
program before the board exists.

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
}

// The bench: a room, a finger on the sensor, a loose wire.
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
  part.nak = true;
  show_temperature(bus, clock);
}
```

<!-- output: examples/ti_thermometer.out -->
```text
21.50 C
31.25 C
no TMP117 answers
```

A room, a finger on the sensor, a loose wire. The driver believes it is talking to a real
part: it checks the identity, waits for the start-up, starts a conversion and polls for
the result, and the model takes as long over each as the data sheet says.

On a board, only the bench goes. `bus` becomes a `serial_bus::i2c_device` on that board's
I2C controller, as the bench has it on the simulated one, and `delay` anything with
`wait_us(n)`. `hal/rp2350` has both for the RP2350; for another chip, a controller is a
class with one function, `write_read(address, write, read)`. Link `vtr::ti`.

## Read it without stopping the program

`measure()` waits, 124 ms at the usual eight averages. A program with other things to do
starts the conversion and looks in on it.

<!-- example: examples/ti_loop.cpp#loop -->
```cpp
if (!sensor.probe() ||
    !sensor.configure(
        {.conversion_mode = tmp117::mode::shutdown, .average = tmp117::averaging::x32}) ||
    !sensor.start_one_shot())
  return 1;
for (int turn = 1;; ++turn) {
  clock.advance(1000); // the rest of the program: a millisecond of it each turn
  const auto ready = sensor.data_ready();
  if (!ready)
    return 1; // the bus failed
  if (*ready) {
    if (const auto reading = sensor.read())
      std::printf("%.3f C, after %d turns of the loop\n", reading->celsius(), turn);
    break;
  }
}
```

<!-- output: examples/ti_loop.out -->
```text
-4.125 C, after 496 turns of the loop
```

Averaging 32 conversions takes half a second and quiets the last digit, and the loop
turned 496 times meanwhile. `tmp117` is short for `vtr::ti::tmp117`; `sensor`, `bus` and
`clock` are made as in the first program.
For a reading every second without asking, configure `mode::continuous`.

## Set a voltage

The DAC sits on SPI. Its header, `vtr/ti/dac8830.hpp`, knows the mode and the clock it
takes (`dac8830` is `vtr::ti::dac8830`); `controller` is the board's, and `chip_select`
the wire you put it on.

<!-- example: examples/ti_voltage.cpp#bus -->
```cpp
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

Every call returns the reading or a `serial_bus::device_error`, and every wait ends: a
dead sensor costs a bounded time, never a hung program.

<!-- example: examples/ti_faults.cpp#why -->
```cpp
const char* why(device_error e) {
  switch (e) {
  case device_error::nak_address:
    return "nothing at this address: check the wiring and the address pin";
  case device_error::wrong_id:
    return "another part answers at this address";
  case device_error::not_ready:
    return "the sensor answers but never finishes a conversion";
  default:
    return "the bus failed: try again";
  }
}
```

`device_error` is `vtr::serial_bus::device_error`. After a refused address or a glitch,
pause, then `probe()` and `configure()` again: a sensor that lost its power has lost its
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

controller.inject(
    {.transaction = controller.transactions(), .error = vtr::serial_bus::bus_error::arbitration});
report("bus glitch:", bus, clock);
```

<!-- output: examples/ti_faults.out -->
```text
healthy:     a temperature
unplugged:   nothing at this address: check the wiring and the address pin
other part:  another part answers at this address
stuck:       the sensor answers but never finishes a conversion
bus glitch:  the bus failed: try again
```

`i2c_controller<3>` takes three parts, each at its address, all on one clock. For the DAC
the bench is `serial_bus::sim::spi_controller` with a `vtr::ti::model::dac8830_model` from
`tests/dac8830_model.hpp`, whose `volts(reference)` is what a meter on the pin would show.

Time is simulated as well. A half-second conversion takes no time to test, and
`clock.now_us()` says how long your program really waited.

What the model shows is that your program is right about the data sheet. It says nothing
about pull-up resistors, noise or a sensor warmed by its neighbour.

## Where it stands

Grade: **informed demo**.

The drivers are thorough about what a bus can do to them. They have run on models only,
not yet on the chips, and the models are not yet yours to use.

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
