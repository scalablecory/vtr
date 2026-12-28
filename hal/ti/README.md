# ti

Status: experimental (0.1.0). Decisions 0025, 0036.

Names: target `vtr::ti`, include `<vtr/ti/...>`, namespace `vtr::ti`.

Texas Instruments parts on SPI and I2C, as the GPSDO HAT uses them: the DAC8830 16-bit
DAC (the coarse and fine control-voltage DACs) and the TMP117 temperature sensor (three,
at the OCXO, the TCXO and the reference). Header-only drivers over `serial-bus`
endpoints: a board's SPI and I2C controllers or the simulated ones in the tests. Nothing
here knows a board: chip selects, addresses and the bus clock come from the composition.
[USAGE.md](USAGE.md) shows it in use.

- DAC8830: one 16-bit write per update; the code kept, and forgotten when a write fails.
- TMP117: identity and EEPROM-load checks, configuration checked by `valid()` and read
  back, one-shot and continuous conversions, readings checked for plausibility, soft
  reset; every wait bounded.

API:
- `vtr/ti/dac8830.hpp` (`vtr::ti::dac8830`): `dac<Spi>`: `write(code)` sends the 16-bit
  word MSB first in one transfer; `code()` is the code the output holds if known (the
  last write that succeeded; none before the first, and none after a failed write, since
  a cut word leaves the latch holding a mix of two words). `spi_mode_required` (mode 0)
  and `max_hz` (50 MHz) for the binding; `volts(code, vref)`.
- `vtr/ti/tmp117.hpp` (`vtr::ti::tmp117`): `sensor<I2c, Delay>`: `probe()` (Device_ID low
  12 bits 0x117, else `wrong_id`; then EEPROM_Busy polled clear: writes during the POR
  load are ignored by the part), `configure(config)` (`config::valid()` first, else
  `out_of_range` before the bus; mode, CONV, AVG, DR/Alert, read back: `verify_failed`),
  `start_one_shot()`, `data_ready()`, `read()` (refuses the reset value 0x8000 as
  `not_ready` and anything outside -60 to +160 °C as `bad_value`), `measure()` (one-shot,
  waited for), `soft_reset()`. `decode_temperature(bytes)` is the parser,
  `temperature::celsius()` and `millicelsius()` the units (7.8125 m°C per LSB).
- `vtr/ti/tmp117_thermometer.hpp`: `thermometer(chip, timers)` for a program of tasks, on
  a chip of any `i2c::controller`: `co_await latest(config)` is the newest reading of a
  sensor that converts by itself, which it sets up first when it has to: a new sensor or
  one that lost its power; `empty` when there is none since the last look.

Examples: `examples/ti_thermometer.cpp` (a TMP117 read, waiting), `examples/ti_loop.cpp`
(read from a program's own loop), `examples/ti_voltage.cpp` (the DAC8830 set in volts),
`examples/ti_faults.cpp` (each failure and what to do about it), `examples/ti_lamp.hpp` (a
lamp that warns of heat, with a button), `examples/ti_lamp.cpp` (on models, through its
faults), and [its program for a Raspberry Pi Pico
2](../../platforms/rp2350-pico2/examples/heat_lamp.cpp), which has not run on one.

Untrusted input: the TMP117's register bytes, fuzzed by `ti_tmp117_fuzz`.
Footprint gate: `ti_footprint`.

## Files
- `include/vtr/ti/dac8830.hpp`: the DAC8830 driver.
- `include/vtr/ti/tmp117.hpp`: the TMP117 registers, configuration word and its
  `valid()`, reading decoder and driver.
- `include/vtr/ti/tmp117_thermometer.hpp`: the TMP117 for a task.
- `include/vtr/ti/testing/dac8830_model.hpp`, `include/vtr/ti/testing/tmp117_model.hpp`:
  the register models, for the tests of programs that use the parts.
- `tests/ti_test.cpp`, `tests/ti_tasks_test.cpp`, `tests/ti_lamp_test.cpp`: the drivers
  over the models; the models under a program's own tasks; the lamp of the examples.
- `tests/ti_thermometer_test.cpp`, over the bench in `tests/bench.hpp`: the thermometer.
- `tests/ti_lamp_pico2_test.cpp`: the lamp's program on the simulated Pico 2.
- `tests/mutations.json`: the mutations the tests kill.

### Where it lives, and why
`hal/ti`, a driver component named for the vendor, as `hal/arm` (Arm IP blocks) and
`hal/cadence` are. The drivers name a device and its register map, which decision 0025
puts in `hal/` (kind `driver`), but no OS or MCU: they take their bus through the
`serial-bus` concepts (decision 0036: "Buses ... get a controller concept and a device
concept", in `libraries/platform/`). One component per vendor rather than per part
follows the existing pattern and keeps the gates per vendor; the HAT's other parts are
`hal/sciosense` (AS6500) and `hal/skyworks` (Si534x). The GPSDO HAT's twin
(`platforms/rp2350-gpsdo-hat/tests/twin.hpp`) uses the register models too.

### Register models
- `testing::dac8830_model`: a 16-bit shift register clocked while CS is low, moved into
  the latch at CS rising whatever it holds (a short word leaves old bits, SLAS449D
  "Power-On Reset"); counts transfers in another SPI mode, faster than 50 MHz, or not 16
  bits.
- `testing::tmp117_model`: registers 0x00 to 0x08 and 0x0F behind the pointer, MSB first;
  a 1.5 ms POR load with EEPROM_Busy set and configuration and limit writes ignored;
  15.5 ms per averaged conversion; Data_Ready set at the end and cleared by reading the
  configuration or temperature register; one-shot returning to shutdown; continuous mode
  on its cycle (Table 7-7); soft reset reloading the factory values in 2 ms; writes with
  the EEPROM unlocked counted as programming. Faults: another Device_ID, conversions that
  never finish, an EEPROM that stays busy, an address that is NAKed.

## Ownership, cancellation, allocation
`dac` and `sensor` allocate nothing. They hold pointers to their endpoint and delay, which
must outlive them. Each of their calls is synchronous; nothing is left in flight to
cancel.

`thermometer` owns its chip's binding and refers to the timers. Each `latest()` allocates
one coroutine frame, and nothing else but what the bus takes for a transaction. It takes
no stop token: it ends by itself, after ten milliseconds and seven transactions at the
most when the sensor is there. A call that is destroyed while it waits leaves the
thermometer usable.

## Limits and frames
TMP117 waits: `measure` at most 17.5 ms x the averaged conversions (SNOSD82D 6.5's worst
case), the EEPROM load at most 10 ms, the soft reset 2 ms and then the EEPROM bound. A
wait looks at once, then after each `poll_us`, and for the last time when its bound is
over; a look that comes early reads "not yet" and disturbs nothing (7.5.1.1, 7.6.3). A bus
error ends a wait at once (no retry). `latest`, the one coroutine, waits for the bus and
for a sensor that is loading its EEPROM: a look every millisecond, at most ten after the
first. Its frame takes 368 bytes on a Pico 2 (GCC 16.1, `-Os`).

## Known hazards
- **Blocking waits.** `measure()` blocks for the whole conversion (15.5 ms, or 124 ms at 8
  averages) through the delay. A program of tasks uses `thermometer`, one with a loop of
  its own `start_one_shot`, `data_ready` and `read`.
- **The DAC8830's output is unknown after a failed write.** The driver says so
  (`code()` empty) but does not rewrite by itself; the caller (the two-DAC actuator, L5)
  must rewrite before relying on the output.
- **A DAC8830 that is not there takes every write.** The part has no data output, so
  `write` succeeds on a loose wire or an empty footprint, and `code()` holds the code.
- **A TMP117 that lost its power for a moment converts with the EEPROM's settings again.**
  In continuous mode `data_ready` and `read` do not report it: the readings are good,
  their cycle and averaging are the factory's. `latest` compares the settings at each look
  and sets the sensor up again; `measure` and `start_one_shot` write the averaging each
  time.
- **Neither driver has met its part.** The models are this library's reading of the data
  sheets.

### Datasheet questions
- TMP117: the data sheet says that a read of the configuration or the temperature clears
  Data_Ready and does not say what a write does (Table 7-6). The driver assumes that a
  write leaves it set, and reads before each one-shot; the model does the same.
- TMP117: the temperature range accepted (-60 to +160 °C) is wider than the part's
  operating range (-55 to +150 °C) so a reading at the edge is not refused; a die beyond
  it reports a value the driver refuses as `bad_value`. Whether the part ever reports
  outside its range is not stated.
- TMP117: Device_ID's revision field reads "R-x" with reset 0h; the driver accepts any
  revision and checks DID[11:0] only.

## Not supported
- The TMP117's alert limits, therm mode, offset register, EEPROM programming and the
  general-call reset; the SMBus alert response.
- The DAC8831 (bipolar output, LDAC).

## Verification
- `ti_test`: the DAC's word, its full range and what a cut write leaves; the TMP117's
  identity, start-up load, configuration, conversions and readings, each with its bound
  and its refusals; bus errors from every operation. Case by case:
  [tests/README.md](tests/README.md).
- `ti_thermometer_test`: what a task's look at the TMP117 finds, does and says, with each
  fault of the model and of the bus.
- `ti_tmp117_fuzz`: a sensor whose every byte and acknowledgement comes from the input;
  every operation ends within its bound of waits and every reading returned is plausible.
- `ti_tasks_test`: a task of the program reads the TMP117's model, sees it unplugged and
  sets the DAC8830's, through `i2c::immediate` and `spi::immediate`.
- `ti_lamp_test`: the example's lamp stays lit in the heat when its button's contacts open
  and close for ever, and is lit when its program ends, also by an exception.
- `ti_lamp_pico2_test`: its program for a Pico 2 on the simulated board, for thirteen
  seconds with a button, a sensor that comes off and the text on the wire; with a crystal
  that does not start; and with a timer that stops, or a task that hangs alone with the
  lamp lit, which the watchdog ends.
- Mutations: `tests/mutations.json` (`tools/mutate.py --spec`), each killed by the test
  that it names.

## Benchmarks
`ti_bench` (a DAC write, a TMP117 read, over a bus that answers at once): 0.2 and 0.1
ns, below what the harness resolves (the compiler folds a call to a bus that answers at
once). 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned),
linux-clang (clang 20, optimized), under the measurement lock on a quiet machine
(1-minute load 0.99 to 1.14, no other work), `tools/bench/collect.py --runs 5 ti_bench`,
fastest median of five.
