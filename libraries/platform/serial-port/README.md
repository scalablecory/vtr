# serial-port

Status: experimental (0.1.0). Decision 0273.

Names: target `vtr::serial-port`, include `<vtr/serial/...>`, namespace `vtr::serial`.

Whole lines from a serial port, for a program that reads a scale, a GPS receiver or a
person at a terminal. A line that began before the program listened, or of which a
character was damaged or lost, is dropped and counted, never given. The port runs over the
receiver of any UART, which is two functions; those of three UARTs are in `hal/arm`,
`hal/bcm2835` and `hal/cadence`. [USAGE.md](USAGE.md) shows it in use.

- `co_await port.read_line(room)`, with a cancel token too. The wait has no coroutine
  frame.
- `stats()`: the lines given, and those dropped, by six reasons.
- `receiver`: the concept for the driver of a UART. A flaw is told at its place, or
  without one where the UART does not know it.
- Models for tests: a simulated UART, and the contract that each receiver passes.

API: `vtr/serial/port.hpp` (`port`, `line_stats`,
 `settle`, `patience`),
`vtr/serial/receiver.hpp` (`receiver`, `character`, `flaw`).

```cpp
vtr::serial::port<vtr::arm::pl011::receiver<registers>> port(time, registers(at));
if (!port.uart().open(clock_hz, 115'200))
  return;
port.start(); // and the loop polls it when the UART interrupts
std::array<char, 82> room;
for (;;)
  show(co_await port.read_line(room));
```

Example: `examples/serial_port_first.cpp` (a scale with a bad cable).

Standards: none. What a UART knows of errors is in the manual of each.

Untrusted input: what comes over the wire, from whoever is at its other end; fuzzed by `serial_port_fuzz`.
Footprint gate: `serial-port_footprint`.

## Files
- `include/vtr/serial/port.hpp`: `port`, `line_stats`, `settle`, `patience`: what a line
  is, and each reason for which one is dropped. Bodies in
  `include/vtr/serial/detail/port_impl.hpp`.
- `include/vtr/serial/receiver.hpp`: `receiver`, `character`, `flaw`: for who writes the
  driver of a UART.
- `include/vtr/serial/testing/sim_receiver.hpp`: a UART and the wire before it, for a
  program's own tests.
- `include/vtr/serial/testing/contract.hpp`: `broken_promise`, the contract of a receiver
  over a rig of its driver and its register model.
- `fuzz/serial_port_check.hpp`: the port against a model that knows the whole stream.

## Ownership, cancellation, allocation
The port holds its receiver and its memory for lines, and allocates nothing. The clock and
the caller's `room` outlive the call. `read_line` gives a view into `room`.

A token that is canceled ends the wait at the next poll and takes no line with it. A task
that is destroyed while it waits leaves the port. `stop()` resumes the task that waits.

### Errors
- `read_line` throws `state_conflict` (`closed`) when the port is not started, or was
  stopped, and holds no whole line. With a token it returns nothing when that is
  canceled. The port is usable after both.
- Bad lines are no failures: whoever is at the other end of the wire chooses how often
  they come. They are counted in `stats()`.
- Two tasks that wait at once are a mistake in the program, and panic.

## Limits and frames
| | |
| --- | --- |
| memory for lines that nobody has read | 256 characters, `Characters` in the type; a line has to fit too |
| the size of a port, without its UART | 376 bytes |
| `read_line`, in the frame of its caller | 64 bytes, 96 with a token; no frame of its own |
| characters that one poll takes | 256 |
| silence after `start()` until a line counts as whole (`settle`) | 20 ms |
| silence in a line until it is given up (`patience`) | 10 s |

One task reads at a time. The port belongs to one core, and to its loop.

## Known hazards
- **A loop that is busy loses characters.** A UART holds 8 to 64 characters, 1.4 ms for
  16 at 115,200 baud. That is counted as `lost`, and no wrong line comes of it.
- **A character that was damaged into a good one is not seen.** A UART without parity has
  no check for it, and the BCM2835's mini UART tells no damage at all. Where a number
  matters, the device has to send a check sum.
- **A pause of more than 20 ms in the line that is on its way at `start()`** makes its
  rest look like a line, if nothing of its beginning was in the UART.

## Not supported
- Sending: the UART's own `put()`, through `uart()`, waits for room without giving the
  loop its turn.
- Parity, seven data bits, flow control: the drivers set eight data bits without parity.
- A stream of bytes: `arm/pl011_stream.hpp` is an `io::byte_stream` over a PL011.
- Serial ports of Linux and Windows.

## Verification
- `serial_port_test` (21 cases): each reason for which a line is dropped, that the line
  after it is given, `stop`, `start` again, a token, a UART that never runs empty, and
  random streams through a port and a model that knows the whole stream.
- `serial_port_fuzz`: the same model, on any stream and with looks at any place.
- The receivers of three UARTs pass `testing/contract.hpp` on their register models:
  `arm_pl011_receiver_test`, `bcm2835_uart_receiver_test`, `cadence_test`.
- `kernel_scale_display_qemu` reads lines on QEMU's Raspberry Pi 3B, with the first one
  cut by the start. It has run on no real UART.
- The mutation specs are in `tests/mutations.json`. The examples run as tests.

## Benchmarks
`serial_port_bench`: a line of 16 characters to a task that waits. A first number, not
from a quiet machine: 274 ns (AMD Ryzen 9 5950X, WSL2, gcc 14, load 3.2, no measurement
lock).
