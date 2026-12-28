# raspberry-pi: a device made of a Raspberry Pi 3, without Linux

A parcel counter by the door: a Pi in a closed box, a barcode scanner, a screen. It is on
a few seconds after the power is, and does one thing for years. Your program is all that
runs on it.

You write what the device does. The screen, the scanner, a scale at the serial port, the
card and the network are objects that start with one call, and when one cannot start, you
are told why. No address, no interrupt number and no other number of the chip is in your
program.

It has run on QEMU's Raspberry Pi 3B and on a Pi made of models, on which it also runs at
your PC. **No real Pi has run it yet.**

If you do not have to be alone on the Pi, Linux has all of this, and has met the devices
of millions of people. Without it, [Circle](https://github.com/rsta2/circle) runs on real
Pis, and has much more of the board.

Where it works today:

| your board | |
| --- | --- |
| our models of the Pi | yes: that is where it was written and tested |
| QEMU's Raspberry Pi 3B | yes: tests boot the parcel counter, the scale, the desk and the library there |
| a real Raspberry Pi 3 A+, B or B+, a Zero 2 W, a Compute Module 3, or a 2B v1.2 | not tried; nothing of it has met a real Pi |
| its network, by the chip of a 3B or a 2B v1.2 | on our model of the chip only. QEMU has no such chip, so its test says nothing about it |
| its network, by a USB adapter with CDC-ECM | on QEMU's adapter and on our model of one; no real one was tried |
| its network, by the chip of a 3B+ | no: it is another one, a LAN7800 |
| a Raspberry Pi 1, Zero, Zero W or a first 2B | no: a program for their processors is another one. `start()` says which board it found |
| a Raspberry Pi 4 or 5 | no: their devices are others |

## A first program

The parcel counter, all of it, in two files. The first is what the Pi starts. This
repository's own start-up is one line of it, `raspberry_pi_start_up`:

<!-- example: examples/parcel_counter_pi.cpp -->
```cpp
// The parcel counter as the image that a Raspberry Pi's firmware starts, on this project's own
// start-up. platforms/aarch64-kernel makes it and boots it on QEMU's raspi3b; no real Pi has.
#include "parcel_counter.hpp"
#include <vtr/core/failure.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/platform/raspberry_pi.hpp>

int vtr::platform::app_main() noexcept try {
  static pi::computer<raspberry_pi_start_up> computer;
  parcel_counter(computer); // until the power is off
  return 0;
} catch (const vtr::failure& failed) { // no part of it runs yet, and there may be no screen
  print("The parcel counter does not start: %s\n", failed.what());
  return 1;
}
```

The second is the device, `parcel_counter.hpp`. A barcode scanner is a USB keyboard that
types a number and presses Enter, so any keyboard will do to try it:

<!-- example: examples/parcel_counter.hpp#parcels -->
```cpp
namespace pi = vtr::raspberry_pi;
namespace text = vtr::text_grid;

// The parcels so far, and the codes of the last thousand of them.
struct parcel_list {
  using code = std::array<char, 48>; // the longest on a parcel, and zeros behind a shorter one
  std::array<code, 1000> last{};
  std::size_t count = 0;
};

// Shows each parcel that is scanned with its number. One that is on the list already is not
// counted again, so whoever is asked to scan again never has to remember what was counted.
vtr::task<void> count_parcels(auto& scanner, text::grid& page, parcel_list& list,
                              vtr::io::cancel_token stop) {
  for (;;) {
    parcel_list::code room{};
    const auto code = co_await scanner.read_line(room, stop);
    if (!code)
      break;
    if (!code->good()) {
      page.write("Please scan the last parcels again: ", {text::color::bright_red});
      page.write(describe(code->why()), {text::color::bright_red});
    } else if (std::ranges::contains(list.last, room)) {
      page.write(code->text(), {text::color::bright_white});
      page.write(" is on the list already", {});
    } else {
      list.last[list.count++ % list.last.size()] = room;
      page.write(vtr::charconv::digits(list.count), {text::color::bright_green});
      page.write("  ", {});
      page.write(code->text(), {text::color::bright_white});
    }
    page.end_line();
    page.paint();
  }
}

// The heat of the processor in the top line, on red while the power supply is too weak.
vtr::task<void> watch_box(auto& computer, text::grid& page, vtr::io::cancel_token stop) {
  do {
    const auto heat = co_await computer.temperature();
    const auto supply = co_await computer.power_supply();
    page.status(heat.known() ? std::string_view(heat.text()) : "The heat is not known.",
                {text::color::bright_white, supply.weak() ? text::color::red : text::color::blue});
    page.paint();
  } while (co_await computer.time().sleep_for(vtr::time::seconds(5), stop));
}

vtr::task<void> work(auto& computer, auto& scanner, text::grid& page, parcel_list& list,
                     vtr::io::cancel_token stop) {
  try {
    co_await vtr::exec::when_all(
        stop, [&](auto until) { return count_parcels(scanner, page, list, until); },
        [&](auto until) { return watch_box(computer, page, until); });
  } catch (const vtr::failure& failed) {
    page.status(failed.what(), {text::color::bright_white, text::color::red});
    page.paint();
  }
  // After a failure it stays on the screen, for the person at the box: at the program's end the Pi
  // switches off.
  co_await computer.time().sleep_until(vtr::time::instant::max(), stop);
  co_await scanner.close();
}

// Runs until `stop`, which a device does without. Throws vtr::failure when it cannot start.
void parcel_counter(auto& computer, vtr::io::cancel_token stop = {}) {
  static pi::text_screen<640, 360> screen(computer); // at the HDMI socket
  static pi::usb_port usb(computer);
  static vtr::usb::any_scanner scanner(usb, computer.time()); // in any USB socket
  static parcel_list list;

  screen.start();
  usb.start();
  scanner.start();
  computer.run(work(computer, scanner, screen.page(), list, stop));
}
```

On the simulated Pi the scanner reads some parcels, the Pi's firmware is silent for a
while, and then the scanner's cable loses a digit. The screen shows:

<!-- output: examples/parcel_counter.out -->
```text
two parcels:
  | 47 °C
  | 1  4006381333931
  | 2  5901234123457
the firmware is silent:
  | The heat is not known.
  | 1  4006381333931
  | 2  5901234123457
  | 3  9771234567003
it answers again:
  | 47 °C
  | 1  4006381333931
  | 2  5901234123457
  | 3  9771234567003
a digit was lost, and the last two parcels scanned again:
  | 47 °C
  | 1  4006381333931
  | 2  5901234123457
  | 3  9771234567003
  | Please scan the last parcels again: a part of one was lost
  | 9771234567003 is on the list already
  | 4  8712345678906
```

**What you see as the person at the box:**

- **A number is whole, or it is not shown.** When a digit is lost, the screen asks you to
  scan again.
- **It counts a parcel once, however often you scan it,** as long as it is among the last
  thousand. The same code on a second parcel is not counted either.
- **You may be asked to scan again although the scan was good.** The program cannot always
  tell. Scan it: what is on the list already is not counted twice.
- **Your scanner has to send Enter after each number.** Most do when they are new. If not,
  the sheet that came with it has a code to scan for that.
- **"The heat is not known." is no stop.** The Pi's firmware did not answer. Scanning goes
  on, and the program asks again every five seconds.

**What may be new to you in the code:**

- `co_await` is where a task waits, and meanwhile the others run. There is one thread:
  between two `co_await`s nobody interrupts you, so `page` needs no lock.
- `when_all(stop, ...)` runs the two tasks side by side and ends when both have. If one
  fails, the other is asked to stop. `until` is how each hears of that.
- `stop` is for the tests. A device runs until its power is off, and calls
  `parcel_counter(computer)`.
- `while (co_await ...sleep_for(seconds(5), stop))` is "every five seconds, until stopped".
- `page.write` puts text on the page, `page.status` puts it in the top line, and nothing
  is on the screen before `page.paint()`. The page is there after `screen.start()`.
- **The parts are `static`** because the chip writes into them by itself: the USB
  controller puts what it reads into `usb`. Memory of a function that has returned belongs
  to somebody else by then. Give the objects a place that lasts.
- **A question to the firmware gives an answer that is known or not.** It is no exception:
  a device that runs for months meets a silent firmware, and goes on.

**What it costs:** `read_line` has two coroutine frames for each call, which the compiler
often puts into the caller's. `computer.temperature()` has none. `scanner.start()` takes
the frames that serve the sockets, and each device that is plugged in takes its own and a
buffer of 2 KB. After that, scanning allocates nothing that lasts.

Link `vtr::raspberry-pi`, `vtr::executor` and `vtr::pools`, and for the models
`vtr::simulation`.

### Boot it

1. In `platforms/aarch64-kernel/CMakeLists.txt` stands `vtr_kernel_image(NAME
   parcel_counter_pi SOURCES parcel_counter_pi.cpp DEPS aarch64-kernel raspberry-pi)`,
   with the path of the file. For a program of yours, add such a line with your file.
2. `tools/check.py build -p qemu-aarch64-kernel parcel_counter_pi,raspi3b_dtb` makes
   `parcel_counter_pi.img`, which a Pi starts, and `raspi3b.dtb`, which tells it what is on
   the board. Both are in `build/qemu-aarch64-kernel/vtr/aarch64-kernel`.
3. There, `qemu-system-aarch64 -M raspi3b -kernel parcel_counter_pi.img -dtb raspi3b.dtb
   -device usb-hub,port=1 -device usb-kbd,port=1.3 -display none -serial null -monitor
   stdio` runs it. `sendkey 4` and `sendkey ret` type on its keyboard, and `screendump
   pi.ppm` takes a picture of its screen. With a QEMU that opens windows, leave out
   `-display none`.

`tools/check.py test -p qemu-aarch64-kernel kernel_parcel_counter_qemu` does all three,
types three numbers and reads the screen.

For a real Pi the image is `kernel8.img` on the card. Nobody has done it: [the check sheet
for the first time](../../plan/phase-13k-hardware-ready.md) has the other files.

### With a start-up of your own

`pi::computer<yours>` takes a type of yours in the place of `raspberry_pi_start_up`. It
has the processor running, the caches on, and memory for coroutines and exceptions. It
gives a `clock`, an `idle` source that puts the processor to sleep, the type `memory`, and
four functions:

| | what it has to do |
| --- | --- |
| `map_registers(at, size)` | make these physical addresses readable and writable as device memory, under the same numbers |
| `map_screen(at, size)` | the same for the picture, whose writes may be combined; any address will do |
| `bind(source, bank, number, line)` | from now on your interrupt handler answers this interrupt of the chip with `source.raise(line)`, and shuts it |
| `open(line)` | open a line that the handler has shut: these devices hold their interrupt until they were served |

`pi::start_up` in [`computer.hpp`](include/vtr/raspberry_pi/computer.hpp) says each in
full, and [ours](../../platforms/aarch64-kernel/include/vtr/platform/raspberry_pi.hpp) is
short enough to copy.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Start again when it hangs

Nobody comes by to pull the plug. The chip has a watchdog, which starts the Pi again when
the program has not called it for a while:

<!-- example: examples/raspberry_pi_guard.cpp#guard -->
```cpp
// The Pi starts again when the program has not come by here for ten seconds.
vtr::task<void> guard(auto& computer, vtr::io::cancel_token stop) {
  pi::watchdog dog(computer);
  do
    dog.start(seconds(10)); // each call begins again
  while (co_await computer.time().sleep_for(seconds(2), stop));
  dog.stop();
}
```

It is a task beside the others. A program that works for a minute, and then stays in one
place for half of one:

<!-- output: examples/raspberry_pi_guard.out -->
```text
after a minute the Pi has started again 0 times
after 30 seconds in one place: 1
```

- **It takes less than 16 seconds,** and `start` throws for more.
- **It says that the loop goes round, not that your work gets done.** If one task matters,
  call `dog.start` there.
- **A crash is something else.** After one, this repository's start-up switches the Pi
  off, and the watchdog with it. The box stays dark.
- **Leave it out on QEMU,** whose Pi starts again at once when the watchdog is started.

## A keyboard and a card, with a loop of your own

`pi::computer` has the loop and the interrupts of the program. If yours has them already,
`pi::board` takes its place, and you bind each interrupt and list each part. This program
says which card is in the slot, and shows each line that is typed on any keyboard, until
somebody types "bye". Here a Pi, a keyboard and a card are made of models:

<!-- example: examples/raspberry_pi_first.cpp -->
```cpp
// A Raspberry Pi 3B at a desk, with a keyboard and a card. Here the Pi, the keyboard and the card
// are models.
#include "desk.hpp"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/raspberry_pi/testing/sim_pi.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

namespace {

namespace pi = vtr::raspberry_pi;
namespace model = pi::testing;
constexpr std::uint8_t key_b = 0x05, key_e = 0x08, key_i = 0x0c, key_h = 0x0b, key_y = 0x1c,
                       key_enter = 0x28;

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

} // namespace

int main() {
  // The bench: a Pi 3B whose sockets are on a hub, with a keyboard in the second one.
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  model::sim_pi chip(world);
  vtr::usb::testing::hub_model hub(5);
  hub.speed = vtr::usb::speed::high;
  vtr::usb::testing::keyboard_model keyboard(vtr::usb::speed::low);
  hub.plug(2, &keyboard);
  chip.usb.attach(&hub);
  for (const auto key : {key_h, key_i, key_enter, key_b, key_y, key_e, key_enter})
    keyboard.type(key); // it keeps them until it is asked
  vtr::exec::basic_interrupt_source<model::interrupt_gate> interrupts(time);
  chip.bind(pi::usb_interrupt, interrupts, 0);
  chip.bind(pi::card_interrupt, interrupts, 1);

  // The program.
  decltype(chip)::board_type board(pi::pi3, time, chip.board());
  pi::card_slot slot(board);
  pi::usb_port usb(board);
  vtr::paged_buffer_pool<> buffers{2048};
  try {
    slot.start();
    usb.start();
  } catch (const vtr::failure& e) {
    std::printf("the Pi: %s\n", e.what());
    return 1;
  }
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  vtr::exec::on_line slot_line(interrupts, 1, slot);
  vtr::exec::run(time, sit_at_desk(slot, usb, time, buffers, print), world, chip, interrupts,
                 usb_line, slot_line);
}
```

<!-- output: examples/raspberry_pi_first.out -->
```text
the card: SDSIM, 2 MB
typed: hi
typed: bye
```

What it does at the desk works with any slot and any USB, so it is in a file of its own:

<!-- example: examples/desk.hpp#desk -->
```cpp
using print_function = void (*)(const char*, ...);

// It writes nothing on the card.
template <class Slot>
vtr::task<void> tell_card(Slot& slot, vtr::exec::executor& time, print_function print) {
  vtr::sd::card card(slot, time);
  const auto met = co_await card.init({});
  if (!met) {
    const char* why = to_string(met.error()).data(); // it ends in a zero
    print("the card: %s\n", met.error() == vtr::io::error::not_connected ? "nobody answers" : why);
    co_return;
  }
  const auto name = vtr::sd::parse_cid(card.info().cid);
  print("the card: %s, %u MB\n", name.product,
        static_cast<unsigned>(card.info().blocks * vtr::sd::block_bytes / 1'000'000));
}

// Shows what is typed on any keyboard, in any socket, until somebody types "bye".
template <class Usb>
vtr::task<void> show_lines(Usb& usb, vtr::exec::executor& time, auto& buffers,
                           print_function print) {
  vtr::usb::keyboards keys(usb, time, buffers);
  vtr::usb::sockets sockets(usb, time, buffers, keys);
  vtr::io::cancel_source end;
  vtr::exec::task_scope beside(time);
  beside.spawn(sockets.run(end.token()));

  std::array<char, 64> line{};
  std::size_t length = 0;
  while (const auto key = co_await keys.pressed()) {
    if (key->ascii == '\n') {
      print("typed: %s\n", line.data());
      if (std::string_view(line.data()) == "bye")
        break;
      line = {};
      length = 0;
    } else if (key->ascii != 0 && length + 1 < line.size()) {
      line[length++] = key->ascii;
    }
  }

  end.request_cancel();
  co_await beside.join();
  co_await keys.close();
}

template <class Slot, class Usb>
vtr::task<void> sit_at_desk(Slot& slot, Usb& usb, vtr::exec::executor& time, auto& buffers,
                            print_function print) {
  co_await tell_card(slot, time, print);
  co_await show_lines(usb, time, buffers, print);
}
```

- `pi::board` is what the parts have in common, and there is one in a program. `pi::pi3`
  says for which boards it was made. The first `start()` asks the firmware whether this is
  one of them.
- `vtr::usb::sockets` looks who is plugged in, and `vtr::usb::keyboards` takes the
  keyboards. A keyboard may come later, go, and come back.
- `vtr::exec::on_line` joins a part and its interrupt. The processor sleeps until one of
  them has something to say.
- Nothing here waits for a card or a keyboard. A slot without a card starts, and
  `card.init` then says that nobody answers.

Link `vtr::raspberry-pi`, `vtr::executor` and `vtr::pools`, and for the models
`vtr::simulation`.

## Put it on the Pi

The same program, with the real ones in the places of the models:

<!-- example: examples/raspberry_pi_desk.cpp#pi -->
```cpp
namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

// The start-up has bound pi::usb_interrupt to line 0 of `interrupts`, and pi::card_interrupt to
// line 1.
bool pi_at_desk(vtr::exec::executor& time, hw::idle_source& idle, interrupt_source& interrupts) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::card_slot slot(board); // its pins, its clock, and the wait that this chip needs
  static pi::usb_port usb(board);
  static vtr::paged_buffer_pool<> buffers{2048};
  try {
    slot.start();
    usb.start(); // the firmware switches it on
  } catch (const vtr::failure& e) {
    hw::print("the Pi: %s\n", e.what());
    return false;
  }
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  vtr::exec::on_line slot_line(interrupts, 1, slot);
  vtr::exec::run(time, sit_at_desk(slot, usb, time, buffers, &hw::print), idle, interrupts,
                 usb_line, slot_line);
  return true;
}
```

A test boots it on QEMU's Pi, with a small card, and types:

<!-- expected: ../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_desk_qemu -->
```text
the card: QEMU!, 4 MB
typed: bye
```

What comes before is your start-up's:

- the memory from `0x3f00'0000` on, 16 MB, mapped as device memory, and the caches on;
- a handler that shuts an interrupt's line at the interrupt controller when it takes it,
  and raises the line's number at `interrupts`. `board_lines::open` opens it again. These
  devices hold their interrupt until they were served, and with an open line the processor
  would do nothing else;
- `pi::usb_interrupt` and `pi::card_interrupt`, bound to the numbers 0 and 1. Each has a
  `bank` and a `number`, as in the Pi's device tree;
- memory for coroutines and exceptions, and a console for `hw::print`.

This repository's [`aarch64-kernel`](../../platforms/aarch64-kernel/README.md) is such a
start-up, and [calls it](../../platforms/aarch64-kernel/demo/guides_desk_demo.cpp).

`static` is not for looks. The USB controller and the firmware write into `usb` and
`board` by themselves, and a variable that ends too early is memory that somebody else has
by then.

## Get on the network

The network socket of a Pi 3B is a USB device, on the same hub as the four sockets. So
`pi::network_socket` is given to `usb::sockets`, beside the keyboards. From then on it is
a network card like any other, and a network stack can use it.

Here a Pi stands at a desk in a library. Somebody types the number of a book, and the Pi
asks the library's server where it stands. The Pi and its parts first:

<!-- example: examples/raspberry_pi_library_pi.cpp#library -->
```cpp
namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

// QEMU's Pi has a USB network adapter in the place of the chip. A real Pi 3B: pi::own_chip.
using network_chip = pi::ecm_adapter;

// The start-up has bound pi::usb_interrupt to line 0 of `interrupts`. The two secrets come from the
// board's source of random numbers.
bool pi_in_library(vtr::time::clock_ref clock, vtr::exec::executor& time, hw::idle_source& idle,
                   interrupt_source& interrupts, vtr::random::key stack_secret,
                   vtr::random::key address_secret, vtr::io::ipv4_endpoint server) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::usb_port usb(board);
  static vtr::paged_buffer_pool<> buffers{2048};
  static vtr::paged_buffer_pool<> streams{net::default_tcp_buffer};
  static pi::network_socket network(usb, board, time, buffers, network_chip{});
  static vtr::usb::keyboards keys(usb, time, buffers);
  static vtr::usb::sockets sockets(usb, time, buffers, network, keys);
  static net::protocol_stack<> machine({.secret = stack_secret}, {.connections = 4}, clock, buffers,
                                       {streams, streams});
  try {
    usb.start();
    network.start(); // the Pi's own chip has its address from the firmware
  } catch (const vtr::failure& e) {
    hw::print("the Pi: %s\n", e.what());
    return false;
  }
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  vtr::exec::run(
      time,
      run_desk(sockets, network, keys, machine, time, buffers, address_secret, server, &hw::print),
      idle, interrupts, usb_line, machine);
  usb.shutdown(); // or it goes on writing into the buffers
  return true;
}
```

And the desk, which is the same with any keyboards and any network card:

<!-- example: examples/library_desk.hpp#desk -->
```cpp
// Takes the numbers of books, until somebody presses Enter alone.
vtr::task<void> serve_readers(auto& keys, net::stack& machine, net::leased_address& address,
                              vtr::exec::executor& time, auto& buffers,
                              vtr::io::ipv4_endpoint server, print_function print,
                              vtr::io::cancel_token stop) {
  const auto mine = co_await address.wait_for_address(stop);
  if (!mine)
    co_return;
  print("the desk is open, at %s\n", vtr::io::text(*mine).c_str());
  constexpr std::string_view shelf = "/books/";
  std::array<char, 32> page{};
  shelf.copy(page.data(), shelf.size());
  std::size_t end = shelf.size();
  while (const auto key = co_await keys.pressed(stop)) {
    if (key->ascii >= '0' && key->ascii <= '9' && end + 1 < page.size()) {
      page[end++] = key->ascii;
      page[end] = 0;
    } else if (key->ascii == '\n') {
      if (end == shelf.size())
        co_return;
      co_await ask(machine, time, buffers, server, page.data(), print);
      end = shelf.size();
    }
  }
}

// A cable that is put back may lead to another network: the address is asked for again.
vtr::task<void> watch_cable(auto& network, net::leased_address& address, vtr::exec::executor& time,
                            vtr::io::cancel_token stop) {
  while (const auto in = co_await vtr::io::link_change(network, time, stop))
    if (*in)
      address.cable_in();
}

vtr::task<void> open_desk(auto& keys, auto& network, net::stack& machine, vtr::exec::executor& time,
                          auto& buffers, vtr::random::key secret, vtr::io::ipv4_endpoint server,
                          print_function print, vtr::io::cancel_token stop) {
  const bool runs = co_await network.started(stop);
  if (!runs)
    co_return;
  machine.set_mac(network.mac());
  net::attach_device(machine, network); // what the stack sends goes there

  net::leased_address address(machine, time, {.seed = secret, .hostname = "library-desk"});
  vtr::io::linked_cancel_source closed(stop); // or when one of these ends
  const auto until = closed.token();
  co_await vtr::exec::when_any(
      closed.source(), net::receive_loop(machine, network, buffers, until), address.run(until),
      watch_cable(network, address, time, until),
      serve_readers(keys, machine, address, time, buffers, server, print, until));
}

// The Pi's USB, with its network socket and every keyboard on it, and the desk beside them.
vtr::task<void> run_desk(auto& sockets, auto& network, auto& keys, net::stack& machine,
                         vtr::exec::executor& time, auto& buffers, vtr::random::key secret,
                         vtr::io::ipv4_endpoint server, print_function print) {
  vtr::io::cancel_source closed; // the first task that ends stops the others
  const auto until = closed.token();
  co_await vtr::exec::when_any(
      closed, sockets.run(until),
      open_desk(keys, network, machine, time, buffers, secret, server, print, until));
  co_await keys.close(); // every keyboard has a task of its own
}
```

`ask` is one web request with [`http`](../../libraries/net/http/README.md)'s client; it is
at the start of [the same file](examples/library_desk.hpp).

A test boots this on QEMU's Pi. QEMU's DHCP server gives it an address, and the test types
12, 13 and an empty line:

<!-- expected: ../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_library_qemu -->
```text
the desk is open, at 10.0.2.15
The Odyssey: in the hall, shelf 3
the server knows nothing of /books/13
```

The same desk runs [on models](examples/raspberry_pi_library.cpp) of the Pi and of the
library's network. There the chip is a real Pi's, and the cable is out for three seconds:

<!-- output: examples/raspberry_pi_library.out -->
```text
the desk is open, at 10.0.0.50
The Odyssey: in the hall, shelf 3
the server knows nothing of /books/13
Fahrenheit 451: lent until Monday
```

- **`network_chip` says what is behind the socket.** `pi::own_chip` is the one on a 3B's
  board, and you get it when you name none. `pi::ecm_adapter` is a USB network adapter
  that speaks CDC-ECM, in any socket: QEMU has no other, and it is also how a board
  without a network socket gets one.
- **`network.start()` asks the firmware for the Pi's address.** The chip does not know it.
  An adapter has one of its own.
- **`sockets.run` runs the network socket too.** It starts the chip, and starts it again
  when that fails or was pulled out. A start that fails is tried again after a second.
  After three in a row the chip's place on the hub is reset. The keyboards do not notice.
- **`network.started()` waits until the chip runs.** Before that an adapter has no address
  that the stack could use.
- **While there is no chip, sending and receiving throw.** `net::receive_loop` waits then,
  and tries again. Your own loop has to do the same.
- **`network.running()` says whether the chip runs,** `last_failure()` why it does not,
  and `link_up()` whether the cable is in.
- **To send or receive allocates nothing.** While all is quiet the socket holds about a
  kilobyte of the heap for its tasks, and one of `buffers`. While the chip starts it needs
  up to 4.4 KB more, and one more buffer.
- **Before your program ends,** it stops `sockets.run`, closes the keyboards, and shuts
  the USB port down, as here.

Link `vtr::netstack`, `vtr::net-config` and `vtr::http` too.

## A scale at the serial port

A scale has a serial plug and sends its weight as a line of text. `pi::serial_port` gives
the program whole lines, and the display shows them:

<!-- example: examples/scale_display.hpp#scale -->
```cpp
namespace pi = vtr::raspberry_pi;
namespace text = vtr::text_grid;
using vtr::time::seconds;

// This scale sends its weight each second. When none was shown for so long, nobody knows it.
constexpr vtr::time::duration longest_silence = seconds(4);

struct scale_state {
  vtr::time::instant shown;                   // when a weight was last shown
  std::array<std::array<char, 80>, 2> room{}; // for the last line, and the one before it
  std::string_view refused{};                 // the last line, when it was not shown
};

// Whether it is a number with its unit, "12.50 kg" or "-0.05 kg". The scale has other lines too.
bool is_weight(std::string_view line) {
  constexpr std::string_view unit = " kg";
  if (line.starts_with('-') || line.starts_with('+'))
    line.remove_prefix(1);
  return line.ends_with(unit) && line.size() > unit.size() &&
         line.find_first_not_of("0123456789.") == line.size() - unit.size();
}

// "No weight for 5 s. The scale says: ERR"
auto no_weight(std::int64_t seconds, std::string_view refused) {
  return vtr::charconv::text<160>([&](std::span<char, 160> out) {
    char* end = out.data();
    const auto add = [&end](std::string_view part) { end = std::ranges::copy(part, end).out; };
    add("No weight for ");
    add(vtr::charconv::digits(seconds).view());
    add(refused.empty() ? " s" : " s. The scale says: ");
    add(refused);
    return static_cast<std::size_t>(end - out.data());
  });
}

// Shows a weight in the top line when the scale has sent it twice in a row. "2.50 kg" may be the
// rest of "12.50 kg", when somebody has just put the plug in. The next line is whole again.
vtr::task<void> show_weights(auto& computer, auto& scale, text::grid& page, scale_state& state,
                             vtr::io::cancel_token stop) {
  std::string_view before;
  for (unsigned n = 0;; n ^= 1) {
    const auto line = co_await scale.read_line(state.room[n], stop);
    if (!line)
      break;
    const bool twice = *line == before;
    before = state.refused = *line;
    if (!twice || !is_weight(*line))
      continue;
    state.refused = {};
    state.shown = computer.time().now();
    page.status(*line, {text::color::bright_white, text::color::blue});
    page.paint();
  }
}

// Takes a weight off the screen that is not true any more, and tells of a cable that is bad.
vtr::task<void> watch_scale(auto& computer, auto& scale, text::grid& page, const scale_state& state,
                            vtr::io::cancel_token stop) {
  std::uint64_t known = 0;
  while (co_await computer.time().sleep_for(seconds(1), stop)) {
    const auto silent = computer.time().now() - state.shown;
    if (silent >= longest_silence)
      page.status(no_weight(silent.ns / seconds(1).ns, state.refused),
                  {text::color::bright_white, text::color::red});
    const auto& lines = scale.stats(); // the start of the program cuts one, and that is no fault
    if (const auto bad = lines.dropped() - lines.cut; bad != known) {
      known = bad;
      page.write("Is the cable loose? Bad lines so far: ", {text::color::bright_red});
      page.write(vtr::charconv::digits(bad), {text::color::bright_red});
      page.end_line();
    }
    page.paint();
  }
}

vtr::task<void> weigh(auto& computer, auto& scale, text::grid& page, vtr::io::cancel_token stop) {
  scale_state state{.shown = computer.time().now()};
  co_await vtr::exec::when_all(
      stop, [&](auto until) { return show_weights(computer, scale, page, state, until); },
      [&](auto until) { return watch_scale(computer, scale, page, state, until); });
}

// Runs until `stop`, which a device does without. Throws vtr::failure when it cannot start.
void scale_display(auto& computer, vtr::io::cancel_token stop = {}) {
  static pi::text_screen<640, 360> screen(computer); // at the HDMI socket
  static pi::serial_port scale(computer, 9600);      // at pin 10 of the header

  screen.start();
  scale.start();
  computer.run(weigh(computer, scale, screen.page(), stop));
}
```

On a simulated Pi, with a spark on the cable, a scale that has no weight to tell, and a
cable that is out for a moment and then for an hour, the screen shows this. The top line
is in brackets:

<!-- output: examples/scale_display.out -->
```text
the Pi is on
  [ 12.50 kg ]
after a spark on the cable
  [ 13.25 kg ]
  | Is the cable loose? Bad lines so far: 1
the cable was out for a moment
  [ 13.25 kg ]
  | Is the cable loose? Bad lines so far: 1
somebody leans on the scale
  [ No weight for 4 s. The scale says: ERR ]
  | Is the cable loose? Bad lines so far: 1
it is empty again
  [ -0.05 kg ]
  | Is the cable loose? Bad lines so far: 1
the cable is pulled
  [ No weight for 5 s ]
  | Is the cable loose? Bad lines so far: 1
  | Is the cable loose? Bad lines so far: 2
an hour later it is back
  [ 14.75 kg ]
  | Is the cable loose? Bad lines so far: 1
  | Is the cable loose? Bad lines so far: 2
```

- **Pin 10 of the header receives, pin 8 sends, pin 6 is ground.** They carry 3.3 V, and a
  scale's plug (RS-232) has 12: put a level converter between them, or the Pi is damaged.
- **The rest of a weight looks like a weight:** "2.50 kg" of "12.50 kg". The port drops a
  line that began before the program ran, and one with a damaged or lost character. When
  the cable is plugged in, nothing on the wire tells it, and it gives the rest. So the
  display waits until a weight came twice in a row.
- **That needs a scale that sends all the time.** One that sends when somebody presses its
  button sends each weight once: let it send a check sum, or a fixed number of characters,
  and look at that instead.
  [`serial-port`](../../libraries/platform/serial-port/USAGE.md#can-i-trust-a-line) says
  what else can go wrong.
- **When there is no weight, the top line says what the scale sends instead,** so whoever
  stands there sees whether it is an error, another form or nothing at all.
- **Messages of the start-up go.** On a Pi 3 this repository's start-up prints at the same
  two pins. From `scale.start()` on they are the scale's.
- **Bluetooth goes too.** The Pi 3 has its radio on this UART otherwise.

A test boots it on QEMU's Pi, is the scale, and reads the screen. QEMU knows neither the
pins nor the baud rate, so nothing but our reading of the manuals says that those are
right.

### A scale that is asked

A packing table: each parcel is scanned, the scale is asked what it weighs, and the screen
has both in a line. The scale here says nothing until it gets an `S`:

<!-- example: examples/parcel_scale.hpp#ask -->
```cpp
namespace pi = vtr::raspberry_pi;
namespace text = vtr::text_grid;
using vtr::time::seconds;

// This scale is asked with an S. It answers "S S      12.50 kg" when the parcel lies still, and
// "S I" when it does not. Look into the book of yours: many speak this way, and not all.
std::string_view weight_in(std::string_view answer) {
  if (!answer.starts_with("S S "))
    return {};
  answer.remove_prefix(4);
  return answer.substr(std::min(answer.find_first_not_of(' '), answer.size()));
}

// A parcel is scanned, the scale is asked, and the screen has both in a line.
vtr::task<void> weigh_parcels(auto& scanner, auto& scale, text::grid& page,
                              vtr::io::cancel_token stop) {
  std::array<char, 48> code_room;
  std::array<char, 48> answer_room;
  while (const auto code = co_await scanner.read_line(code_room, stop)) {
    if (!code->good()) {
      page.write("Please scan the last parcel again.", {text::color::bright_red});
    } else {
      const auto answer = co_await scale.ask("S\r\n", answer_room, seconds(2));
      const std::string_view weight = answer ? weight_in(*answer) : std::string_view{};
      page.write(code->text(), {text::color::bright_white});
      page.write("  ", {});
      if (!weight.empty())
        page.write(weight, {text::color::bright_green});
      else
        page.write(answer ? "No weight yet. Scan it once more." : "The scale does not answer.",
                   {text::color::bright_red});
    }
    page.end_line();
    page.paint();
  }
}

vtr::task<void> pack(auto& computer, auto& scanner, auto& scale, text::grid& page,
                     vtr::io::cancel_token stop) {
  try {
    co_await weigh_parcels(scanner, scale, page, stop);
  } catch (const vtr::failure& failed) { // "the serial port sends nothing", say
    page.status(failed.what(), {text::color::bright_white, text::color::red});
    page.paint();
  }
  co_await computer.time().sleep_until(vtr::time::instant::max(), stop); // it stays on the screen
  co_await scanner.close();
}

// Runs until `stop`, which a device does without. Throws vtr::failure when it cannot start.
void packing_table(auto& computer, vtr::io::cancel_token stop = {}) {
  static pi::text_screen<640, 360> screen(computer); // at the HDMI socket
  static pi::usb_port usb(computer);
  static vtr::usb::any_scanner scanner(usb, computer.time()); // in any USB socket
  static pi::serial_port scale(computer, 9600);               // at pins 8 and 10 of the header

  screen.start();
  usb.start();
  scanner.start();
  scale.start();
  computer.run(pack(computer, scanner, scale, screen.page(), stop));
}
```

On the simulated Pi, with a scale that swings at the second parcel and whose cable is out
at the third:

<!-- output: examples/parcel_scale.out -->
```text
4006381333931  12.50 kg
5901234123457  No weight yet. Scan it once more.
5901234123457  0.35 kg
9771234567003  The scale does not answer.
9771234567003  7.20 kg
```

- **`scale.ask()` gives you the line that answers, or nothing** when none came in two
  seconds. A person can then do something about it, so the screen says which of the two it
  was: no answer, or no weight yet.
- **The scanner and the screen go on meanwhile.** Whoever scans the next parcel before
  the weight is there loses nothing: it waits for its turn.
- **`co_await printer.write("Parcel 17\r\n")` prints a label.** The Pi's header has one
  such port, so it is the scale's or the printer's.
- **How the scale wants to be asked is in its book.** `S` and "S S 12.50 kg" are what many
  speak. Try yours at a PC first.

This one has run on the simulated Pi only.

## When it goes wrong

`start()` throws, and `what()` is for the person in front of the Pi. After it the part
holds nothing, and `start()` may be called again.

- **The screen stays dark.** The program did not come as far as its screen, or
  `screen.start()` threw. After a crash the Pi switches off, and nothing starts it again.
- **"Please scan the last parcels again."** On a 3B a slow scanner can lose a digit while
  the program paints. After several disturbances in a row the program cannot tell, and
  asks though the scan was good. A parcel that is scanned again counts once.
- **"No weight for ... s" with nothing behind it:** the scale is off, its cable is out, or
  the baud rate is wrong. `scale.stats()` says what the port dropped.
- **"the program was made for another board: this one is a ..."** Nothing was touched.
- **The firmware does not answer.** It is asked for a second. On a real board that means
  that the registers are not mapped, or are mapped as ordinary memory.
- **The controller of the slot or of USB does not answer,** or does not come out of its
  reset. If the firmware also refused to switch USB on, you get the firmware's reason.
- **Everything is slow:** each answer comes a tenth of a second late. Then the interrupt
  does not arrive. Look at the number that you bound, and whether `open` opens the line.
  A keyboard behind the 3B's hub does not work at all then.

A card that is pulled out, or a keyboard, is no error here. Requests to the card end with
`not_connected`, and `keys.pressed()` goes on with the other keyboards.

The program talks to the firmware too: `board.firmware().temperature()` and what else is
in [`bcm2835`'s guide](../bcm2835/USAGE.md). Make no connection of your own beside it. Two
of them can take each other's late answers.

## Testing your program

`vtr::raspberry_pi::testing::sim_pi` is the Pi of the first program. It has a firmware, a
slot with a card, and a USB port for the models of `usb`. It can also be broken:

- `chip.card_in = false` pulls the card out.
- `chip.break_line(pi::usb_interrupt)` has an interrupt that never comes.
- `chip.firmware` is what the firmware says. Give it another board's number, or no power
  for USB.
- `chip.mailbox` is the way to it, which can be silent for a while. Does your screen say
  so?
- `chip.serial_sends("12.50 kg\r\n")` is the device at the serial port, at the port's
  speed. Send half a line, or nothing for an hour.
- `chip.picture()` is what the screen shows.
- `chip.slot`, `chip.card` and `chip.usb` are the models of the three, with faults of
  their own.
- The network chip is a model of [`lan95xx`](../lan95xx/USAGE.md#testing-your-program)
  that you plug into the hub's first socket. Pull its cable, or the chip itself.
- `chip.usb.violations` and the others list what a driver did that the chip forbids.

The models come from one reading of the manuals, as the drivers do. Where that was wrong,
both are.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

A device with a scanner, a scale and a screen is a program of a screenful, and has run on
models and QEMU only. The first scan on a real Pi is what is missing most, and then the
first frame from its network chip.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `co_await vtr::exec::when_any(` breaks 1: the program runs the USB sockets, the receive
  loop and the address beside its own work, a task each. Wanted: one `run` for the
  network.
- "A second serial port: the header has one" breaks 4: a scale and a printer need two.
  Wanted: a USB serial adapter as a second `serial_port`.
- "On a 3B a slow scanner can lose a digit while the program paints" breaks 4: whoever
  scans at that moment scans again. Wanted: a USB port that no paint can keep waiting.
- "After a crash the Pi switches off" breaks 4: a device in a closed box stays dark.
  Wanted: a start-up that lets the watchdog start it again.
