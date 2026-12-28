# 0274: A chip on a wire, in the words of its data sheet

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-27)
- Date: 2026-12-27
- Phase: 12m (the items `serial-bus`, `gpio`, `pwm` and `i2s`)
- Governs: `hal/sciosense/`, `hal/skyworks/`, `hal/ti/`, `libraries/platform/gpio/`,
  `libraries/platform/i2s/`, `libraries/platform/pwm/`, `libraries/platform/serial-bus/`

## Context

Four guides of phase 12l ended with a list of what their programs had to write by hand:

- The driver of a chip puts register numbers and values into arrays, turns the bus's error
  into its own, and has a loop with a count for each status bit.
- A long press cannot be told from a short one, and each wait for a button takes a
  coroutine frame.
- A fan behind a transistor has its polarity written into every pulse.
- A sound needs two buffers, two tasks that take turns, and samples stored byte by byte.

The wishes are Claude's, from writing those guides; the owner has not asked for them. The
PC lead approved the design with two conditions: the lamp of the example is dark only
while a fresh reading says so, and each device is one whole program with its board named.

Bounds: the concepts that controllers and chips implement stay as they are, a program that
uses none of this does not grow, and nothing that was interrupted half way is repeated by
itself.

## Decision

1. **One error type for the serial buses.** `bus_error` is another name of `device_error`,
   whose first five values it always had. A driver returns the bus's error as it came. The
   alternative, two types and a binding that converts, made an image 32 bytes larger when
   it was tried.
2. **What a driver is written with are free functions over the endpoint**
   (`serial_bus/driver.hpp`): `register_of<T, Order>`, `read_register`, `write_register`,
   `read_registers`, `bytes`, `write<Most>`, `probe`, `when_ready`, `wait_until`. An
   endpoint stays the few calls that a board writes. The type of a register says how many
   bytes go over the wire: taken from an `int` argument, that would be four without a
   word.
3. **`write<Most>` copies the head and the body onto the stack.** A controller takes one
   span. A second one in the controllers was tried: it cost 104 to 374 bytes, in programs
   that never use it too.
4. **`when_ready` repeats a refused address and nothing else.** For one write or one read
   the chip then took nothing. A refused byte, a timeout and a lost bus come back at once.
   In a `write_read` the address goes out twice and the error does not say which was
   refused, so a command that starts or counts something is written once, with
   `when_ready` around the read alone. The header and the guide say so, and a test does
   it.
5. **Every wait has its limit from the caller**, asks at once, and asks for the last time
   when the limit is over. It counts the pauses and not the bus.
6. **Not built.** `recover()` on a bus: a controller that can free its lines does so
   before it answers, and a program could only ask again. A full-duplex `exchange` for a
   synchronous chip: no driver in the tree needs what comes in during the command.
7. **An SPI bus made of pins** (`pin_spi.hpp`) is a header of its own, for all four modes.
   It keeps to the chip's rate by whole microseconds, so 500 kHz is the most.
8. **A button waits without a coroutine.** `pressed()` and `released()` are awaiters: what
   is known of the contacts stays in the button, and the edge and the timer that are
   waited for lie in the frame of who waits. The alternatives were a frame for each wait,
   as before, which can fail when memory is out, and a frame that lies in the button.
   - A press that came and went while nobody waited is not given later, and one that still
     lasts is, if a wait saw the button up since the last press. Without such a wait
     nobody can tell it from the contacts of the first.
   - A long press, a double press and a repeat are `io::within` around `released()` and a
     loop. No call for each.
9. **An end is told before a stop.** When a pin is disarmed, given back or fails in the
   same turn in which its wait is stopped, the wait ends with that, for edges and levels
   alike. A wait with a limit is stopped often, and would otherwise not hear that its pin
   is gone. A level that comes together with the stop is reported as the stop: it is still
   there afterwards.
10. **The TMP117's `latest()` is start and look in one call**, since a sensor that is
    plugged in later, or lost its power, needs the same steps as one that is new. It keeps
    a value that the bus failed to bring, and gives each measurement once.
11. **How a wire is connected is a channel of its own**, `pwm::attach_inverted`. As an
    argument of `attach` it would be a field in every channel and a change of every
    controller. It is refused at the start by a timer that cannot invert.
12. **A sound is a function of frames**: `i2s::play` and `i2s::record`, two names, since
    one would have the lambda's argument decide the direction. They return why the sound
    ended, which is never a success, so it is an `error` and not a `result`.
    - Samples are in 32-bit full scale, whatever the wire carries.
    - The memory is one piece, the program's, and is used as two halves. It is declared
      before the controller, which may still use it when the task is gone.
    - The function that is late is told by `after_gap()`, once, two calls later: a
      controller knows of a gap when it has played the block behind it.
    - A half that fails, or whose function throws, stops the port, so that the other one
      ends too, and the function is not called again. A half that was stopped or canceled
      leaves the port alone, and so does a task that is destroyed: a recording beside it
      goes on, or has begun again.
    - Two channels only. Others are `unsupported`, and served by `write` and `read`.

## Consequences

A driver has no arrays, wait loops and error conversions of its own any more, and
`hal/ti`, `hal/skyworks` and `hal/sciosense` are written so. A `switch` over a `bus_error`
needs a `default`, and one over `i2s::error` a new value.

The synchronous buses still hold the core while bytes move, a bus on pins for 16 µs a byte
and more. `play` serves a program whose function is done within half of its memory. On a
Raspberry Pi it has to be done within a millisecond, however large the memory is, until
that controller takes the samples from memory by itself.

We revisit item 3 when a chip's page does not fit a stack, item 6 when a chip needs the
bytes that come during a command, and item 12 when a program has a port with four or eight
channels.

## Evidence

All twelve items are built. Everything ran on simulated buses and pins and on models of
the chips. The three devices of the guides are a lamp that warns of heat (`hal/ti`, for a
Raspberry Pi Pico 2), a fan that follows a thermometer (`pwm`) and a tone (`i2s`, both for
a Raspberry Pi 3). Each is compiled for its board, and none has run on one.

Sizes, for a Cortex-M33 with GCC 14 (`qemu-cortex-m`) unless a line says otherwise:

| | bytes |
|---|---|
| `hello_web` on kvm-x86_64 and qemu-aarch64, which uses none of it | +0, no symbol differs |
| The GPSDO board's firmware, which has all four chips: code | 76604 before, 76612 after |
| the same, zeroed data | 55424, as before; its storage object 24 more, inside it |
| An EEPROM's paged write with `when_ready` and `write<32>` | 190 |
| the same by hand, without the check of the length | 178 |
| A small program with a button | 5944 before, 5128 after |
| `gpio::button` | 16 |
| what waits in the caller's frame, `pressed()` | 144 |
| the frames of `i2s::play`, five, taken once | 580 |

On a 64-bit computer the button has 24 bytes, a wait 232, and the frames of `play` have
1264 with GCC (`linux-gcc`, not optimized). `i2s_stream_frames` holds `play` and `record`
to a budget with both compilers.

The figures in items 1 and 3 are from a prototype that is not in the tree: the firmware
above with only that change.

A fresh reader went through the drivers' calls and the button and found eleven faults,
most of them where an edge, a stop and the end of the 20 ms fall into one moment. They
were repaired by classes, and 300 random runs of contacts agree with a plain count of
their rests (`gpio_button_test`). A later look at `play`, `record` and the three devices
found a sound that went on for ever when its first call failed, a lamp that a wet button
could switch off, and a fan that believed a stopped thermometer; each is a test now.
