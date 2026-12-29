# usb-device

Status: experimental (0.1.0). Decision 0280.

Names: target `vtr::usb-device`, include `<vtr/usb_device/...>`, namespace
`vtr::usb_device`.

The device's end of a USB cable, for a microcontroller that a computer sees as a serial
port: the computer has the driver for it, and any terminal shows what the program says. It
runs over the driver of any USB controller that is a device, which is twelve functions
about whole packets. Whoever only wants text on a board's cable uses the board's own part;
this library is for who writes that part, or another function than text.
[USAGE.md](USAGE.md) shows it in use. No real computer has met it yet.

- `usb_device::serial<Kept>`: text to the computer. It never holds the program up, keeps
  the last `Kept` characters while nobody reads, and tells a reader what is missing.
- `usb_device::typing`: what somebody types there, a line or a key, for a task that waits.
  A line is given whole or not at all, and what is lost is told.
- `usb_device::device`: the requests of USB 2.0's chapter 9 over a controller, for a
  function such as `serial`.
- `device_controller` and `device_function`: the concepts for the two that `device` joins.
- `device_bytes`, `configuration`, `interface_bytes`, `endpoint_bytes`: descriptors that
  the compiler makes.
- For tests: a cable with time and lost packets, a controller without a chip, and a host
  that judges the device, moved by hand or by a script that waits for nobody.

API: `vtr/usb_device/serial.hpp` (`serial`), `vtr/usb_device/typing.hpp` (`typing`,
`typed_line`), `vtr/usb_device/device.hpp` (`device`,
`device_function`, `reply`, `stage`), `vtr/usb_device/descriptors.hpp` (`identity` and the
descriptors), `vtr/usb_device/controller.hpp` (`device_controller`, `event`).

```cpp
constexpr vtr::usb_device::identity who{
    .vendor = my_vendor, .product = my_product, .maker = "me", .name = "my lamp"};

vtr::usb_device::serial<> text(who, clock);
vtr::usb_device::device device(controller, text);
device.connect();
text.add("ready\n");
for (;;) { // whenever the controller interrupts, and after add()
  device.poll();
  sleep();
}
```

Examples: `examples/usb_device_first.cpp` (a lamp and a computer, both simulated) and
`examples/usb_device_judge.cpp` (a driver under a computer that judges it).

Standards: USB 2.0 chapters 8 and 9 for a full-speed device, USB CDC 1.2 and PSTN 1.2 for
the serial port; no matrix.

Untrusted input: what the host sends, requests and data; fuzzed by `usb_device_fuzz` and `usb_device_typing_fuzz`.
Footprint gate: `usb-device_footprint`.

## Files
- `include/vtr/usb_device/serial.hpp`: `serial`, who reads and what is kept. Bodies in
  `include/vtr/usb_device/detail/serial_impl.hpp`.
- `include/vtr/usb_device/typing.hpp`: `typing`, `typed_line`, and what is heard, lost and
  told. Bodies in `include/vtr/usb_device/detail/typing_impl.hpp`.
- `include/vtr/usb_device/device.hpp`: `device`, `device_function`, `reply`, `stage`.
  Bodies in `include/vtr/usb_device/detail/device_impl.hpp`.
- `include/vtr/usb_device/controller.hpp`: `device_controller`, `event`, `happened`: what
  the driver of a controller promises.
- `include/vtr/usb_device/descriptors.hpp`: `identity`, `test_vendor`, `test_product`, and
  the descriptors.
- `include/vtr/usb_device/testing/wire.hpp`: `wire`, a cable with time; `port`, a
  controller as the wire sees it; `wire_clock`.
- `include/vtr/usb_device/testing/running_host.hpp`: `running_host`, which moves a device
  and judges it, by a script that goes on with the wire's time.
- `include/vtr/usb_device/testing/hand_host.hpp`: `hand_host`, the same as functions that
  run the device's program while they wait.
- `include/vtr/usb_device/testing/plain_controller.hpp`: `plain_controller`, for the tests
  of a function.
- `fuzz/usb_device_check.hpp`: what must hold whatever the host does, and
  `fuzz/usb_device_typing_check.hpp`, whatever is typed.

## Ownership, cancellation, allocation
Nothing here allocates or is a coroutine, but for the tests' hosts. The controller, the
function, the clock and the texts of `identity` outlive what is given them. `add()` copies
its text. `send()` of a controller copies its packet. All of it belongs to one core and to
its loop, and none of it may be called from an interrupt handler.

A `typing` outlives the tasks that read from it, and one task reads at a time: a second
one panics. A `typed_line` is a value. A read that is stopped or destroyed gives up its
place, and what was typed of its line stays for the next.

### Errors
Nothing throws. What the host asks and the device cannot do is refused with a STALL, and
the device goes on. Text for which there is no room is dropped from its old end, by lines,
and counted; the reader finds the number.

## Limits and frames
| | |
| --- | --- |
| text that waits for a reader | 1,024 characters, `Kept` in the type |
| between a reader who comes and the first text | 100 ms (`serial::opening`) |
| a reader who takes nothing counts as gone, and gets the pause again, after | 50 ms (`serial::taken_within`) |
| a typed line | 80 bytes (`typed_line::most`) |
| what is typed waits for the next read | 5 s (`typing::patience`) |
| after an opening, until something typed is heard | about 200 ms: the pause, and the question whether the port echoes |
| lines within a second, after which it is asked again | 30 (`typing::many_lines`) |
| configurations, alternate settings | one, none |
| a text in a descriptor | 126 ASCII characters |

## Known hazards
- **The number of a vendor belongs to somebody.** `test_vendor` and `test_product` are for
  a desk. A device that is given away needs numbers of its own.
- **A computer may take text with no program at its port.** What it took is gone. Linux
  does not read then. Whether Windows does was not tried.
- **A program that never sets DTR may wait for its text after one that did.** The device
  tells it from reads that the computer had queued by an empty packet that lay untaken for
  100 ms and then went. It lays ten at most, until DTR rises or the bus is reset. Nothing
  comes? Switch DTR on in the program, or take the cable out and put it back.
- **The device's own words as commands.** When a program switches the port's echo on
  without opening it anew, `typing` hears up to about a hundred of the device's own lines
  before it notices, goes deaf and says so. An echo that adds no CR, which Linux's does,
  and that needs more than some 30 ms is not noticed. A word that the device prints should
  not be a command that does harm.
- **Two programs in one line.** Without DTR, or after `stty -hupcl`, nobody tells that a
  program left in the middle of a line, and what the next one types goes on with it.
- **A packet may come twice when its acknowledgement was lost** and the computer did not
  ask for it again: after a reset of the bus, or when its reader left at that moment.
- **A lost acknowledgement may cost the computer a request.** One lost while it meets the
  device can make it ask twice, or begin the meeting again. A program that is late then
  may answer a request with 0 bytes, or with the whole answer to one that was broken off;
  the computer sees that by the length and the kind of what came.
- **A computer gives up a device that does not answer in time.** While it meets the
  device, the program is not away from `poll()` for more than 10 ms after a reset of the
  bus, and 50 ms for a request (USB 2.0, 9.2.6). Later the computer waits.

## Not supported
- Bytes from the computer as they are: `typing` is for a person or a script that writes
  lines. A function of its own takes a file or a protocol.
- Remote wake-up, alternate settings, isochronous endpoints, high speed, several
  configurations.
- Network adapters (CDC-ECM), disks and keyboards: no function here does them yet.

## Verification
- `usb_device_wire_test` (6 cases): the judge. Devices with one flaw each, and the host
  blames each; lost packets; the wire's times against the specification's numbers.
- `usb_device_test` (16 cases): each request that is answered or refused, by stage; each
  packet of a meeting lost in three ways; requests broken off, and a reset at each
  microsecond of one; what a new configuration and SET_INTERFACE begin anew. The
  descriptors are compared byte by byte, and pass the parsers of `usb`.
- `usb_device_serial_test` (25 cases): each way in which a reader comes, leaves or is not
  there, reads that end after DTR fell among them; what is dropped and counted; an
  acknowledgement lost before text is taken back; a reset at each microsecond of a text,
  and SET_INTERFACE at each.
- `usb_device_typing_test` (33 cases) and `usb_device_typing_states_test` (22 cases):
  lines, keys, ports that echo, and the table of decision 0280.
  `usb_device_typing_uses_test` (12 cases): scripts at several speeds, and an echo that
  comes on in an open port. `usb_device_typing_random_test` (6 cases): ports, readers and
  programs mixed at random, against a model that knows who sent each byte.
- `usb_device_fuzz`: a host that does anything, then a good one, which must meet the
  device and read; the characters are added up. `usb_device_fuzz_check_test` (5 cases)
  checks that check. `usb_device_typing_fuzz`: anything typed at any moment, with and
  without an echo; a line that somebody types afterwards is heard.
  `usb_device_typing_fuzz_check_test` (3 cases) checks that one.
- It has run on no real computer. The example runs as a test. The mutation spec is
  `tests/mutations.json`.

## Benchmarks
`usb_device_bench`, first numbers, not from a quiet machine (AMD Ryzen 9 5950X, WSL2, gcc
14, load 7, no measurement lock): a line of 24 characters to a reader 353 ns, one that
nobody reads and that drops an older one 388 ns.
