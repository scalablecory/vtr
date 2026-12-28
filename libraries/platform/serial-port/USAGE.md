# serial-port: whole lines from a scale, a GPS receiver or a terminal

A scale sends "12.5 kg" and an end of line, again and again. Your program is switched on
in the middle of one and reads "2.5 kg", which looks like a weight. A spark on the cable
turns a 2 into something else. The program paints a picture, and three characters are
gone.

Here `co_await port.read_line(room)` gives you a line only when all of it came and none of
it was damaged. What was not good is counted, by its reason, and the next good line is
what you get.

It runs on our models and on QEMU's Raspberry Pi 3B. No real serial port has met it yet.
On Linux or Windows, use the system's own serial ports.

## A first program

A scale on a cable that is not the best. The scale and its UART are simulated:

<!-- example: examples/serial_port_first.cpp -->
```cpp
// A scale at a simulated UART: it sends a weight each second, and its cable is not the best.
#include "serial_port_scale.hpp"

#include <cstdio>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/serial/port.hpp>
#include <vtr/serial/testing/sim_receiver.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/time/time.hpp>

namespace serial = vtr::serial;
using vtr::time::milliseconds;
using vtr::time::seconds;

int main() {
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  serial::testing::sim_receiver scale; // the UART, and the scale on its wire
  serial::port<serial::testing::sim_receiver&> port(time, scale);

  world.after(milliseconds(5), [&] { scale.sends(".5 kg\r\n"); }); // it was sending already
  world.after(seconds(1), [&] { scale.sends("12.5 kg\r\n"); });
  world.after(seconds(2), [&] {
    scale.sends("1");
    scale.arrives({'2', serial::flaw::damaged}); // a spark
    scale.sends(".5 kg\r\n");
  });
  world.after(seconds(3), [&] { scale.sends("13.0 kg\r\n"); });
  vtr::io::cancel_source stop;
  world.after(seconds(4), [&] { stop.request_cancel(); });

  port.start();
  vtr::exec::run(time, show_weights(port, stop.token()), world, port);
  const serial::line_stats& all = port.stats();
  std::printf("%llu weights; dropped: %llu cut, %llu damaged\n",
              static_cast<unsigned long long>(all.lines), static_cast<unsigned long long>(all.cut),
              static_cast<unsigned long long>(all.damaged));
}
```

<!-- output: examples/serial_port_first.out -->
```text
12.5 kg   (bad lines so far: 1)
13.0 kg   (bad lines so far: 2)
2 weights; dropped: 1 cut, 1 damaged
```

What it does with the weights works with every UART:

<!-- example: examples/serial_port_scale.hpp#scale -->
```cpp
// Shows each weight that the scale sends, and how many of its lines were bad so far.
vtr::task<void> show_weights(auto& port, vtr::io::cancel_token stop) {
  std::array<char, 32> room;
  while (const auto weight = co_await port.read_line(room, stop)) {
    std::printf("%.*s", static_cast<int>(weight->size()), weight->data());
    if (const auto bad = port.stats().dropped(); bad != 0)
      std::printf("   (bad lines so far: %llu)", static_cast<unsigned long long>(bad));
    std::printf("\n");
  }
}
```

- The first line had begun before the port listened, so it is not shown: ".5 kg" would be
  the rest of something else.
- `room` is yours, and as long as the longest line that you expect. A longer one is
  dropped.
- Show the number of bad lines to a person. One in a day is a spark. If it grows with each
  line, the baud rate is wrong or the plug is loose.
- `stats()` says more: how many were `cut`, `damaged`, `lost`, `too_long`, `unfinished`
  and had `no_room`.

Link `vtr::serial-port`, and for this program `vtr::executor` and `vtr::simulation`.

### On your board

On a Raspberry Pi 3 it is one object, `pi::serial_port`, and
[its guide](../../../hal/raspberry-pi/USAGE.md#a-scale-at-the-serial-port) has the whole
program that boots.

Elsewhere you say which UART it is and where its registers are:

| the UART | its receiver | |
| --- | --- | --- |
| Arm's PL011 | `vtr/arm/pl011_receiver.hpp` | tells of damage and of a BREAK, and holds 32 characters |
| the mini UART of a Raspberry Pi | `vtr/bcm2835/aux_uart_receiver.hpp` | tells of no damage, and holds 8 |
| the Cadence UART of a Zynq | `vtr/cadence/uart_receiver.hpp` | says that something was damaged, and not what: all lines of that moment are dropped |

Set its baud rate through `port.uart()`, call `port.start()`, and give the port to your
loop with the UART's interrupt, as `exec::on_line` does for every device.

`port.uart()` also sends. A scale that wants to be asked gets its question by
`port.uart().put('S')`, character by character. That waits for room in the UART, and your
loop waits with it.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## When each bad line matters

A program that has to know of each bad line, and where in it the fault was, reads the
characters itself. This one writes everything down:

<!-- example: examples/serial_port_each.cpp#each -->
```cpp
// Everything that came, in its order. For a protocol of your own, or a log of a bad cable.
void log_all(serial::receiver auto& uart) {
  std::string line;
  while (const auto got = uart.take()) {
    if (got->what == serial::flaw::damaged && got->placed)
      line += '?';
    else if (got->what == serial::flaw::line_break)
      line += "<break>";
    else if (got->what != serial::flaw::none)
      std::printf("since the last look something was lost or damaged\n");
    else if (got->value == '\n')
      std::printf("%s\n", std::exchange(line, {}).c_str());
    else
      line += got->value;
  }
}
```

<!-- output: examples/serial_port_each.out -->
```text
12.5 kg
1?.5
13.0 kg
13.5 kg
since the last look something was lost or damaged
```

The last line was longer than what the UART holds, so its end is missing. `take()` never
waits: call it when the UART interrupted. A UART is read by a port or by you, not by both.

## A UART of your own

If you write the driver of a UART, give it two functions and every program here runs on
it: `listen(bool)` for its interrupt, and `take()` for its next character with what is
wrong with it. This is one for a chip with a memory and a flag, and one that forgets the
flag. `broken_promise` tries each on a model of the chip and says what it does wrong:

<!-- example: examples/serial_port_own.cpp#own -->
```cpp
struct my_uart {
  my_chip& chip;

  void listen(bool on) noexcept { chip.interrupt_on = on; }
  std::optional<serial::character> take() noexcept {
    if (!chip.held.empty())
      return serial::character{chip.read()};
    if (!chip.overrun)
      return std::nullopt;
    chip.overrun = false;
    return serial::character{0, serial::flaw::lost, false}; // somewhere: the chip knows no place
  }
};

struct forgetful_uart : my_uart { // it does not look at the flag
  std::optional<serial::character> take() noexcept {
    chip.overrun = false;
    return my_uart::take();
  }
};

template <class Uart>
struct bench {
  static constexpr std::size_t depth = my_chip::depth;
  my_chip chip{};
  Uart driver{chip};
  Uart& uart() { return driver; }
  void arrives(char c) { chip.arrives(c); }
  bool raised() { return chip.interrupt_on && !chip.held.empty(); }
};

int main() {
  for (const std::string_view broken : {serial::testing::broken_promise<bench<my_uart>>(),
                                        serial::testing::broken_promise<bench<forgetful_uart>>()})
    if (broken.empty())
      std::printf("it keeps every promise\n");
    else
      std::printf("not kept: %.*s\n", static_cast<int>(broken.size()), broken.data());
}
```

<!-- output: examples/serial_port_own.out -->
```text
it keeps every promise
not kept: characters that are lost are told, once
```

`vtr/serial/receiver.hpp` says what the two functions promise, and which mistakes make a
wrong line that looks right.

## When it goes wrong

- **No line at all, and `damaged` or `lost` grows:** the baud rate is wrong, or the two
  wires are the wrong way round and the port hears itself.
- **No line, and nothing is counted:** no line end comes. A device that sends its values
  without one is read character by character, as above.
- **`too_long` grows:** `room` is shorter than what the device sends.
- **`lost` grows while all else works:** the program does something for too long. A UART
  that holds 16 characters is full after 1.4 ms at 115,200 baud. Do the long work in
  pieces, or take a lower baud rate.
- **`unfinished` grows:** the device stopped in the middle of a line, for ten seconds or
  more. Its cable was pulled, or it was switched off.
- **`read_line` throws "closed":** the port was not started, or was stopped.

## Testing your program

`serial::testing::sim_receiver` is the UART and the wire in the first program. It sends
what you say, damages a character, holds the line in a BREAK, and loses what comes when it
is full. Time is simulated, so an hour of weighing takes no time.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Reading is one line, and a wrong line does not come out of it. Sending is left to the
UART.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `port.uart().put('S')` breaks 4: the loop stands still while the UART is full, 87
  microseconds for each character at 115,200 baud. Wanted:
  `co_await port.write("S\r\n");`.
- Nothing here has met a real UART. Wanted: the scale of the first program on a real
  cable.
