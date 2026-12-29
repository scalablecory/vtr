# Changelog: pico2

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `computer`: a Raspberry Pi Pico 2 as one object that is given the list of what a program
  uses (decision 0276), with `led` and `output`, and a simulated Pico 2 for a program's own
  tests.
- `input`, a pin that a task waits for; `i2c`, a bus with chips on it; `text`, a serial
  port for what the program says (`say`). The simulated board has chips on its I2C buses,
  and hears what is said.
- `pwm`, a pin that switches by itself, straight or `inverted`, and `watchdog`. A part of
  the list may name what it has in `common` with others.
- `i2s_out`, sound for an I2S amplifier (decision 0278), as an `i2s::output`: `play` of
  `i2s` takes it. The simulated board has an amplifier that takes the samples from the
  pins. New dependencies on `i2s` and `buffer`. Known hazard: a sound that is cut off
  clicks.
- `usb_text`, text over the USB cable that powers the board (decision 0280), and
  `usb_text_as` for a board with a number of its own. It goes on after the program's end,
  and with `watchdog` a panic's words are said after the restart. The simulated board has a
  computer at its cable. New dependency on `usb-device`. Known hazards: "A long
  computation while the computer meets the board", "The number that the computer sees".
- `usb_text` reads what somebody types: `read_line()` gives a line of up to 80 characters
  by value, `read()` a key, both also with a token that stops them. A part may have a
  `woke()`, which the computer calls after each sleep. Known hazard: "The board's own
  words as commands".
- `spi`, a bus with a select for each chip. The simulated board has chips on it. New
  dependency on `spi`. Known hazard: "An SPI chip that is selected before the program
  starts".
- `adc`, the voltage at a pin, and `temperature`, the chip's own. The simulated board has
  voltages and a temperature. New dependency on `adc`. Known hazard: "5 V at GPIO 26, 27
  or 28".
- A usage guide, whose first program talks over the cable.
- The list says each pin's level at rest (`rest.hpp`): until the program writes, and again
  after a panic, a fault or the end. The start-up sets it, also after the watchdog's
  restart; `started_the_board` tells whether a watchdog's restart was the cause.
- `start()` finds its way from the clocks that an earlier program left, stopped ones too.
- Known hazards: "Two names swapped", "An unmasked interrupt", "A program that hangs still
  decides", "A pin before the program starts", "A pin while the watchdog restarts the
  board", "A crystal that dies while the program
  runs", "A wait that holds the core".
