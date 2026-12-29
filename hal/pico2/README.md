# pico2

Status: experimental (0.1.0). Decisions 0276, 0278, 0280.

Names: target `vtr::pico2`, include `<vtr/pico2/...>`, namespace `vtr::pico2`.

A Raspberry Pi Pico 2 as one object, for who writes a program for it. The object is given
the list of all that the program uses, brings the chip up in the right order, and sleeps
while nothing is to be done. It is made of the chip's drivers
([rp2350](../rp2350/README.md)). The start-up and the file for the board come from
[rp2350-pico2](../../platforms/rp2350-pico2/README.md). [USAGE.md](USAGE.md) shows it in
use.

**It has not run on a board yet.** Its tests run it on register models that were written
from the chip's datasheet, and its sleep on QEMU's Cortex-M33. No real computer has met it
on its USB cable.

- One list, and one call that starts all of it: clocks at 150 MHz, the timer, each part.
- A pin that is named twice does not compile.
- The list says the level that a pin has when nobody decides: before the program writes,
  and again after a panic, a fault or the program's end.
- An input that a task waits for: a button, a sensor's signal.
- An I2C bus that hands out chips for the drivers that take an `i2c::chip`.
- An SPI bus, for the drivers that take an `spi::chip`, with a select for each chip.
- The voltage at a pin, one reading or a series, and the chip's own temperature.
- A pin that switches by itself, for a fan, a lamp's brightness or a servo.
- Sound for an I2S amplifier, which the chip sends by itself: a program that is late is
  heard as silence and told so.
- A watchdog, which starts the board anew when a task hangs.
- Text over the USB cable that powers the board: a computer sees a serial port, and any
  terminal shows what the program says, also what it said before the terminal was open.
- What somebody types there: a line, with `co_await text.read_line()`, or a key.
- Text on a serial wire. Both also say why a panic came.
- A start that fails throws, says what failed, stops what had started, and may be tried again.
- The processor sleeps between events, and no handler has to be written.
- A panic blinks the board's own lamp: a failed start by its number.
- A simulated Pico 2 that runs the same tasks and the same list in a test.

API: `vtr/pico2/computer.hpp` (`computer`), `vtr/pico2/pins.hpp` (`led`, `output`),
`vtr/pico2/input.hpp` (`input`), `vtr/pico2/i2c.hpp` (`i2c`, `i2c_error`),
`vtr/pico2/spi.hpp` (`spi`, `no_pin`), `vtr/pico2/adc.hpp` (`adc`, `temperature`,
`adc_error`), `vtr/pico2/i2s.hpp` (`i2s_out`), `vtr/pico2/pwm.hpp` (`pwm`),
`vtr/pico2/watchdog.hpp` (`watchdog`, `watchdog_error`), `vtr/pico2/usb_text.hpp`
(`usb_text`, `usb_text_as`), `vtr/pico2/text.hpp` (`text`), `vtr/pico2/text_sink.hpp`
(`say`), `vtr/pico2/start_error.hpp` (`start_error`), `vtr/pico2/testing/sim_pico.hpp`
(`sim_pico`), `vtr/pico2/testing/sim_usb.hpp` (`sim_computer`).

```cpp
static pico::computer computer(pico::led);
int vtr::platform::app_main() noexcept {
  auto [lamp] = computer.start();
  computer.run(blink(computer.time(), lamp));
  return 0;
}
```

Examples: [`blink.cpp`](../../platforms/rp2350-pico2/examples/blink.cpp), a whole program,
[`ti_lamp_pico2.hpp`](../ti/examples/ti_lamp_pico2.hpp), a thermometer, a button and a
lamp, [`i2s_tea_pico2.hpp`](../../libraries/platform/i2s/examples/i2s_tea_pico2.hpp), a
timer for tea with a bell, [`pico2_hello.hpp`](examples/pico2_hello.hpp), a first program
that talks over the cable, [`pico2_answers.hpp`](examples/pico2_answers.hpp), one that
does what is typed, [`pico2_warmth.cpp`](examples/pico2_warmth.cpp), one that tells how
warm its chip is, [`pico2_dimmer.cpp`](examples/pico2_dimmer.cpp), a knob and a lamp, and
[`pico2_crossing.cpp`](examples/pico2_crossing.cpp), the lights of a crossing, the last
three on the simulated board.

Standards: the RP2350 datasheet (resets 7.5, clocks 8.1, ticks 8.5, GPIO 9, PIO 11, UART
12.1, I2C 12.2, SPI 12.3, ADC 12.4, PWM 12.5, DMA 12.6, USB 12.7, timer 12.8, watchdog
12.9).

Untrusted input: what a computer sends over the USB cable (`usb_device_fuzz`)
Footprint gate: `pico2_blink_footprint`, `pico2_hello_footprint` (qemu-cortex-m)

## Files

- `include/vtr/pico2/computer.hpp`: `computer`, and `mapped_chip`, the real chip.
- `include/vtr/pico2/basic_computer.hpp`: `basic_computer`, the same over any chip.
- `include/vtr/pico2/parts.hpp`: `parts`, the list, and what a part of it is (`wiring`).
- `include/vtr/pico2/rest.hpp`: the level that a pin has when nobody decides, `low`,
  `high`.
- `include/vtr/pico2/pins.hpp`: `output`, `led`.
- `include/vtr/pico2/start_error.hpp`: why a start failed.
- `include/vtr/pico2/panic_lamp.hpp`: what the lamp shows after a panic.
- `include/vtr/pico2/input.hpp`: `input`, with edges and levels to wait for.
- `include/vtr/pico2/i2c.hpp`: `i2c`, a bus, and `i2c_error`.
- `include/vtr/pico2/spi.hpp`: `spi`, a bus with the select of each chip on it.
- `include/vtr/pico2/adc.hpp`: `adc`, the voltage at a pin, `temperature`, and
  `adc_error`.
- `include/vtr/pico2/i2s.hpp`: `i2s_out`, sound for an amplifier or a converter.
- `include/vtr/pico2/pwm.hpp`: `pwm`, an output that switches by itself, and `inverted`.
- `include/vtr/pico2/watchdog.hpp`: `watchdog`, and `watchdog_error`.
- `include/vtr/pico2/text.hpp`: `text`, a serial port for what the program says.
- `include/vtr/pico2/usb_text.hpp`: `usb_text`, the same over the USB cable, and what
  somebody types there.
- `include/vtr/pico2/last_words.hpp`: a panic's words, kept over the watchdog's restart.
- `include/vtr/pico2/text_sink.hpp`: `say`, and `console`, where a program's text goes.
- `include/vtr/pico2/testing/sim_pico.hpp`: the simulated Pico 2, and
  `testing/sim_wires.hpp`, the chips on its I2C buses and who hears its text;
  `testing/sim_spi.hpp`, the chips on its SPI buses; `testing/sim_adc.hpp`, the voltages
  at its pins and its temperature; `testing/sim_sound.hpp`, the amplifier, and the chip's
  PIO and DMA with their time; `include/vtr/pico2/testing/sim_usb.hpp`, the computer at
  its USB cable. `include/vtr/pico2/testing/detail/sim_pico_blocks.hpp`: which model is at
  which address.

## Ownership, interrupts, allocation

The computer is static, and holds its parts; what `start()` gives are references to them.
`i2c` and `spi` take the buffers of their transactions, 64 bytes each, from pages of
memory when they are first wanted; nothing else here allocates. The tasks of the program
do: their frames come from the default pool. The memory that `adc::measure` fills may be a
local of the task: a series that is given up writes nothing more into it.

`i2s_out` reads the memory that the program gives to `play` until `stop()` or the
computer's end returns. After a panic it reads on for what was queued, at most that
memory, and ends.

`computer.run` masks nothing and unmasks nothing: `start()` masks all interrupts, and they
stay so. The lines of the timer and of the parts are enabled in the interrupt controller, and
one that is pending ends the sleep. A program that unmasks them gets a panic.

`start()` holds the core until the crystal and the PLL run, about a millisecond by the
datasheet's figures.

### Errors

`start()` throws `io_failure` with a `start_error`: `pins`, `crystal`, `clocks`, `blocks`
or `timer`, or with a part's own error: `i2c_error::silent`, `watchdog_error::no_tick`,
`adc_error::silent`. The parts that had started are stopped, each output has the level of
the list, and it may be called again. Each has a number of blinks of the board's lamp. A
`start_error` comes before a serial port works, so the blinks are all there is; a part's
error is also said by the `text` or `usb_text` of the list, which starts first.

`run()` is `noexcept`: an exception that leaves its task is a panic. So are a second
`start()`, `run()` or a part by its name before it, and an SPI chip with a select that the
list does not have or a clock that the bus cannot give.

## Limits and frames

GPIO 0 to 29. One core. The timer's alarm reaches 35 minutes; a longer sleep is taken in
pieces. `run` has one frame of its own. A PWM period has 27 nanoseconds to 111
milliseconds, and the two outputs of one counter (GPIO 16 and 17, 18 and 19) share theirs.
The watchdog takes up to 16.7 seconds. A list has one `i2s_out`, which takes PIO0 and DMA
channels 0 and 1; 48,000 frames a second are exact, and 44,100 are 0.004 % slow.

`usb_text` keeps the last 1,024 characters for a terminal that is not open. For one that
reads too slowly, `say` holds the core for 2 ms at the most, and for a fifth of the time
over a longer while; then the oldest text goes, and a line says how much. A panic's first
500 characters outlive the watchdog's restart.

A typed line has up to 80 characters; a longer one is refused, and the terminal is told.
What is typed waits for 5 seconds after the last read, then it goes, and the next read
tells that. A program that reads has the reader's 320 bytes of memory; one that only says
has not.

An SPI bus runs from 10 kHz to 75 MHz, and a transaction has up to 64 bytes. A pin
measures 0 to 3.3 V, and a series has 733 to 500,000 readings a second.

## Known hazards

- **Two names swapped**: in `auto [fan, heater] = computer.start()` the names stand in the
  order of the list. Two outputs in the wrong order compile. `computer[fan]` has the name
  beside the pin.
- **An unmasked interrupt**: a program that unmasks interrupts panics with the first one.
- **A program that hangs still decides**: its pins stay as it left them, and a PWM pin
  goes on by itself, so a heater stays as warm as it was set. Put `watchdog` in the list
  and start it in the task whose work matters. Two tasks that both start it hide each
  other's hang. A program that hangs before the first `start`, as in a constructor, is not
  restarted; its pins have their levels of the list then.
- **A pin before the program starts**: after power-on nothing drives it but the chip's
  weak pull-down. A heater or a motor needs a resistor on the board that pulls its input
  to the safe side.
- **An SPI chip that is selected before the program starts**: its select is low until the
  start-up has run. The chip hears no clock then. Where it must not be selected, a
  resistor of 10 kOhm from the select to 3V3 keeps it high.
- **5 V at GPIO 26, 27 or 28** can destroy the chip, once `adc` has made it a pin that
  measures. The most is 3.3 V.
- **A pin while the watchdog restarts the board** goes on driving the level that it had at
  that instant, and no resistor changes that. One that PWM switches may stand high,
  however short its pulses were. The program's start-up ends it: before any constructor it
  puts each pin at its level of the list. When a program has computers of two different
  lists, it pulls the pins down instead, until `start()`.
- **A crystal that dies while the program runs** takes the program's timer along, and the
  watchdog, which counts by the same crystal: the program sleeps for ever, its pins as it
  left them. What must not go on then needs a guard outside the chip.
- **A wait that holds the core**: `clock().wait_us` and a long computation keep every
  other task waiting. So does each I2C and SPI transaction, although it is awaited: 0.12
  ms for a register of two bytes at 400 kHz on I2C, 32 microseconds for four bytes at 1
  MHz on SPI. A `say` holds it while its text is longer than the 32 characters that the
  port keeps, 87 microseconds for each more: beside a sound with 20 ms of memory, a line
  of 140 characters is in time and one of 155 is a gap.
- **A sound that is cut off clicks**: `stop()`, the program's end and a panic are silence
  at once, wherever the sound is. Let it fade before; `i2s`'s guide shows a bell that
  does.
- **A long computation while the computer meets the board**: `usb_text` answers while the
  program waits and at the end of each line it says. A computer waits 50 ms for an answer,
  and gives up after some tries. Start such work a second after `start()`, or let it wait
  now and then.
- **The board's own words as commands**: a program on the computer may switch the port's
  echo on while it is open. The board then hears up to about a hundred of its own lines,
  stops listening, and says so. Give no command that does harm a name that the program
  also prints as a line.
- **The number that the computer sees**: `usb_text` shows 1209:0001, a test number that
  anybody may use at a desk. A board that you give away needs a number of its own
  (`usb_text_as`).

## Not supported

- The Pico 2 W's lamp, which its radio chip switches. Its panics show nothing.
- The second core, the RISC-V cores, and the chip's deep sleep.
- An SD card on SPI: it wants ones while the program reads, blocks of 512 bytes, and 74
  clocks before its first select, which this bus does not give.
- Sound in, from a microphone, and a second sound out.
- Hiding what is typed, for a password: the board shows each line. What is typed on the
  serial wire of `text`. Over USB, anything but text.

### What the first board has to show

Nobody has seen these; each is an assumption of the code or a promise that is not made:

- A computer meets the board, on Windows, Linux and macOS, and a terminal shows the text.
- On Windows, whether what was kept comes first. Its driver may read before a terminal is
  open, and the text would be gone.
- On Linux, whether ModemManager, where it runs, takes the port for a modem and reads.
- The words of a panic after the watchdog's restart. The datasheet does not say that the
  memory keeps them through it, nor that the boot ROM leaves that place alone.

## Verification

- `pico2_computer_test` (16 cases): blinking to the microsecond, the clocks, an output
  before the clocks, each failure of a start and the start after it, the parts that are
  stopped when a later one fails, what an earlier program left behind, waits around the
  time that arming takes, sleeps longer than the alarm's reach, one that nothing can end,
  the panics, and the lamp's blinks.
- `pico2_spi_test` (14 cases): what a chip hears and answers at which pins and how fast.
- `pico2_adc_test` (14 cases): voltages, series and the temperature.
- `pico2_refused_0` to `pico2_refused_12`: lists that the compiler must refuse, and one
  that it must take.
- `pico2_wires_test` (20 cases): `input` through the GPIO contract, presses in a sleep and
  while the core is held; `i2c` at several pins and two rates in the time that the bus
  takes, a chip that is absent, two at once, a clock held low; `text` out of each of its
  pins, in time, and a failed start that is said.
- `pico2_pwm_test` (13 cases): a pin's duty before, after and at the end, inverted ones
  and ones that rest high, two pins of one counter, a change that sleeps until its period
  begins; the watchdog in time, late, and with a time that it cannot count.
- `pico2_ends_test` (14 cases): the pins after a panic, after the end, and after the
  watchdog's restart at twenty instants of a PWM signal; a debugger that holds the other
  core, a timer that stands still, a start that is tried again, and one that is missing;
  what a debugger's restart leaves running, clocks that were switched off or lost their
  source, a second core that does not stop, and a pin that a reset has frozen.
- `pico2_sound_test` (12 cases): an amplifier takes the samples from the pins bit by bit,
  and they are compared with those that the program made, over random lateness; a line of
  text beside a sound; `stop()`, the computer's end, a panic, the watchdog's and a
  debugger's restart and a later part that fails, each in the middle of a sound; other
  pins, rates and widths; what a list refuses.
- `pico2_usb_text_test` (21 cases): a simulated computer meets the board and reads what
  was said before and after it opened the port; a slow reader, one who stops, and one
  beside a sound and a watchdog; a start that fails, and a timer that stops; a panic's
  words, read at once and after the watchdog's restart, of the first of several ends, of
  another build, cut at their limit, and memory that holds noise.
- `pico2_typing_test` (13 cases): whole programs that read what is typed at the simulated
  computer; the rules of a line are tested in `usb-device`.
- `pico2_answers_runs`, `pico2_hello_runs`, `pico2_named_runs`, `pico2_warmth_runs`,
  `pico2_dimmer_runs` and `pico2_crossing_runs`: what the examples print.
- `rp2350_pico2_examples_test` and `pico2_start_ok_qemu` of the platform, and
  `i2s_pico2_test`, the sound of `i2s`'s guide.
- The mutations: `tests/mutations.json`.

## Benchmarks

`pico2_bench` times one sleep and one turn of a blinking task on the simulated board, whose
own work is nearly all of it, so it finds a change and says nothing about the chip. AMD Ryzen
9 5950X, GCC 14, a busy machine (load average 29): 58 and 98 microseconds. What a task and an
exception cost the processor is in
[rp2350-pico2](../../platforms/rp2350-pico2/README.md#benchmarks)'s table.
