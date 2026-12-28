# arm: a coroutine reads the serial port of an Arm board

A barcode scanner sends thirteen digits, whenever somebody holds a bottle under it. On a
board without an operating system you would write an interrupt handler that puts each
character into a ring, and a state machine that takes them out. With this library a
coroutine waits for characters with `co_await`, and on a board the processor sleeps until
they come. The same coroutine runs on a PC, over a model of the port that can damage a
character or pull the plug, so you can try that before you have a board.

The port has to be a PL011, Arm's own: Raspberry Pis have one, and so has QEMU's `virt`
board. A character has 8 bits, no parity and one stop bit; nothing else can be set. The
library has two more of Arm's parts,
[a clock and an interrupt controller](#whole-lines-the-date-and-the-interrupts).

**Where it works today:**

| Where | |
|---|---|
| a PC, on a model of the port | yes: the first program |
| QEMU's `virt`, `raspi3b` and `raspi4b` | yes |
| a real Raspberry Pi 3 or 4 | not tried |
| a Raspberry Pi 5 | not tried, and nothing here starts on it |

QEMU's port has no speed: it does not show a wrong clock or a noisy line. If your board
runs Linux, use its serial port there, `/dev/serial0` on a Raspberry Pi; you do not need
this. Without Linux, [Circle](https://github.com/rsta2/circle) has driven these ports on
real Raspberry Pis for years.

**Two things to know before you connect a wire to a Raspberry Pi:**

- **Its pins take 3.3 V, and more can destroy it.** A device with 5 V, or one with an
  RS-232 plug, needs a level converter in between.
- **On a Pi 3 and a Pi 4 the PL011 is connected to the Bluetooth chip,** and the pins have
  another, simpler port. Under Linux, the line `dtoverlay=disable-bt` in `config.txt`
  gives the PL011 to the pins, GPIO 14 and 15. For a program without Linux, nobody has
  tried here what it takes.

## A first program

The till of a shop, on a PC. It opens no port of the PC: the bench is a model of a PL011,
with another one as the scanner at the far end of the line.

<!-- example: examples/arm_scanner.cpp -->
```cpp
// The till of arm_scanner.hpp on a PC, over a model of the PL011's registers, with a second
// model as the scanner at the other end of the line.
#include "arm_scanner.hpp"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <vtr/arm/pl011_stream.hpp>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace uart = vtr::arm::pl011;

// The bench: the scanner, and a clock that goes on by a character's time at each step.
struct bench {
  struct clock {
    const bench* on;
    vtr::time::instant now() const noexcept { return on->time; }
  };
  vtr::arm::testing::pl011_model port, scanner;
  vtr::time::instant time{};

  bench() {
    port.peer = &scanner; // what the port sends, the scanner gets
    scanner.peer = &port;
  }
  void scan(std::string_view code) {
    for (const char digit : code)
      scanner.tx.push_back(static_cast<std::uint8_t>(digit));
    scanner.tx.push_back('\r');
  }
  void unplug() { scanner.break_pending = true; }
  void step() { // one character each way; a '#' arrives damaged
    port.step();
    if (!scanner.tx.empty() && scanner.tx.front() == '#') {
      scanner.tx.pop_front();
      port.receive(uart::dr_fe | '1');
    } else {
      scanner.step();
    }
    time = time + vtr::time::microseconds(1042); // at 9600 baud
  }
};

vtr::task<void> shop(auto& scanner, auto& buffers, std::optional<int>& out_taken) {
  out_taken = co_await till::take_codes(scanner, buffers, 3, [](std::string_view code) {
    std::printf("sold: %.*s\n", static_cast<int>(code.size()), code.data());
  });
}

int main() {
  bench desk;
  uart::port port(desk.port.bus(), bench::clock{&desk});
  if (!port.open(48'000'000, 9600)) // the clock that feeds the PL011, and the line's speed
    return 1;
  auto scanner = port.connect();

  vtr::fixed_buffer_pool<64, 2> buffers;
  std::optional<int> taken; // empty until the till is closed
  vtr::start_detached(shop(scanner, buffers, taken));

  desk.scan("4006381333931");
  desk.scan("400638#333931");
  desk.scan("5901234123457");
  desk.unplug();
  while (!taken) {
    desk.step();
    port.poll(); // on a board: when the PL011 raises its interrupt
  }
  std::printf("%d codes, %u beeps, %u damaged character\n", *taken,
              static_cast<unsigned>(desk.scanner.rx.size()),
              static_cast<unsigned>(port.counters().errors));
}
```

<!-- output: examples/arm_scanner.out -->
```text
sold: 4006381333931
sold: 5901234123457
2 codes, 2 beeps, 1 damaged character
```

The second code lost a digit on the way, so it is not sold and the scanner does not beep.

The till itself is in the header. It takes a code, checks its last digit, and lets the
scanner beep. It has no word of the port and works on any stream of bytes, a TCP
connection too. A `read` gives what has come so far: a part of a code, or the end of one
and the start of the next.

<!-- example: examples/arm_scanner.hpp -->
```cpp
// A till with a barcode scanner on its serial port. The scanner sends the 13 digits of a
// product and the end of a line. arm_scanner.cpp runs this on a model of the port,
// arm_scanner_virt.cpp on the port of QEMU's virt board.
#pragma once

#include <array>
#include <cstddef>
#include <string_view>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/stream_util.hpp>

namespace till {

// The last digit is made from the other twelve, so a code with a digit lost shows it.
constexpr bool whole(std::string_view code) {
  unsigned sum = 0;
  for (std::size_t i = 0; i < code.size(); ++i) {
    if (code[i] < '0' || code[i] > '9')
      return false;
    sum += static_cast<unsigned>(code[i] - '0') * (i % 2 == 0 ? 1 : 3);
  }
  return code.size() == 13 && sum % 10 == 0;
}

// Takes codes until `wanted` whole ones have come, or the line ends. Returns how many came.
// What the last read brought behind them is gone. The scanner beeps when it gets a BEL.
vtr::task<int> take_codes(vtr::io::byte_stream auto& scanner, auto& buffers, int wanted,
                          void (*sell)(std::string_view code)) {
  std::array<char, 13> code{};
  std::size_t size = 0; // of this line, also when it is longer than a code
  int taken = 0;
  while (taken < wanted) {
    auto got = co_await scanner.read(buffers.try_acquire());
    if (!got.status || *got.status == 0)
      break;
    for (const std::byte byte : got.buffer.bytes()) { // a part of a line, or two lines
      const char c = std::to_integer<char>(byte);
      if (c != '\r' && c != '\n') {
        if (size < code.size())
          code[size] = c;
        ++size;
        continue;
      }
      if (size == code.size() && whole({code.data(), size})) {
        sell({code.data(), size});
        ++taken;
        auto beep = buffers.try_acquire();
        beep.append(1)[0] = std::byte{'\a'};
        co_await vtr::io::write_all(scanner, std::move(beep));
        if (taken == wanted)
          break; // one read can bring more codes than are wanted
      }
      size = 0;
    }
  }
  co_return taken;
}

} // namespace till
```

Link `vtr::arm`, `vtr::coro` and `vtr::pools`.
[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a board

`take_codes` stays as it is. The bench goes, and an interrupt says when to look at the
port. This is for QEMU's `virt` board, on a 64-bit processor, with
[`aarch64`](../aarch64/USAGE.md) for the interrupts and the sleep:

<!-- example: examples/arm_scanner_virt.cpp#board -->
```cpp
namespace a64 = vtr::aarch64;
using serial_port = vtr::arm::pl011::port<vtr::regs::mmio_bus<>, a64::counter_clock>;

constexpr std::uintptr_t registers = 0x0900'0000; // from the board's manual or device tree
constexpr std::uint64_t feeding_clock = 24'000'000;
constexpr std::uint32_t interrupt = 33; // the GIC's number for it
constexpr unsigned line = 3;            // the number that this program gives it

// Serves the port after each interrupt. The wait lets the port raise the next.
vtr::task<void> serve(serial_port& port, a64::interrupt_source& raised,
                      vtr::io::cancel_token stop) {
  while (co_await raised.wait(line, stop))
    port.poll();
}

vtr::task<void> open_till(serial_port& port, int wanted, void (*sell)(std::string_view code),
                          int& out_taken) {
  auto scanner = port.connect();
  vtr::paged_buffer_pool<> buffers{64};
  constexpr std::string_view open = "scan now\r\n"; // what came before `port.open` may be lost
  auto text = buffers.try_acquire();
  std::ranges::copy(std::as_bytes(std::span(open)), text.append(open.size()).begin());
  co_await vtr::io::write_all(scanner, std::move(text));
  out_taken = co_await till::take_codes(scanner, buffers, wanted, sell);
}

vtr::task<void> run_till(serial_port& port, a64::interrupt_source& raised, int wanted,
                         void (*sell)(std::string_view code), int& out_taken) {
  vtr::io::cancel_source closed;
  co_await vtr::exec::when_any(closed, serve(port, raised, closed.token()),
                               open_till(port, wanted, sell, out_taken));
}

// Sells `wanted` products. Returns how many were sold, or -1 if the port cannot be used.
int till_on_virt(int wanted, void (*sell)(std::string_view code)) {
  a64::counter_clock clock;
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  a64::interrupt_source raised(executor);
  a64::set_interrupt_sink(&raised);
  static bool bound = false; // once: an interrupt is bound for as long as the program runs
  if (!bound)
    bound = a64::bind_level_spi(raised, interrupt, line);

  serial_port port(vtr::regs::mmio_bus<>(registers), clock);
  port.set_kick([](void*) noexcept { a64::self_interrupt(line); }, nullptr);
  int taken = -1;
  if (bound && port.open(feeding_clock, 9600)) {
    a64::idle_source idle; // stops the processor until an interrupt
    vtr::exec::run(executor, run_till(port, raised, wanted, sell, taken), idle, raised);
    port.stop();
  }
  a64::set_interrupt_sink(nullptr); // on every way out: `raised` ends here
  return taken;
}
```

- **For another board,** change the address, the clock and the interrupt at the top. Its
  device tree has them, and
  [`devicetree`](../../libraries/platform/devicetree/USAGE.md) reads it for you. The
  board's firmware must have connected the port to its pins and started its clock: this
  library does neither.
  - **The interrupt's number in the tree is 32 too small** for a shared interrupt, the
    kind that a serial port has. `vtr::arm::gic::decode_spi` makes the right one of the
    tree's three numbers. With the wrong one the program waits for ever.
  - **On a Raspberry Pi the tree does not have the clock.** The firmware knows it:
    [`bcm2835`](../bcm2835/USAGE.md) asks, with `clock_rate(clock_id::uart)`. With 0 for
    the clock, `open` leaves the speed as the firmware set it, and does not look at your
    9600.
  - **On a Raspberry Pi 3 `bind_level_spi` returns false:** it has another interrupt
    controller. [`uart_demo.cpp`](../../platforms/aarch64-kernel/demo/uart_demo.cpp) runs
    on both, by the platform's `bind_irq`.
- **Bind the interrupt once.** It stays bound, and binding it again gives false. So
  `till_on_virt` remembers, and you may call it as often as you like.
- **`port.poll()` comes before the next `wait`,** which opens the interrupt again. The
  other way round the port still holds it, and it comes at once, for ever.
- **`port.stop()` drops what is still in the port's memory.** Here that is nothing: the
  last beep went to the hardware at once. After a longer text, poll the port until
  `port.counters().sent` has all of it.
- **`set_kick` is needed.** The port calls it when it wants to be polled though no
  interrupt will come: after a `read` was canceled, for example. Without it that `read`
  ends only when the next character comes.
- **Tell the other side when you are ready,** through the open port, as `open_till` does.
  What comes before `open` may be lost.
- **If your console is on the same port,** print nothing while the stream is open: it
  would go out in the middle of what the program writes.

This boots it, among the programs of other guides, and types three codes into the port, of
which the first has a wrong digit:
`tools/check.py test --show "arm:" -p qemu-aarch64-kernel kernel_guides_virt_qemu`.

<!-- expected: ../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_virt_qemu -->
```text
guides: arm: sold 4006381333931
guides: arm: sold 5901234123457
```

How a program gets onto such a board is in
[`aarch64`'s guide](../aarch64/USAGE.md#a-program-of-your-own).

## Stop waiting after a while

A GPS receiver sends a line every second. If it is quiet for two, something is wrong.
`deadline` ends the `read` then, unless it is gone before, as it is at the end of each
round of this loop:

<!-- example: examples/arm_silence.cpp#limit -->
```cpp
vtr::task<void> listen(vtr::exec::executor& executor, vtr::io::byte_stream auto& receiver,
                       auto& buffers) {
  while (true) {
    vtr::io::cancel_source silence;
    vtr::exec::executor::deadline limit(executor, silence, executor.now() + vtr::time::seconds(2));
    auto got = co_await receiver.read(buffers.try_acquire(), silence.token());
    if (!got.status) { // canceled, by the limit
      std::puts("nothing for 2 seconds");
      co_return;
    }
    if (*got.status == 0)
      co_return;
    const auto text = got.buffer.bytes();
    std::printf("%.*s", static_cast<int>(text.size()), reinterpret_cast<const char*>(text.data()));
  }
}
```

The executor keeps the time, so the program runs in `exec::run`, as on the board above. On
a PC the bench stands in for the interrupt and the sleep:

<!-- example: examples/arm_silence.cpp#loop -->
```cpp
// What a board's idle source and interrupt do: the loop polls the port, and goes on in time
// when nobody has anything to do.
struct bench_events {
  bench& desk;
  vtr::arm::pl011::port<vtr::arm::testing::pl011_model::space::bus_type, bench::clock>& port;
  bool poll() noexcept {
    port.poll();
    return false;
  }
  void wait(vtr::time::instant) noexcept { desk.step(); }
};

int main() {
  bench desk;
  bench::clock clock{&desk};
  vtr::arm::pl011::port port(desk.registers.bus(), clock);
  if (!port.open(48'000'000, 4800))
    return 1;
  auto receiver = port.connect();

  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  vtr::fixed_buffer_pool<64, 1> buffers;
  bench_events events{desk, port};
  vtr::exec::run(executor, listen(executor, receiver, buffers), events);
}
```

The receiver is unplugged in the middle of its second line:

<!-- output: examples/arm_silence.out -->
```text
$GPGLL,4807.038,N,01131.000,E,122031,A
$GPGLL,4807.040,N,nothing for 2 seconds
```

What came before the silence is not lost: an earlier `read` gave it. Link `vtr::executor`
too.

## When it goes wrong

| What happens | What you see |
|---|---|
| a character arrives damaged | it is left out; `port.counters().errors` counts it |
| the other end sends too fast, or nobody reads | 512 characters wait in the port's memory, and 32 more in the hardware (16 on a Raspberry Pi 3 and in QEMU). After that some are lost. `counters().overruns` counts how often that was found, not how many are lost |
| the other end holds the line down for longer than a character (a "BREAK"). An unplugged one may do that, or be quiet: set [a limit](#stop-waiting-after-a-while) | `read` gives 0 bytes, now and from then on. To begin again: `scanner = port.connect();` |
| `open` cannot make the speed from its clock, to 3% | it returns false |
| you read or write after `close()` or `port.stop()` | an exception, `vtr::state_conflict` |
| you read into a buffer without room, or an empty one from a pool that has none left | an exception, `vtr::invalid_argument` |

**A port has one stream.** `connect` makes a new one and closes the last one's handle,
wherever that is. A `read` that still waits on it ends with `vtr::state_conflict`.

**A lost character is not reported by `read`.** The line has no way to ask for it again.
So what you send over it needs a check of its own, as the last digit of a barcode is. If
the end of a line is lost, two lines become one.

The end works the other way round, too: `scanner.close()`, or `shutdown_write()`, sends a
BREAK when the last byte is out. Keep polling the port until then, and call `port.stop()`
only after it.

## Whole lines, the date, and the interrupts

**`arm::pl011::receiver`** is the same port for a program that wants whole lines and
nothing else: [`serial-port`](../../libraries/platform/serial-port/USAGE.md) gives them,
and drops those of which a character was damaged or lost.

**`arm::pl031::read_seconds`** reads Arm's PL031, a clock that counts seconds: on QEMU's
`virt` it is the seconds since 1970. It gives `stopped` if the clock does not run, and
`not_pl031` if there is another part at the address; `describe` says either in words.

**`arm::gic::gicv2`** is the interrupt controller of the Raspberry Pi 4 and of many
boards with 64-bit Arm processors. You need it only if you write a platform: `aarch64` has
it inside, and `a64::bind_level_spi` above is a call to it.

## Testing your program

Take `bench` from the first program: it is the port's model,
`vtr/arm/testing/pl011_model.hpp`, and another one as the scanner. The model has the
registers, both FIFOs of 32 characters and the interrupts. It counts in `misuse` what the
hardware's manual forbids. What a model sends goes to its `peer`, one character for each
`step()`, whatever the speed that `open` got, and `receive` puts one in from outside:
`receive(uart::dr_fe | '1')` is a damaged one. For a scanner that sends too fast, call
`receive` more than 32 times without a `poll()`.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The port passes the tests that every byte stream here has to pass, over the model. On QEMU
it carries typed and looped text on a Raspberry Pi 3, a Raspberry Pi 4 and `virt`.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `port.set_kick([](void*) noexcept { a64::self_interrupt(line); }, nullptr);` breaks 2: a
  program that forgets it runs, until a `read` is canceled and does not end. Wanted: an
  argument of the constructor.
- `while (co_await raised.wait(line, stop))` breaks 1: every board writes the coroutine that
  serves the port, and runs it beside its own. Wanted: it comes with the port.
- `if (!got.status || *got.status == 0)` breaks 2: a damaged or lost character shows in a
  counter, not here. Wanted: `read` ends at the place and says so.
- "Modem lines (RTS/CTS flow control, DTR, DSR, DCD, RI)" breaks 4: a fast sender cannot
  be told to wait.
- "parity and two stop bits" breaks 4: a device that wants them cannot be used.
