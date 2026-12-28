# raspberry-pi: the keyboards, the card and the network of a Pi 3, without Linux

You have a program that runs on a Raspberry Pi 3 by itself. It wants a keyboard, the card
in the slot, or the network. On the way to each is a list that no manual has in one place:
ask the firmware for power, take the pins away from another controller, find out how fast
a clock is, give addresses to devices in a form that they understand, wait between two
writes because this chip forgets the second one. Here that list is one call, `start()`,
and when it cannot be done, you are told what was missing.

Then you use the keyboard and the card with [`usb`](../../libraries/platform/usb/USAGE.md)
and [`sd`](../../libraries/storage/sd/USAGE.md). At your PC the same program runs on a
Pi made of models.

If you do not have to be alone on the Pi, Linux has all of this, and has met the devices
of millions of people. Without it, [Circle](https://github.com/rsta2/circle) runs on real
Pis, and has much more of the board.

Where it works today:

| your board | |
| --- | --- |
| our models of the Pi | yes: that is where it was written and tested |
| QEMU's Raspberry Pi 3B | yes: tests boot the second and the third program on this page there |
| a real Raspberry Pi 3 A+, B or B+, a Zero 2 W, a Compute Module 3, or a 2B v1.2 | not tried; nothing of it has met a real Pi |
| its network, by the chip of a 3B or a 2B v1.2 | on our model of the chip only. QEMU has no such chip, so its test says nothing about it |
| its network, by a USB adapter with CDC-ECM | on QEMU's adapter and on our model of one; no real one was tried |
| its network, by the chip of a 3B+ | no: it is another one, a LAN7800 |
| a Raspberry Pi 1, Zero, Zero W or a first 2B | no: a program for their processors is another one. `start()` says which board it found |
| a Raspberry Pi 4 or 5 | no: their devices are others |

## A first program

It says which card is in the slot, and shows each line that is typed on any keyboard,
until somebody types "bye". Here a Pi, a keyboard and a card are made of models:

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

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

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
- **`network.run` starts the chip, and starts it again** when it fails or was pulled out.
  A start that fails is tried again after a second. After three in a row the chip's place
  on the hub is reset. The keyboards do not notice.
- **`network.started()` waits until the chip runs.** Before that an adapter has no address
  that the stack could use.
- **While there is no chip, sending and receiving throw.** `net::receive_loop` waits then,
  and tries again. Your own loop has to do the same.
- **`network.running()` says whether the chip runs,** `last_failure()` why it does not,
  and `link_up()` whether the cable is in.
- **To send or receive allocates nothing.** While all is quiet `network.run` holds about a
  kilobyte of the heap for its tasks, and one of `buffers`. While the chip starts it needs
  up to 4.4 KB more, and one more buffer.
- **Before your program ends,** it stops `run`, closes the keyboards, and shuts the USB
  port down, as here.

Link `vtr::netstack`, `vtr::net-config` and `vtr::http` too.

## A scale at the serial port

A scale has a serial plug and sends its weight as a line of text. `pi::serial_port` gives
the program whole lines, and the display shows them:

<!-- example: examples/scale_display.hpp#scale -->
```cpp
namespace pi = vtr::raspberry_pi;
namespace text = vtr::text_grid;

// Shows each weight that the scale sends.
vtr::task<void> show_weights(auto& scale, text::grid& page, vtr::io::cancel_token stop) {
  std::array<char, 32> room;
  while (const auto weight = co_await scale.read_line(room, stop)) {
    page.write(*weight, {text::color::bright_white});
    page.end_line();
    page.paint();
  }
}

// Tells of lines that came damaged, for whoever plugged the scale in.
vtr::task<void> watch_cable(auto& computer, auto& scale, text::grid& page,
                            vtr::io::cancel_token stop) {
  std::uint64_t known = 0;
  while (co_await computer.time().sleep_for(vtr::time::seconds(5), stop)) {
    if (scale.stats().dropped() == known)
      continue;
    known = scale.stats().dropped();
    page.write("Is the cable loose? Bad lines so far: ", {text::color::bright_red});
    page.write(vtr::charconv::digits(known), {text::color::bright_red});
    page.end_line();
    page.paint();
  }
}

vtr::task<void> weigh(auto& computer, auto& scale, text::grid& page, vtr::io::cancel_token stop) {
  co_await vtr::exec::when_all(
      stop, [&](auto until) { return show_weights(scale, page, until); },
      [&](auto until) { return watch_cable(computer, scale, page, until); });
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

On a simulated Pi, where the scale sends four weights and a spark hits the third, the
screen shows:

<!-- output: examples/scale_display.out -->
```text
| 12.50 kg
| 12.75 kg
| Is the cable loose? Bad lines so far: 1
| 13.25 kg
```

- **Pin 10 of the header receives, pin 8 sends, pin 6 is ground.** They carry 3.3 V, and a
  scale's plug (RS-232) has 12: put a level converter between them, or the Pi is damaged.
- **A weight is whole or it is not shown.** A line of which the first digit came before
  the program ran is dropped too.
  [`serial-port`](../../libraries/platform/serial-port/USAGE.md) says what else is
  dropped, and how it is counted.
- **Messages of the start-up go.** On a Pi 3 this repository's start-up prints at the same
  two pins. From `scale.start()` on they are the scale's.
- **Bluetooth goes too.** The Pi 3 has its radio on this UART otherwise.

A test boots it on QEMU's Pi, is the scale, and reads the screen. QEMU knows neither the
pins nor the baud rate, so nothing but our reading of the manuals says that those are
right.

## When it goes wrong

`start()` throws, and `what()` is for the person in front of the Pi. After it the part
holds nothing, and `start()` may be called again.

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
- `chip.mailbox` is the way to it, which can be silent.
- `chip.slot`, `chip.card` and `chip.usb` are the models of the three, with faults of
  their own.
- The network chip is a model of [`lan95xx`](../lan95xx/USAGE.md#testing-your-program)
  that you plug into the hub's first socket. Pull its cable, or the chip itself.
- `chip.usb.violations` and the others list what a driver did that the chip forbids.

The models come from one reading of the manuals, as the drivers do. Where that was wrong,
both are.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

Three parts of the board, and all on models and QEMU only. The first keyboard on a real Pi
is what is missing most, and then the first frame from its network chip.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `struct board_lines { // your start-up's: opens a line that its interrupt handler shut`
  breaks 1: each program repeats three lines about interrupts, and binds the numbers.
  Wanted: `pi::interrupts` that does both.
- `co_await vtr::exec::when_any(` breaks 1: the program runs the USB sockets, the network
  socket, the receive loop and the address beside its own work, a task each. Wanted: one
  `run` for the board and one for the network.
