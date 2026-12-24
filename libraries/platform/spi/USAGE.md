# spi: SPI chips driven while the program does something else

A converter, a flash chip and a display share three wires, and each has a wire of its own
that says "you are meant". One wants its bits in another order, one runs at a tenth of the
speed, and a picture takes milliseconds to send. Here each chip is a device that says once
what it needs, and a transfer is a line with `co_await` in it. The task sleeps until the
bytes have moved, and others run.

If your program may stand still meanwhile, [serial-bus](../serial-bus/USAGE.md) is
simpler, and most chip drivers of this repository are written for it. For a flash chip's
contents there is [spi-nor](../../storage/spi-nor/README.md), which works on this library.

## A first program

A knob on an MCP3008, a converter with eight inputs:

<!-- example: examples/spi_knob.cpp -->
```cpp
// Reads how far a knob is turned, from an MCP3008 converter on a simulated SPI bus.
#include <array>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/spi/sim.hpp>

namespace spi = vtr::spi;

// The chip takes three bytes, and puts its answer into the last ten bits while it gets them.
vtr::task<void> show_knob(spi::device auto& converter, unsigned input, vtr::lease buffer) {
  const auto bytes = buffer.append(3);
  bytes[0] = std::byte{0x01};                              // start
  bytes[1] = static_cast<std::byte>((8 | input % 8) << 4); // one of eight inputs
  bytes[2] = std::byte{0};
  const auto done = co_await converter.transfer(std::move(buffer), spi::message::exchange(3));
  if (!done.status) {
    std::puts("the bus failed");
    co_return;
  }
  const auto answer = done.buffer.bytes();
  if ((answer[1] & std::byte{0x04}) != std::byte{0}) { // the chip sends a 0 here
    std::puts("no chip answers");
    co_return;
  }
  const unsigned value = std::to_integer<unsigned>(answer[1] & std::byte{0x03}) << 8 |
                         std::to_integer<unsigned>(answer[2]);
  std::printf("the knob is at %.0f %%\n", value * 100.0 / 1023);
}

// The bench: a chip select begins a transaction, and each byte in gives a byte out.
struct mcp3008 final : spi::sim::target {
  unsigned value = 0;
  std::array<std::uint32_t, 3> in{};
  std::size_t got = 0;
  void select(const spi::device_config&, std::uint32_t) noexcept override { got = 0; }
  std::uint32_t exchange(std::uint32_t byte) noexcept override {
    if (got == in.size())
      return 0;
    in[got++] = byte;
    if (got == 1 || in[0] != 0x01)
      return 0xff; // not driven yet
    return got == 2 ? 0xf8 | value >> 8 : value & 0xff;
  }
};

int main() {
  std::array<std::byte, 3> storage; // outlives the bus that writes to it
  spi::sim::controller<2> bus;      // two chip selects
  mcp3008 part;
  bus.connect(0, &part);
  auto converter = bus.attach({.chip_select = 0, .max_hz = 1'000'000});
  auto nothing = bus.attach({.chip_select = 1, .max_hz = 1'000'000});
  if (!converter || !nothing)
    return 1;

  const auto run = [&] {
    while (bus.in_flight() != 0)
      if (!bus.poll()) // resumes a task whose transaction has ended
        bus.advance_to(bus.next_due());
  };
  for (const unsigned value : {0u, 700u, 1023u}) {
    part.value = value;
    vtr::start_detached(show_knob(*converter, 0, vtr::lease::borrow(storage)));
    run();
  }
  vtr::start_detached(show_knob(*nothing, 0, vtr::lease::borrow(storage)));
  run();
}
```

<!-- output: examples/spi_knob.out -->
```text
the knob is at 0 %
the knob is at 68 %
the knob is at 100 %
no chip answers
```

SPI moves a byte out and a byte in at the same time. `exchange(3)` keeps both: the answer
replaces what was sent. `attach` takes everything that a chip needs, and `max_hz` has no
usable default. Link `vtr::spi`.

**Nobody says no on SPI.** The last line comes from a transfer that succeeded: with no
chip there, every bit read as 1. So look for something that only your chip sends. This one
sends a 0 before its number. Where the idle line rests low, as on a Raspberry Pi, a
missing chip still looks like a knob at 0 %, unless you add a resistor that pulls the line
high.

The `vtr::lease` is the buffer's owner. It goes into the transfer and comes back in
`done.buffer`, because the bus writes to it while your task sleeps. The memory behind it
must outlive the bus, and the bus every task that uses it, so `storage` comes first in
`main`. The buffer comes back full. To use it again, make `done` a plain `auto`, then
`buffer = std::move(done.buffer);` and `buffer.clear();`.

The loop in `main` ends when nothing is on the bus. A task that sends one transfer after
another keeps it going. One that also waits for something else needs an
[executor](../../io/executor/README.md), and a loop that ends when the task has: [the adc
guide](../adc/USAGE.md) has one, under "Testing your program".

A transfer allocates nothing. Each call of a task takes its frame from the heap.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Send a command, then read the answer

Most chips want a command first. `write_read` drops what arrives during the command, and
the chip select stays on in between:

<!-- example: examples/spi_who.hpp#who -->
```cpp
// The maker (0xef is Winbond), the kind, and the size: 20 is 2 to the 20th bytes, as most
// makers count.
using identity = std::array<std::uint8_t, 3>;

// `buffer` is empty, with room for 4 bytes. When nobody is there, all three are 0.
vtr::task<spi::result<identity>> who_is_there(spi::device auto& chip, vtr::lease buffer) {
  buffer.append(4)[0] = std::byte{0x9f}; // the command, then room for the answer
  const auto done = co_await chip.transfer(std::move(buffer), spi::message::write_read(1, 3));
  if (!done.status)
    co_return std::unexpected(done.status.error());
  identity found{};
  if (done.buffer.bytes()[1] != std::byte{0xff}) // else nobody drives the line: it rests high
    for (std::size_t i = 0; i < found.size(); ++i)
      found[i] = std::to_integer<std::uint8_t>(done.buffer.bytes()[1 + i]);
  co_return found;
}
```

A message has up to four such parts, made with `.then(...)`, and moves at most one buffer.
The chip select goes off after each message, and a flash chip starts an erase or a write
at that moment. So one command is one message.

A flash chip that is there can look like nobody, too. It ignores this command while it
erases or writes, and that goes on when your board restarts in the middle of it. It also
does in its deepest sleep, until it gets the command 0xab. Ask again before you give up.

A chip that is not in mode 0, or sends its lowest bit first, or has words of 12 bits, says
so in its configuration: `{.chip_select = 1, .mode = spi::mode::mode3, .word_bits = 12,
.max_hz = 4'000'000}`. A word of 9 to 16 bits takes two bytes of the buffer, the low one
first. `attach` refuses what the controller cannot do, so check it.

## Put it on a board

`who_is_there` takes any device, so on a board only the bus is new. This is a Raspberry Pi
3 with no operating system:

<!-- example: examples/spi_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
namespace spi = vtr::spi;
using registers = vtr::regs::mmio_bus<>;

vtr::task<void> keep(vtr::task<spi::result<who::identity>> work,
                     std::optional<spi::result<who::identity>>& out_found) {
  out_found = co_await std::move(work);
}

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided.
spi::result<who::identity> who_is_on_pi(std::uint32_t core_hz, vtr::lease buffer) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::spi0))
    return std::unexpected(spi::error::fault);

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::spi0 bus(registers(0x3f20'4000), clock, {.core_hz = core_hz});
  auto chip = bus.attach({.chip_select = 0, .max_hz = 10'000'000});
  if (!chip)
    return std::unexpected(chip.error());

  std::optional<spi::result<who::identity>> found; // empty until the task has ended
  if (!vtr::start_detached(keep(who::who_is_there(*chip, std::move(buffer)), found)))
    return std::unexpected(spi::error::fault); // no memory for the task
  while (!found.has_value())
    bus.poll();
  return *found;
}
```

QEMU has a model of this board and of a Winbond flash chip of 1 MiB:

<!-- expected: ../../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_raspi3b_qemu -->
```text
guides: spi: maker ef, kind 50, size 20
```

It has not run on a real Pi, and QEMU moves the bytes in no time, so neither the clock nor
the mode was tried. The addresses are the Pi 3's, and [a
demo](../../../platforms/aarch64-kernel/demo/guides_pi_demo.cpp) maps them.

The demo reads `core_hz` from a device tree made for QEMU, and the Pi's own tree does not
have it. On a Pi set `core_freq` and `core_freq_min` to one value in config.txt and ask
the firmware ([`firmware::clock_rate`](../../../hal/bcm2835/README.md)). With too low a
number the bus runs too fast.

Controllers for the Pi 5 are in [hal/rp1](../../../hal/rp1/README.md), and for other chips
with the same block in [hal/designware](../../../hal/designware/README.md). There is none
for the buses that Linux gives a program (`/dev/spidev0.0`).

## When it goes wrong

`transfer` does not throw. `done.status` holds an `spi::error`, and `done.transferred`
says how many bytes had moved, at least. They went out: after a failed write the chip may
have changed.

- `timeout`: the transfer did not end in time. With more than 64 bytes on the Pi, it can
  also be your loop that came too late.
- `fault`: it failed in another way, such as bytes that arrived faster than it was asked.
- `no_buffer_space`: too many transfers are waiting; a controller takes 8 as it comes.
- `invalid_argument`: the message does not fit the buffer, or has half a word in it.

From `attach` come `unsupported`, `in_use` for a chip select that another device has, and
`invalid_argument` for one that is not there or a clock of 0.

What no error tells you: a missing chip, a wrong mode and a clock that is too fast. All
three give wrong bytes. Read an identity first, at a low clock.

## Testing your program

A chip on the simulated bus is a class. `select` begins a transaction, and `exchange` gets
each byte and gives one back:

<!-- example: examples/spi_who.cpp#chip -->
```cpp
struct flash final : spi::sim::target {
  std::array<std::uint8_t, 4> answer{0xff, 0xef, 0x40, 0x14}; // to the command, then after it
  std::size_t at = 0;
  bool asked = false;
  void select(const spi::device_config&, std::uint32_t) noexcept override { at = 0; }
  std::uint32_t exchange(std::uint32_t byte) noexcept override {
    if (at == 0)
      asked = byte == 0x9f;
    return asked && at < answer.size() ? answer[at++] : 0xff;
  }
};
```

Then things break. `ask()` runs `who_is_there` once and prints what it returned:

<!-- example: examples/spi_who.cpp#faults -->
```cpp
ask();
bus.fail_next(spi::error::fault, 2); // after two bytes
ask();
bus.stick_miso(false); // the line that the chip answers on has a short to ground
ask();
bus.unstick_miso();
bus.connect(0, nullptr); // no chip
ask();

bus.stall = true; // the controller stops
const auto before = bus.now();
ask();
std::printf("after %lld ms\n", static_cast<long long>((bus.now() - before).ns / 1'000'000));
```

<!-- output: examples/spi_who.out -->
```text
maker ef, kind 40, size 20
the bus failed
nobody there
nobody there
the controller does not finish
after 100 ms
```

A line shorted to ground and a missing chip look the same to a program, as they do on a
bench. The 100 ms took no real time: the loop in `main` moves the simulator's clock.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The interface has controllers for the Pi and other chips, and one set of tests that they
pass. What a program writes around it is still too much: the buffer's layout and the loop.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `buffer.append(4)[0] = std::byte{0x9f}; // the command, then room for the answer` breaks
  1: the lengths are said twice, in the buffer and in the message. Wanted:
  `co_await chip.command<3>(0x9f)`.
- `std::array<std::byte, 3> storage; // outlives the bus that writes to it` breaks 5:
  nothing but the comment keeps the memory alive for as long as the bus needs it. Wanted:
  a small buffer inside the operation, for transfers of a few bytes.
- `auto converter = bus.attach({.chip_select = 0, .max_hz = 1'000'000});` breaks 2:
  without `max_hz` it compiles, and is refused when it runs. Wanted: a compiler error.
- `while (bus.in_flight() != 0)` breaks 4: each program writes the loop that drives the
  bus, and here one that never sleeps. Wanted: `bus.run(show_knob(converter, 0))`.
- `vtr::task<void> keep(vtr::task<spi::result<who::identity>> work,` breaks 1: a result
  can leave a task only through a task that stores it. Wanted:
  `bus.run(who_is_there(chip))`.
- `std::puts(found.error() == spi::error::timeout ? "the controller does not finish"`
  breaks 2: the errors have names in the source and no text. Wanted:
  `describe(found.error())`.
- "a chip select held across transactions" breaks 4: a display that wants a command and
  then a picture larger than one buffer cannot have it. Wanted: `chip.hold()`, a chip
  select that a scope keeps on.
- Held by the release check: `vtr/spi/spi.hpp device_config`.
