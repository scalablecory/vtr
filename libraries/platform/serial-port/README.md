# serial-port

Status: experimental (0.1.0). Decision 0273.

Names: target `vtr::serial-port`, include `<vtr/serial/...>`, namespace `vtr::serial`.

Whole lines from a serial port, and texts to it, for a program that reads a scale, a GPS
receiver or a person at a terminal, or prints a label. A line that began before the
program listened, or of which the UART tells that a character was damaged or lost, is
dropped and counted. Some faults leave no trace on the wire ("Known hazards"). The port
runs over the driver of any UART, which is three functions to receive and three to send;
those of three UARTs are in `hal/arm`, `hal/bcm2835` and `hal/cadence`.
[USAGE.md](USAGE.md) shows it in use.

- `co_await port.read_line(room)`, with a cancel token too. The wait has no coroutine
  frame.
- `co_await port.write(time, text)`, with a cancel token too: the loop goes on meanwhile,
  and it ends when the last character has left the pin.
- `co_await port.ask(time, question, room, patience)`: the line that answers, or nothing.
- `stats()`: the lines given, and those dropped, by six reasons.
- `receiver` and `sender`: the concepts for the driver of a UART. A flaw is told at its
  place, or without one where the UART does not know it.
- Models for tests: a simulated UART, and the contracts that each driver passes.

API: `vtr/serial/port.hpp` (`port`, `line_rules`, `line_stats`, `line_pause`),
`vtr/serial/receiver.hpp` (`receiver`, `character`, `flaw`), `vtr/serial/sender.hpp`
(`sender`, `write_error`, `ask_error`, `sending_time`).

```cpp
vtr::serial::port<vtr::arm::pl011::receiver<registers>> port(time, registers(at));
if (!port.uart().open(clock_hz, 115'200))
  return;
port.start(); // and the loop polls it when the UART interrupts
std::array<char, 82> room;
for (;;)
  show(co_await port.read_line(room));
```

Examples: `examples/serial_port_first.cpp` (a scale with a bad cable),
`examples/serial_port_label.cpp` (a scale that is asked, and a label printer).

Standards: none. What a UART knows of errors is in the manual of each.

Untrusted input: what comes over the wire, from whoever is at its other end; fuzzed by `serial_port_fuzz`.
Footprint gate: `serial-port_footprint`.

## Files
- `include/vtr/serial/port.hpp`: `port`, `line_rules`, `line_stats`, `line_pause`: what a
  line is, and each reason for which one is dropped. Bodies in
  `include/vtr/serial/detail/port_impl.hpp`.
- `include/vtr/serial/receiver.hpp`: `receiver`, `character`, `flaw`: for who writes the
  driver of a UART.
- `include/vtr/serial/sender.hpp`: `sender` for the same, and `write_error`. The bodies of
  `write()` and `ask()` are in `include/vtr/serial/detail/port_write_impl.hpp`.
- `include/vtr/serial/testing/sim_receiver.hpp`: a UART and the wire before it, for a
  program's own tests.
- `include/vtr/serial/testing/contract.hpp`: `broken_promise` and `broken_sender_promise`,
  the contracts of a receiver and a sender over a rig of a driver and its register model.
- `fuzz/serial_port_check.hpp`: the port against a device, a cable and a UART in simulated
  time, and a model that knows the whole stream.

## Ownership, cancellation, allocation
The port holds its receiver and its memory for lines, and allocates nothing. The clock and
the caller's `room` outlive the call. `read_line` gives a view into `room`.

A token that is canceled ends the wait at the next poll and takes no line with it. A task
that is destroyed while it waits leaves the port. `stop()` resumes the task that waits.

`write()` and `ask()` borrow the text: it stays alive and unchanged until the call has
ended (decision 0119). Each is a coroutine with a frame of its own, from where the
program's frames come from. A write whose token was requested before its turn sends
nothing. One that is canceled or destroyed later gives no further character to the UART;
those that the UART holds still go out, so the device may have a part of the text, or all
of it. A question that is given up still owes its answer: the port keeps until when, also
over `stop()` and `start()`, and the next question waits. A port that is destroyed while a
task is in any of the three calls panics: the task would go on with a port that is gone.

### Errors
- `read_line` throws `state_conflict` (`closed`) when the port is not started, or was
  stopped, and holds no whole line. With a token it returns nothing when that is
  canceled. The port is usable after both.
- Bad lines are no failures: whoever is at the other end of the wire chooses how often
  they come. They are counted in `stats()`.
- `write` and `ask` throw `io_failure` (`timed_out`, `write_error::stands_still`) when the
  UART sends nothing for as long as 128 characters take and `line_pause()` more, and
  `state_conflict` (`closed`) when the port is not started, or is stopped or started anew
  meanwhile. `ask` throws `io_failure` (`timed_out`, `ask_error::never_quiet`) too, when
  the wire was not quiet for its pause and its patience, and has asked nothing then. The
  port is usable after each. `write` with a token gives false when that is canceled, and
  `ask` gives nothing when no line came in time.
- Two tasks in `read_line` at once are a mistake in the program, and panic. So is one in
  `read_line` beside one in `ask`: a line does not say for whom it is. Several may write
  and ask: they take turns in the order in which they came, and a question's turn ends
  with its answer or its patience. A `write` behind it waits for that long.

## Limits and frames
| | |
| --- | --- |
| memory for lines that nobody has read | 256 characters, `Characters` in the type; a line has to fit too |
| the size of a port, without its UART | 384 bytes |
| `read_line`, in the frame of its caller | 64 bytes, 96 with a token; no frame of its own |
| `write`, a frame of its own (64 bits) | 272 bytes with Clang, 552 with GCC, as `serial_port_write_test` has it; 8 more with a token |
| `ask`, a frame of its own (64 bits) | 440 bytes with Clang, 1,040 with GCC |
| silence on the wire before a question goes out | `line_pause()`, or `line_rules::pause`. A program that asks once a second waits for nothing; one that asks again at once has its answer after 127 ms, not 26 (4 characters each way at 9600 baud, a device that takes 20 ms) |
| longest wait of an `ask` whose turn has come | the patience of the question before, that silence, and twice its own patience. The first two patiences count 10 s at most (`longest_owed`, a choice, not measured on a device), so one with `duration::max()` holds nothing back once it has its answer or is given up |
| longest silence of the UART in a `write` | the time of 128 characters, and `line_pause()` more: 0.25 s at 9600 baud |
| characters that one poll takes | 256 |
| silence after `start()` until a line counts as whole (`line_pause`) | 100 ms, or four characters when they take longer (147 ms at 300 baud) |
| silence in a line until it is given up | the same, or `line_rules::pause` when that is longer |

One task reads at a time. The port belongs to one core, and to its loop.

## Known hazards
- **A loop that is busy loses characters.** A UART holds 8 to 64 characters, 1.4 ms for
  16 at 115,200 baud. That is counted as `lost`, and no wrong line comes of it.
- **A character that was damaged into a good one is not seen.** A UART without parity has
  no check for it, and the BCM2835's mini UART tells no damage but a BREAK. Where a number
  matters, the device sends a check sum or lines of a fixed length.
- **A cable that is plugged in while the device sends** gives the rest of a line, which
  looks like one. With a device that sends all the time, a program believes a number that
  came in two lines in a row, as `scale_display.hpp` in `hal/raspberry-pi/examples/` does.
  One that sends once needs a check sum or lines of a fixed length.
- **A plug that is loose for a moment**, shorter than `line_pause()`, leaves a line
  without its middle. So does a longer one while the loop stands still for as long: the
  pause is seen by a look that finds nothing.
- **A fault at the end of a line costs the next one too**, however late that comes: a
  damaged LF behind a good CR may be the first character of a line. So may a character
  that waited in the UART at `start()`.
- **An answer that comes after the patience of `ask()`** is taken for the next question's,
  when that one is asked before it is here. The port then waits out the patience of that
  one too, so the question behind it has its own answer. When the device is late by more
  than another patience, or twice in a row, each question may get the answer before its
  own, and nothing tells of it, until the program lets the device catch up. Be patient for
  longer than the device ever takes. A device that numbers its answers settles it.
- **A second line that comes later than the pause** (100 ms) behind the first is taken for
  the answer to the next question, when that one is out by then. Start the port with a
  `line_rules::pause` longer than the gap.
- **A device that also sends unasked cannot be asked safely.** A line of its own that
  comes behind the question, or while it goes out, is taken for the answer. Read such a
  device with `read_line`.
- **An echo is taken for the answer.** On two wires (RS-485) many adapters hear what they
  send, and the question comes back as a line. Switch the echo off at the adapter.
- **A device that sends something behind each line's end gives `read_line` one line.** An
  ETX or a prompt "> " and then a pause is the begin of a line that was cut, and what
  follows is dropped as its rest: `unfinished` grows with each line. Asked with `ask`,
  such a device answers each time; `take()` reads it by characters.
- **The text behind a cut one may be joined to it.** Only the `write` that was canceled or
  threw is told. A label printer may print the next label on the rest of the last: begin
  each text with what your device takes for a new start.
- **A write ends well with no device at the other end.** The wire does not say who hears
  it. Where that matters the device answers, and the program asks.

## Not supported
- Flow control: a printer that says "wait" by XON and XOFF or by RTS and CTS is not
  heard, and loses what it has no room for. Send it no more than it holds.
- Parity and seven data bits: the drivers set eight data bits without parity.
- A stream of bytes: `arm/pl011_stream.hpp` is an `io::byte_stream` over a PL011.
- Serial ports of Linux and Windows.

## Verification
- `serial_port_test` (30 cases): each reason for which a line is dropped, that the line
  after it is given, `stop`, `start` again, a token, a UART that never runs empty, and
  random streams at the wire's speed against what the device sent and a model that
  requires each undisturbed line.
- `serial_port_fuzz`: the same check, on any stream, with pauses, a cable that goes out
  and in, stops and starts, a UART that keeps characters for a while as a PL011 does, and
  a loop that stands still. It says in its header what it forgives.
- `serial_port_write_test` (26 cases): when a write ends, the loop beside it, a UART that
  stands still at each moment, a token, a stop, a start and a destroyed task, several
  writers in random order, and questions in turns.
- `serial_port_ask_test` (17 cases): each way in which an answer can be left over for the
  next question, and random wires on which all of them happen: an answer belongs to the
  question that was asked, or came later than its patience.
- The drivers of three UARTs pass both contracts of `testing/contract.hpp` on their
  models: `arm_pl011_receiver_test`, `bcm2835_uart_receiver_test`, `cadence_test`.
- `kernel_scale_display_qemu` reads lines on QEMU's Raspberry Pi 3B, with the first one
  cut by the start. It has run on no real UART.
- The mutation specs are in `tests/mutations.json`. The examples run as tests.

## Benchmarks
`serial_port_bench`: a line of 16 characters to a task that waits. A first number, not
from a quiet machine: 274 ns (AMD Ryzen 9 5950X, WSL2, gcc 14, load 3.2, no measurement
lock).
