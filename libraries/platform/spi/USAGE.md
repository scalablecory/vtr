# spi: SPI chips driven while the program does something else

A converter, a flash chip and a display share three wires, and each has a wire of its own
that says "you are meant". One wants its bits in another order, one runs at a tenth of the
speed, and a picture takes milliseconds to send. Here each chip says once what it needs,
and a question to it is a line with `co_await` in it. The task sleeps until the bytes have
moved, and others run.

If your program may stand still meanwhile, [serial-bus](../serial-bus/USAGE.md) is
simpler, and most chip drivers of this repository are written for it. For a flash chip's
contents there is [spi-nor](../../storage/spi-nor/README.md), which works on this library.

## A first program

A knob on an MCP3008, a converter with eight inputs:

<!-- example: examples/spi_knob.cpp -->
```cpp
// Reads how far a knob is turned, from an MCP3008 converter on a simulated SPI bus.
#include <cstdio>
#include <vtr/core/bytes.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/spi/sim.hpp>

namespace spi = vtr::spi;

// The command names one of eight inputs. The answer: a bit of nothing, a zero, the ten bits
// of the number, and four that do not matter.
vtr::task<void> show_knob(spi::chip auto& converter, unsigned input) {
  const auto first = static_cast<std::uint8_t>(0x18 | input % 8);
  const auto answer = co_await spi::command<2>(converter, first);
  if (!answer) {
    std::puts(describe(answer.error()));
    co_return;
  }
  const auto bits = vtr::from_be<std::uint16_t>(*answer);
  if ((bits & 0x4000) != 0) // the chip sends a 0 here
    std::puts("no chip answers");
  else
    std::printf("the knob is at %.0f %%\n", ((bits >> 4) & 0x3ff) * 100.0 / 1023);
}

// The bench: a chip select begins a transaction, and each byte in gives a byte out.
struct mcp3008 final : spi::sim::target {
  unsigned value = 0;
  unsigned got = 0;
  bool asked = false;
  void select(const spi::device_config&, std::uint32_t) noexcept override { got = 0; }
  std::uint32_t exchange(std::uint32_t byte) noexcept override {
    if (++got == 1)
      asked = (byte & 0xf8) == 0x18;
    if (got == 1 || !asked)
      return 0xff; // not driven yet
    return got == 2 ? 0x80 | value >> 4 : (value << 4) & 0xff;
  }
};

int main() {
  vtr::paged_buffer_pool<> buffers(16); // what travels on the wire; before the bus
  spi::sim::controller<2> bus;          // two chip selects
  mcp3008 part;
  bus.connect(0, &part);
  auto converter = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 1'000'000});
  auto nothing = spi::chip_at(bus, buffers, {.chip_select = 1, .max_hz = 1'000'000});
  if (!converter || !nothing)
    return 1;

  for (const unsigned value : {0u, 700u, 1023u}) {
    part.value = value;
    vtr::exec::run(show_knob(*converter, 0), bus);
  }
  vtr::exec::run(show_knob(*nothing, 0), bus);
}
```

<!-- output: examples/spi_knob.out -->
```text
the knob is at 0 %
the knob is at 68 %
the knob is at 100 %
no chip answers
```

`chip_at` takes everything that a chip needs, and `max_hz` has no usable default.
`command<2>` sends one byte and reads two, under one chip select, and `from_be` makes a
number of them. `exec::run` runs a task to its end and drives the bus meanwhile. Link
`vtr::spi`, `vtr::executor` and `vtr::pools`.

**Nobody says no on SPI.** The last line comes from a transfer that succeeded: with no
chip there, every bit read as 1. So look for something that only your chip sends. This one
sends a 0 before its number. Where the idle line rests low, as on a Raspberry Pi, a
missing chip still looks like a knob at 0 %, unless you add a resistor that pulls the line
high.

The bytes on the wire live in the pool's buffers, since the bus works on them while your
task sleeps. A call takes one, and it goes back when the transfer has ended. **The pool
must outlive the bus**, and the bus every chip on it, so they are declared in this order.
The command is one of a buffer's bytes: with buffers of 16, a call moves up to 15 more.
One that asks for more is refused with `invalid_argument`.

Nothing here has a coroutine frame of its own. A task that you write has one, from the
heap.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Send a command, with data or for an answer

A flash chip says who it is when it gets the command 0x9f:

<!-- example: examples/spi_who.hpp#who -->
```cpp
struct identity {
  unsigned maker = 0; // 0xef is Winbond, 0 is nobody
  unsigned kind = 0;
  unsigned size = 0; // 20 is 2 to the 20th bytes, as most makers count
};

vtr::task<spi::result<identity>> who_is_there(spi::chip auto& flash) {
  const auto id = co_await spi::command<3>(flash, 0x9f);
  if (!id)
    co_return std::unexpected(id.error());
  if (spi::silent(*id)) // all ones or all zeros: no chip drives the line
    co_return identity{};
  const auto [maker, kind, size] = *id;
  co_return identity{std::to_integer<unsigned>(maker), std::to_integer<unsigned>(kind),
                     std::to_integer<unsigned>(size)};
}
```

`silent` is true for an answer of only ones or only zeros. A flash chip that is there can
look like that, too. It ignores this command while it erases or writes, and that goes on
when your board restarts in the middle of it. It also does in its deepest sleep, until it
gets the command 0xab. Ask again before you give up.

`co_await spi::command(flash, 0x06)` sends a command alone, and `command(flash, 0x02,
bytes)` one with its data. The chip select goes off after each, and a flash chip starts an
erase or a write at that moment. So one command is one call.

What a call cannot say goes through the device itself, `flash.device().transfer(...)`: an
answer that comes while the command goes out, or a command of several bytes. A message has
up to four parts, and you lay out its buffer yourself. [`spi.hpp`](include/vtr/spi/spi.hpp)
says how.

A chip that is not in mode 0, or sends its lowest bit first, says so in its configuration:
`{.chip_select = 1, .mode = spi::mode::mode3, .max_hz = 4'000'000}`. One with words of 12
bits says `.word_bits = 12`, and takes `transfer` alone: a word of 9 to 16 bits is two
bytes of the buffer, the low one first. `chip_at` refuses what the controller cannot do,
so check it.

## Put it on a board

`who_is_there` takes any chip, so on a board only the bus is new. This is a Raspberry Pi
3 with no operating system:

<!-- example: examples/spi_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
namespace spi = vtr::spi;
using registers = vtr::regs::mmio_bus<>;

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided.
spi::result<who::identity> who_is_on_pi(std::uint32_t core_hz) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::spi0))
    return std::unexpected(spi::error::fault);

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them
  pi::spi0 bus(registers(0x3f20'4000), clock, {.core_hz = core_hz});
  auto chip = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 10'000'000});
  if (!chip)
    return std::unexpected(chip.error());
  return vtr::exec::run(who::who_is_there(*chip), bus);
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

A Raspberry Pi Pico 2 has a [driver](../../../hal/rp2350/README.md) that waits for its
bus. `spi::immediate bus(driver);` makes a bus for your tasks out of it. The tasks stay as
they are, but nothing else runs while the bytes move: 32 us for four of them at 1 MHz. It
does not do an `exchange`, words of another size than 8 bits, or bits in another order.

## When it goes wrong

`command` does not throw: its result holds an `spi::error`. After a failed one the chip may
have changed, since bytes went out. `describe` has a text for each error to show, and they
mean:

- `timeout`: the transfer did not end in time. With more than 64 bytes on the Pi, it can
  also be your loop that came too late.
- `timed_out`: a limit of your own, from [`io::within`](../../io/async-io/README.md),
  passed.
- `fault`: it failed in another way, such as bytes that arrived faster than it was asked.
- `no_buffer_space`: the pool had no buffer, or too many transfers are waiting; a
  controller takes 8 as it comes.
- `invalid_argument`: more bytes than a buffer holds, or a chip with words of more than 8
  bits. Nothing was sent.

From `chip_at` come `unsupported`, `in_use` for a chip select that another chip has, and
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
the bus controller failed
nobody there
nobody there
the controller did not finish in time
after 100 ms
```

A line shorted to ground and a missing chip look the same to a program, as they do on a
bench. The 100 ms took no real time: `exec::run` moves the simulator's clock.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

A command and its answer are one line, on a simulated bus and on a board. There are
controllers for the Pi and other chips, and one set of tests that they pass. Displays, and
chips with commands of several bytes, still go the long way.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `auto converter = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 1'000'000});`
  breaks 2: without `max_hz` it compiles, and is refused when it runs. Wanted: a compiler
  error.
- `vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them` breaks
  5: only the comment keeps the order of two lines. Wanted: the wrong order refused by the
  compiler.
- "a chip select held across transactions" breaks 4: a display that wants a command and
  then a picture larger than one buffer cannot have it. Wanted: `chip.hold()`, a chip
  select that a scope keeps on.
- "a command of several bytes" breaks 4: reading a flash chip's contents takes an address
  with the command. Wanted: `spi::command<64>(flash, std::array{...})`.
- Held by the release check: `vtr/spi/spi.hpp device_config`.
