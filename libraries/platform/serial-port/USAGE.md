# serial-port: whole lines from a scale, and labels to a printer

A scale sends "12.5 kg" and an end of line, again and again. Your program is switched on
in the middle of one and reads "2.5 kg", which looks like a weight. A spark on the cable
turns a 2 into something else. The program paints a picture, and three characters are
gone.

Here `co_await port.read_line(room)` gives you a line when all of it came, and drops one
of which something is seen to be missing or wrong. Those are counted, by their reason, and
the next good line is what you get. [Some faults leave no trace on the
wire](#can-i-trust-a-line); where a number matters, read that part too.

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

  world.after(milliseconds(5), [&] { scale.sends(world, "2.5 kg\r\n"); }); // it was sending already
  world.after(seconds(1), [&] { scale.sends(world, "12.5 kg\r\n"); });
  world.after(seconds(2), [&] {
    scale.sends(world, "1");
    scale.sends(world, "2", serial::flaw::damaged); // a spark
    scale.sends(world, ".5 kg\r\n");
  });
  world.after(seconds(3), [&] { scale.sends(world, "13.0 kg\r\n"); });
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

- The first line had begun before the port listened, so it is not shown: "2.5 kg" is the
  rest of something else.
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
| the mini UART of a Raspberry Pi | `vtr/bcm2835/aux_uart_receiver.hpp` | tells of no damage but a BREAK, and holds 8: on a noisy cable a wrong weight can come of it |
| the Cadence UART of a Zynq | `vtr/cadence/uart_receiver.hpp` | says that something was damaged, and not what: all lines of that moment are dropped |

Set its baud rate through `port.uart()`, call `port.start()`, and give the port to your
loop with the UART's interrupt, as `exec::on_line` does for every device.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Asking and printing

Many scales say nothing until they are asked, and a label printer only listens. Here a
parcel is weighed and gets its label:

<!-- example: examples/serial_port_label.cpp#label -->
```cpp
vtr::task<void> label_parcel(auto& time, auto& scale, auto& printer, int number) {
  std::array<char, 32> room;
  try {
    const auto weight = co_await scale.ask(time, "S\r\n", room, seconds(2));
    if (!weight) {
      std::printf("parcel %d: the scale does not answer\n", number);
      co_return;
    }
    const std::string label =
        "Parcel " + std::to_string(number) + "\r\n" + std::string(*weight) + "\r\n";
    co_await printer.write(time, label);
    std::printf("parcel %d: %.*s\n", number, static_cast<int>(weight->size()), weight->data());
  } catch (const vtr::io_failure& failed) {
    std::printf("parcel %d: no label, %s\n", number, failed.what());
  }
}
```

<!-- output: examples/serial_port_label.out -->
```text
  [ Parcel 17  ]
  [ 12.50 kg   ]
parcel 17: 12.50 kg
parcel 18: the scale does not answer
parcel 19: no label, the serial port sends nothing
```

- **`ask` gives you the line that answers, or nothing.** Lines from before the question
  are thrown away, so yesterday's weight is no answer. Two tasks may ask: each waits until
  the other has its answer.
- **It asks when nothing has come for a tenth of a second,** so that no rest of an answer
  is taken for the next one. A program that asks once a second does not notice. One that
  asks as fast as it can gets about eight answers a second, not ten or more.
- **`write` sends all of the text, and your loop goes on meanwhile.** At 9600 baud a
  character takes a millisecond. It ends when the last one has left the pin. Two tasks may
  write: each text goes out whole, one after the other.
- **To go on without waiting for the label, start a second task:**
  `time.spawn(label_parcel(time, scale, printer, 17));`. The ports outlive it.
- **`time` is your program's executor.** `pi::serial_port` on a Raspberry Pi knows it, and
  there it is `port.write(text)`.
- **What you send stays alive and unchanged until the call has ended.** A text made in the
  same `co_await` does, and `label` above, which belongs to its task.
- **With a token, `write` ends when you cancel it,** and says false. The device may have a
  part of the text then, or all of it. The next label may be printed on the rest of a cut
  one, and a label that you write again may come twice: begin each with what your printer
  takes for a new start.
- **Nobody tells you that the printer is unplugged.** The characters go out all the same.
  If it matters, ask: most printers have a question for their state.

### Can I trust an answer?

A line does not say which question it answers. Four things make `ask` give you a wrong
one that looks right:

- **The scale also sends by itself.** A line of its own that comes behind the question is
  taken for the answer. Read such a scale with `read_line`.
- **The scale takes longer than your patience.** Its answer is then the next question's.
  With a scale that is always too slow, each weight is the one of the parcel before, and
  nothing tells you. So be patient for longer than its slowest answer: two seconds cost
  nothing when it is fast.
- **The scale sends a second line, and late.** `ask` throws it away when it comes within a
  tenth of a second behind the first. When yours takes longer, say how long at the start,
  with room to spare: `port.start({.pause = milliseconds(300)})`.
- **The adapter sends an echo.** On two wires (RS-485) many hear what they send, and your
  own `S` comes back as the answer. Switch the echo off.

### Can I trust a line?

Most faults show: a damaged character, one that was lost, a line that stops in the middle.
Four do not, and then `read_line` gives you a wrong number that looks right:

- **The cable is plugged in while the device sends.** The rest of a line, "2.50 kg" of
  "12.50 kg", looks like a line.
- **The plug is loose for less than a tenth of a second** (at 300 baud, 147 ms). What was
  sent meanwhile is missing in the middle.
- **Your program does something for so long** that it does not see a longer gap.
- **A character is damaged into another good one.** A UART without parity has no check.

**If the device sends all the time, believe a number that came twice in a row.** The rest
of a line comes once, and the next line is whole. The scale's display [on a Raspberry
Pi](../../../hal/raspberry-pi/USAGE.md#a-scale-at-the-serial-port) does that with one
variable. A plug that shakes in time with the lines can still cut two of them at the same
place.

**If it sends once,** when somebody presses its button, let it send a check sum or a fixed
number of characters, and look at that.

A fault at the end of a line costs the next line too, whenever that comes: the port cannot
tell a damaged line end from the first character of a line. So a press of the scale's
button can show nothing, and `stats()` has counted why.

### A person at a terminal

People stop in the middle of a line, and a port gives up a line that does so for a tenth
of a second. Say how long a person may think: `port.start({.pause = seconds(10)})`.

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

If you write the driver of a UART, give it three functions and every program here runs on
it: `baud()` for its rate, `listen(bool)` for its interrupt, and `take()` for its next
character with what is wrong with it. This is one for a chip with a memory and a flag, and
one that forgets the flag. `broken_promise` tries each on a model of the chip and says
what it does wrong:

<!-- example: examples/serial_port_own.cpp#own -->
```cpp
struct my_uart {
  my_chip& chip;

  std::uint32_t baud() const noexcept { return 9600; } // what its registers are set to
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
not kept: a fault while nobody listens is told
```

`vtr/serial/receiver.hpp` says what the three functions promise, and which mistakes make a
wrong line that looks right. Three more, `room()`, `send(c)` and `drained()`, and the port
sends too: `vtr/serial/sender.hpp`, with `broken_sender_promise` to try them.

## When it goes wrong

- **No line at all, and `damaged` or `lost` grows:** the baud rate is wrong, or the two
  wires are the wrong way round and the port hears itself.
- **No line, and nothing is counted:** no line end comes. A device that sends its values
  without one is read character by character, as above.
- **`too_long` grows:** `room` is shorter than what the device sends.
- **`lost` grows while all else works:** the program does something for too long. A UART
  that holds 16 characters is full after 1.4 ms at 115,200 baud. Do the long work in
  pieces, or take a lower baud rate.
- **`unfinished` grows:** the device stopped in the middle of a line for a tenth of a
  second or more. Its cable was pulled, or it was switched off. If it grows with each line
  and none is given, the device makes such a pause in each: say how long with `.pause`, as
  for a person above.
- **A device that is switched off** says nothing, and `read_line` waits. The last number
  that you showed is old then: note when it came, as [the scale's
  display](../../../hal/raspberry-pi/USAGE.md#a-scale-at-the-serial-port) does.
- **"closed" is thrown:** the port was not started, or was stopped.
- **"the serial port sends nothing" is thrown by `write`:** the UART's clock is off, or it
  is not set up. A cable that is out does not do this.
- **`ask` gives nothing, and the scale works:** it wants another question, or another line
  end behind it. Look into its book. Or the two wires are the wrong way round.
- **"something sends on the serial port all the time" is thrown by `ask`:** the device
  sends by itself, so read it with `read_line`. Or its wire picks up noise: `damaged`
  grows then.
- **`read_line` gives one line and no other, and `unfinished` grows:** the device sends
  something behind each line's end, an ETX or a prompt. Use `ask`, or `take()`.
- **A label has gaps:** the printer has no room for so much at once, and there is no flow
  control. Send less, or wait between labels.

## Testing your program

`serial::testing::sim_receiver` is the UART and the wire in the first program. It sends
what you say at the speed of the wire, damages a character, holds the line in a BREAK, and
loses what comes when it is full. Time is simulated, so an hour of weighing takes no time.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Reading is one line, and a fault that shows on the wire costs that line, or two when it
lies between them. Asking is one line too, and so is printing.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Flow control: a printer that says" breaks 4: a printer with little memory loses text.
  Wanted: a write that waits while the device says so, by XON and XOFF.
- Nothing here has met a real UART. Wanted: the scale of the first program on a real
  cable.
