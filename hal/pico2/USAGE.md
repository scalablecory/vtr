# pico2: programs for a Raspberry Pi Pico 2 that talk to your computer

You have a Pico 2 and the cable that powers it. This library makes the board one object in
your program: you list what the program uses, and one call starts all of it. With
`usb_text` in the list, what the program says appears in a terminal on your computer, over
the same cable. The board needs no adapter, and your computer no driver to install. If you
want to write to the chip's registers yourself, [`rp2350`](../rp2350/USAGE.md) is the
better start.

No board has run it yet, and no real computer has met it: all below was run on a simulated
Pico 2, with a simulated computer at its cable.

## A first program

The board's lamp blinks, and the program says so. It has two files, so that the same lines
run on the simulated board too. The short one starts the program on the real board:

<!-- example: examples/pico2_hello_board.cpp -->
```cpp
// pico2_hello.hpp over the real chip. The main of platforms/rp2350-pico2/examples/hello.cpp calls
// it, and the build makes the file for the board of both. It has not run on one.
#include "pico2_hello.hpp"

#include <vtr/pico2/computer.hpp>

void hello_on_pico2();

static vtr::pico2::computer computer(hello::wires);

void hello_on_pico2() { hello::run(computer); }
```

The other is the program:

<!-- example: examples/pico2_hello.hpp -->
```cpp
// A first program for a Raspberry Pi Pico 2: its lamp blinks, and the computer at its USB cable
// reads about it. pico2_hello.cpp runs it on a simulated board, pico2_hello_board.cpp on a real
// one.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>
#include <vtr/time/time.hpp>

namespace hello {

namespace pico = vtr::pico2;

// All that the program uses of the board: its lamp, and the cable that powers it.
constexpr pico::parts wires(pico::led, pico::usb_text);

vtr::task<void> blink(auto& time, auto& lamp) {
  for (;;) {
    lamp.write(true);
    pico::say("The lamp is on.");
    co_await time.sleep_for(vtr::time::seconds(1));

    lamp.write(false);
    pico::say("The lamp is off.");
    co_await time.sleep_for(vtr::time::seconds(1));
  }
}

void run(auto& computer) {
  auto [lamp, text] = computer.start(); // in the order of the list
  computer.run(blink(computer.time(), lamp));
}

} // namespace hello
```

A [main of three lines](../../platforms/rp2350-pico2/examples/hello.cpp) calls it.
[`rp2350-pico2`](../../platforms/rp2350-pico2/README.md) shows how it is built, and how
the `.uf2` file gets onto the board. On the simulated board, somebody opens a terminal two
and a half seconds after the start, and reads for three:

<!-- output: examples/pico2_hello.out -->
```text
The lamp is on.
The lamp is off.
The lamp is on.
The lamp is off.
The lamp is on.
The lamp is off.
0 faults
```

The first lines were said before the terminal was open. The board keeps the last 1,024
characters for whoever comes, and never waits for them: on a phone charger the lamp blinks
just the same.

`blink` is a task. `co_await time.sleep_for(...)` lets the processor sleep, or another
task run, until the time is over. A task's memory comes from a pool that the start-up
makes. Link `vtr::rp2350-pico2`, which has this library with it.

### Read it on your computer

Plug the board in. The computer sees a serial port, "Pico 2 (test number)":

| Your computer | Where the port is | Open it with |
|---|---|---|
| Linux | `/dev/ttyACM0`. If you may not open it, add yourself to the group that owns it, often `dialout` | `screen /dev/ttyACM0` |
| macOS | `/dev/cu.usbmodem` and some characters | `screen /dev/cu.usbmodem*` |
| Windows 10 or later | a `COM` number, in the Device Manager under "Ports (COM & LPT)" | `putty -serial COM5`, with your number |

`screen` ends with Ctrl-A, then K. The port has no speed to set: whatever a terminal asks
for is right.

**When the board starts anew, open the port again.** The computer sees the board leave and
come back, and most terminals do not follow. On Linux it may come back as `/dev/ttyACM1`
while the old terminal is still open.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Tell it what to do

The same terminal takes what you type. This program switches the lamp, and tells how warm
its chip is:

<!-- example: examples/pico2_answers.hpp -->
```cpp
// A Raspberry Pi Pico 2 that does what you type: its lamp, and the temperature of its chip.
// pico2_answers.cpp runs it on a simulated board, pico2_answers_board.cpp on a real one.
#pragma once

#include <vtr/charconv/floating.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>

namespace answers {

namespace pico = vtr::pico2;

// All that the program uses of the board.
constexpr pico::parts wires(pico::led, pico::temperature, pico::usb_text);

vtr::task<void> say_temperature(auto& chip) {
  const auto degrees = co_await chip.read_celsius();
  if (degrees)
    pico::say("The chip has ", vtr::charconv::fixed(*degrees, 0), " degrees Celsius.");
  else
    pico::say(describe(degrees.error()));
}

vtr::task<void> answer(auto& lamp, auto& chip, auto& text) {
  for (;;) {
    const auto line = co_await text.read_line();
    if (line == "lamp on") {
      lamp.write(true);
      pico::say("The lamp is on.");
    } else if (line == "lamp off") {
      lamp.write(false);
      pico::say("The lamp is off.");
    } else if (line == "temperature") {
      co_await say_temperature(chip);
    } else {
      pico::say("Type lamp on, lamp off, or temperature.");
    }
  }
}

void run(auto& computer) {
  auto [lamp, chip, text] = computer.start(); // in the order of the list
  computer.run(answer(lamp, chip, text));
}

} // namespace answers
```

<!-- output: examples/pico2_answers.out -->
```text
hello
Type lamp on, lamp off, or temperature.
lamp on
The lamp is on.
temperature
The chip has 27 degrees Celsius.
(The lamp is lit.)
--- the script
temperature
The chip has 41 degrees Celsius.
0 faults
```

`read_line` gives a line when you press Enter, up to 80 characters. The board shows what
you type, since a terminal does not, and Backspace works. So a password would be shown
too. `text.read()` gives one key at once, and shows nothing.

A line comes whole or not at all. When the program was busy and a part of it is lost, the
terminal says so, and nothing is done.

A program on the computer can make the port send the board's own words back to it, and
some may be obeyed before the board notices. So give no command that does harm a name that
your program also prints as a line.

### From a script

A script writes its line to the port, as `printf 'temperature\n' > /dev/ttyACM0` does, and
reads the port. It gets its own line first and the answer after it, as below
`--- the script` above. What the program said while nobody was reading comes before both.

On Linux, run `stty -F /dev/ttyACM0 raw -echo` first, and again whenever the board has
started anew. Without it Linux sends the board's own words back to it, and a board that
notices does not listen until the port is opened again.

## Tell how warm the chip is

The chip has a thermometer inside, so this needs nothing but the board and its cable. The
program tells the temperature every second, and its lamp is lit above 40 degrees:

<!-- example: examples/pico2_warmth.cpp#warmth -->
```cpp
constexpr pico::parts wires(pico::led, pico::temperature, pico::usb_text);

// Tells every second how warm the chip is. The lamp is lit above 40 degrees.
vtr::task<void> watch(auto& time, auto& lamp, auto& chip) {
  for (;;) {
    const auto degrees = co_await chip.read_celsius();
    if (degrees) {
      lamp.write(*degrees > 40);
      pico::say(vtr::charconv::fixed(*degrees, 0), " degrees Celsius");
    } else {
      pico::say(describe(degrees.error()));
    }
    co_await time.sleep_for(vtr::time::seconds(1));
  }
}
```

On the simulated board, the chip gets warmer after the second reading:

<!-- output: examples/pico2_warmth.out -->
```text
27 degrees Celsius
27 degrees Celsius
41 degrees Celsius
(The lamp is lit.)
0 faults
```

The chip is warmer than the room, and its sensor can be wrong by some degrees. It is good
for "warmer than before". Link `vtr::charconv` too, which writes the number.

## Measure a voltage

This knob dims the board's lamp. It is a potentiometer of about 10 kOhm between 3V3 and
AGND, with its middle at GPIO 26:

<!-- example: examples/pico2_dimmer.cpp#dimmer -->
```cpp
constexpr pico::parts wires(pico::adc<26>, pico::pwm<25>); // the knob, and the board's lamp

// The lamp gets as bright as the knob is turned.
vtr::task<void> follow(auto& knob, auto& lamp) {
  const auto volts = co_await vtr::adc::read_volts(knob);
  if (volts)
    (void)co_await lamp.apply(vtr::pwm::duty(1'000, *volts / vtr::adc::most_volts(knob)));
}
```

<!-- output: examples/pico2_dimmer.out -->
```text
0.00 V at the knob: the lamp is on for 0 % of the time
1.10 V at the knob: the lamp is on for 33 % of the time
3.27 V at the knob: the lamp is on for 100 % of the time
0 faults
```

GPIO 26, 27 and 28 measure between 0 and 3.3 V. **5 V at one of them can destroy the
board.** Call `follow` in a loop that sleeps some milliseconds, and link `vtr::adc` and
`vtr::pwm` too.

The board compares with its own supply, which is not exact: expect one or two percent.
With a meter at pin 35 you can tell it the true value once: `knob.set_reference(3.262f)`.
`vtr::adc::measure` takes a whole series, of 733 to 500,000 readings a second
([`adc`'s guide](../../libraries/platform/adc/USAGE.md)).

### Ask a chip over SPI

`pico::spi<18, 19, 16, 17>` in the list is a bus: SCK, MOSI, MISO, and the pin at the
chip's select. `bus.chip(17, 1'000'000)` is that chip, at the fastest clock in Hz that it
bears, and [`spi`'s guide](../../libraries/platform/spi/USAGE.md) shows how to ask it. An
SD card does not work on it.

## Give the board a name

A computer can show the board under a name of yours:

<!-- example: examples/pico2_named.cpp#name -->
```cpp
inline constexpr vtr::usb_device::identity mine{
    .vendor = 0x1209, .product = 0x0001, .maker = "me", .name = "my lamp"};
constexpr pico::parts wires(pico::led, pico::usb_text_as<mine>);
```

<!-- output: examples/pico2_named.out -->
```text
me
my lamp
```

1209:0001 is a number for tests at a desk, and `usb_text` has it too. A board that you
give away or sell needs a number of its own. A project with open sources can ask
[pid.codes](https://pid.codes) for one.

## When it goes wrong

A failure that nobody catches ends the program: every pin goes to the level that your list
gives it, the lamp blinks fast, and the board says why. With `usb_text` those words wait
in the board until you open a terminal, also minutes later.

With `pico::watchdog` in the list, and once your program has called `dog.start()`, the
board starts anew instead. The next program then says the last words of the one before,
under the line `[said before the board started anew:]`. It says them also when your
terminal had shown them, since the restart closes the port. When a program fails again and
again, and nobody reads in between, the board keeps the first failure: the later ones
often only follow from it. The words of a program that you have replaced meanwhile come
under `[said by a program here before this:]`.

Some 450 characters of them are kept, and `[...]` stands where the rest is gone. Of a long
trace these are the failure and the calls next to it.

Two ends have no words. A program that hangs until the watchdog ends it has said nothing
about it. And before `start()` has returned there is mostly the lamp alone.

| What you see | Why, and what to do |
|---|---|
| no port appears | the cable may be one that only charges. Or the program computes: while the computer meets the board, it waits 50 ms for an answer. Let the program wait (`co_await`) now and then, at least in its first second |
| the port is there, and no text comes | the terminal does not say that it is there: switch on "DTR" in it, or pull the plug and put it back |
| `[214 characters are missing here]` | more was said than the board keeps, or your terminal reads too slowly. The oldest lines went |
| `[this port sends back what the board says, ...]` | on Linux, a program opened the port and left its echo on. Open it with `screen`, or run `stty -F /dev/ttyACM0 raw -echo` |
| `[some of what was typed is lost: ...]` | more was typed than the board keeps, or the program did not ask for a line for more than 5 seconds. Type the line again |
| the lamp blinks in groups with a pause between them | `start()` failed. [The number of blinks](../../platforms/rp2350-pico2/README.md) says at what. The first four causes come before any text can |
| the lamp blinks fast | a failure that nobody caught, or a check that did not hold: open a terminal and read which |
| a pin is named twice in the list | the program does not compile |

`start()` throws `vtr::io_failure`. You may catch it and call `start()` again; text said
by then is kept for the terminal.

Text never stops your program for long. For a terminal that reads slowly, `say` waits at
most 2 ms at once, and over a longer while a fifth of the time. A sound and a watchdog in
the same list have their time.

## Testing your program

`sim_pico` is a Pico 2 without the board, and `sim_computer` what is at its cable. Put the
program's tasks and its list in a header, as above, and run them on either:

<!-- example: examples/pico2_hello.cpp#computer -->
```cpp
vtr::task<void> somebody(pico::testing::sim_pico& board, pico::testing::sim_computer& pc) {
  co_await pc.wait(milliseconds(100)); // the plug is in
  const bool met = co_await pc.meet(); // the computer asks what it is
  co_await pc.wait(milliseconds(2500));
  const bool opened = co_await pc.open();
  if (!met || !opened)
    std::puts("No serial port came.");
  const std::string seen = co_await pc.read(milliseconds(3000));
  std::printf("%s%u faults\n", seen.c_str(), board.faults());
  std::_Exit(std::fflush(stdout) == 0 ? 0 : 1); // the board's program has no end of its own
}

int main() {
  static pico::testing::sim_pico board;
  static pico::testing::sim_computer pc(board.usb);
  pc.begin(somebody(board, pc));
  static pico::basic_computer computer(board.chip(), hello::wires);
  hello::run(computer);
}
```

The simulated time passes as fast as your computer can. `board.pins.level[n]` is what a
wire at pin `n` has, `board.at(time, ...)` does something at a time of the board, as
pressing a button, and `board.faults()` counts what a real chip would not have done.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

It starts the board, and has lamps, buttons, voltages, I²C, SPI, PWM, sound, a watchdog
and text in both directions. It has not met a real board or a real computer.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `auto [lamp, text] = computer.start(); // in the order of the list` breaks 2: two names
  in the wrong order may compile. Wanted: names that come from the list.
- "It has not run on a board yet" breaks 4: nobody has seen the text come out of a real
  cable. Wanted: a run on a board, with each of the three systems.
