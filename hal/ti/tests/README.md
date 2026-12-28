# ti: what the tests cover

`ti_test` runs both drivers against the register models beside it:

- DAC8830: writes MSB first in mode 0, the full code range, a cut write (the latch holds a
  mix; `code()` is forgotten; a rewrite restores it), a failure after the word.
- TMP117, starting: identity (another part refused, another revision accepted), absence,
  the EEPROM load waited for and its bound.
- TMP117, configuration: read back, a write during the POR load caught, a configuration
  `valid()` refuses rejected before the bus (a cycle over 7, a mode or averaging past its
  enumerators), soft reset.
- TMP117, readings: one-shot and continuous conversions, negative temperatures,
  conversions that never finish (bounded), the reset value and implausible readings,
  Data_Ready clearing, an earlier result not taken for the new one, three sensors on one
  bus.
- Bus errors from every operation, and no spin on a failing bus.

`ti_thermometer_test` awaits `tmp117::thermometer::latest` over the TMP117's model, with
one time for the program and the part: set up at the first look, each value given once,
missing at the start and plugged in later, without power between two looks, another part
left alone and exchanged for the sensor, a failure at each transfer of the set-up, a start
that never ends, settings that do not stay, and the name of each failure of a controller.

`ti_tasks_test` has no driver of this library in it. It puts the two models on the simulated
controllers of `serial-bus`, those under `i2c::immediate` and `spi::immediate`, and lets a
task read a temperature, meet a sensor that is unplugged, and set one DAC of two.
