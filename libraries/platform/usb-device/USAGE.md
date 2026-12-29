# usb-device: your board is a serial port on a computer

Your board hangs at a computer by its USB cable, and what your program has to say should
appear there. If that board is a Raspberry Pi Pico 2, it is one word in the list of what
the program uses, and [`pico2`](../../../hal/pico2/USAGE.md) is the page to read. This
library is what stands behind that word: for a board of your own, or another thing than
text at the end of a cable. The computer already has the driver.

No real computer has met it yet: all below was run with simulated ones.

## A first program

A lamp that talks, and the computer it is plugged into, both simulated. The lamp speaks
before anybody listens:

<!-- example: examples/usb_device_first.cpp -->
```cpp
// A lamp that is a serial port to a computer, with both of them simulated: it talks before anybody
// reads, and a terminal that is opened later shows it all.
#include <cstdio>
#include <vtr/usb_device/serial.hpp>
#include <vtr/usb_device/testing/hand_host.hpp>
#include <vtr/usb_device/testing/plain_controller.hpp>
#include <vtr/usb_device/testing/wire.hpp>

namespace usb_device = vtr::usb_device;
namespace testing = vtr::usb_device::testing;

int main() {
  testing::plain_controller controller; // on a board, the driver of its controller
  testing::wire cable(controller);
  testing::wire_clock clock(cable);

  // The device: text over a controller.
  usb_device::serial<> text({.vendor = usb_device::test_vendor,
                             .product = usb_device::test_product,
                             .maker = "me",
                             .name = "my lamp"},
                            clock);
  usb_device::device device(controller, text);
  device.connect();
  text.add("the lamp is on\n");

  // The computer: it meets the device, and later a terminal opens the port and reads.
  testing::hand_host computer(cable, [&] { device.poll(); });
  std::printf("the computer knows it: %s\n", computer.meet() ? "yes" : "no");
  text.add("the lamp is off\n");
  for (unsigned ms = 0; ms < 200; ++ms) {
    const testing::outcome packet = computer.in(2);
    if (packet.what == testing::answer::data)
      for (const std::byte b : packet.data.view())
        if (b != std::byte{'\r'})
          std::putchar(std::to_integer<int>(b));
    computer.idle(testing::ticks_per_ms);
  }
}
```

<!-- output: examples/usb_device_first.out -->
```text
the computer knows it: yes
the lamp is on
the lamp is off
```

`serial` keeps the last 1,024 characters until a terminal is opened. When more was said,
the oldest lines go, and the reader finds a line that says how much is missing. `add`
never waits. Link `vtr::usb-device`.

### Put it on your board

`plain_controller` stands where the driver of your chip's USB controller goes. A driver is
a class with the twelve functions of `device_controller`, in
`vtr/usb_device/controller.hpp`: plug in, take an address, open and close endpoints, send
and take a packet, and `next_event`, which says what has happened. It knows packets and
nothing of USB's requests. [`rp2350`](../../../hal/rp2350/README.md) has one for the chip
of the Pico 2.

On the board, call `device.poll()` whenever the controller interrupts, and after `add`.
Not in the interrupt handler: everything here belongs to one loop. While the computer
meets the device, the loop must not be away for more than 10 ms after a reset of the cable
and 50 ms for a request. Later it may be away as long as it likes, and the computer waits.

The numbers in the first lines, `test_vendor` and `test_product`, are for your desk. A
device that you give away needs its own.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Try your driver before a real computer does

A computer that does not know your board says little about why. The simulated one says
what was wrong. Here it meets the device twenty times, and each time the cable damages
another packet:

<!-- example: examples/usb_device_judge.cpp#round -->
```cpp
// The computer meets the device, and packet exchange number `lost` goes wrong.
bool round(std::uint64_t lost) {
  testing::plain_controller controller; // your driver, over a model of its chip
  testing::wire cable(controller);
  testing::wire_clock clock(cable);
  usb_device::serial<> text({.vendor = usb_device::test_vendor,
                             .product = usb_device::test_product,
                             .maker = "me",
                             .name = "my lamp"},
                            clock);
  usb_device::device device(controller, text);
  device.connect();

  testing::hand_host computer(cable, [&] { device.poll(); });
  computer.spoil_at = lost;
  computer.spoil_with = testing::mishap::data_damaged;
  const bool met = computer.meet();
  for (const std::string& what : computer.faults)
    std::printf("exchange %llu: %s\n", static_cast<unsigned long long>(lost), what.c_str());
  return met && computer.faults.empty();
}
```

<!-- output: examples/usb_device_judge.out -->
```text
20 of 20 rounds were good
```

Each fault is a sentence, such as "more data than were asked for". `mishap` has
two more: `token_lost`, and `handshake_lost`, where one side does not learn that the other
has the packet. After the last a computer may have to meet the device a second time.

## When it goes wrong

Nothing here throws. What the computer asks and the device cannot do is refused, and the
device goes on.

| What you see | Why, and what to do |
|---|---|
| the computer finds no device | `connect()` was not called, or `poll()` comes too seldom while the computer asks |
| `text.heard()` is false with a terminal open | the terminal does not say that it is there, and another did before: switch "DTR" on in it, or pull the plug |
| a line comes twice | the computer's word that it had the packet was lost, and it left. Text twice was chosen over text that is lost |
| the first words come after a pause | 100 ms, on purpose: Linux opens a port with its echo on, and would send the text back |
| what was said is gone, and no line says so | a computer may read with no program at the port. Linux does not. Nobody has tried Windows |

## Testing your program

`wire` is a cable with time. `hand_host` is a computer that you move, call by call, as
above. `running_host` moves by a script of its own and does not wait for your program,
which finds what is wrong only when the device is a little late. Both judge the device by
the specification: after a run, their `faults` hold a sentence for each thing it did
wrong, and stay empty for a good one.

With `computer.spoil_at = 7` and `computer.spoil_with = testing::mishap::handshake_lost`
the last word of one exchange is lost, so you see what your driver does when it never
comes.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Text to a computer works against simulated hosts, one of which lets a fuzzer choose what
it asks. No real computer has met it.

What somebody types is read with `typing`. A program that does what you type is in
[`pico2`'s guide](../../../hal/pico2/USAGE.md#tell-it-what-to-do), and how a board's part
joins `typing` to `serial` stands at the top of `typing.hpp`.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Network adapters (CDC-ECM), disks and keyboards: no function here does them yet" breaks
  4: each has to be written against `device_function`. Wanted: a board that is a network
  adapter.
