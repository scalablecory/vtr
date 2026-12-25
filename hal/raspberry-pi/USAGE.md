# raspberry-pi: the keyboards and the card of a Pi 3, without Linux

You have a program that runs on a Raspberry Pi 3 by itself. It wants a keyboard, and the
card in the slot. On the way to each there is a list that no manual has in one place: ask
the firmware for power, take the pins away from another controller, find out how fast a
clock is, give addresses to devices in a form that they understand, wait between two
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
| QEMU's Raspberry Pi 3B | yes: a test boots the second program on this page there |
| a real Raspberry Pi 3 A+, B or B+, a Zero 2 W, a Compute Module 3, or a 2B v1.2 | not tried; nothing of it has met a real Pi |
| a Raspberry Pi 1, Zero, Zero W or a first 2B | no: a program for their processors is another one. `start()` says which board it found |
| a Raspberry Pi 4 or 5 | no: their devices are others |

## A first program

It says which card is in the slot, and shows each line that is typed on any keyboard,
until somebody types "bye". The first part is the program. It works with any slot and any
USB, so it is in a file of its own:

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

The second part makes a Pi, a keyboard and a card, and runs it:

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

A Pi 3B has its network chip on the same hub as its four sockets. `usb::sockets` leaves it
alone, and the driver for it, [`lan95xx`](../lan95xx/USAGE.md), wants the hub to itself.
So a program on a 3B has keyboards and sticks, or the network, and not both.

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
- `chip.usb.violations` and the others list what a driver did that the chip forbids.

The models come from one reading of the manuals, as the drivers do. Where that was wrong,
both are.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

Two parts of the board, and both on models and QEMU only. The first keyboard on a real Pi
is what is missing most.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `struct board_lines { // your start-up's: opens a line that its interrupt handler shut`
  breaks 1: each program repeats three lines about interrupts, and binds the numbers.
  Wanted: `pi::interrupts` that does both.
- `static pi::usb_port usb(board);` breaks 4: a 3B has its network on the same hub, and a
  program cannot have both. Wanted: `pi::network_socket network(usb, time, buffers);`
  beside the keyboards.
