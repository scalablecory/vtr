# e1000: two Intel network cards, without an operating system

A network cable carries frames: up to 1518 bytes, with the number of the card that they
are for in front. Under an operating system you never see them. Start a program on a PC
without one, and the card waits on the PCI bus for somebody to give it memory for the
frames that come and to hand it those that go. This driver does that for two chips that
Intel built into cards and servers for many years, the 82574L and the 82576. Then you
send and receive frames, or put a [network stack](../../libraries/net/netstack/README.md)
on top and have addresses and sockets.

Your program then holds the very memory that the card wrote: no system in between, no
copy, and nothing allocated for a frame. And you can run it at your PC first, on a model
of the card whose cable you pull out.

That is for a machine that is all yours and has one of these cards. Under Linux or Windows
a socket is the better way: the system has drivers for these two and for hundreds of
others, and on Linux a raw socket shows a program the bare frames too. For a virtual
machine that you set up yourself, [`virtio`](../virtio/USAGE.md) is made.

Where it works today:

| your card | |
| --- | --- |
| QEMU's `e1000e` and `igb` | yes: tests boot a PC with each |
| QEMU's `e1000`, and what VirtualBox gives you at first | no: an older chip |
| VMware's `e1000e` | not tried; it says that it is an 82574L |
| a real card with an 82574L or an 82576 | not tried |
| the network socket on your PC's mainboard | most likely no: there are many other chips |
| a Raspberry Pi | no: Pis have other chips |

On Linux, `lspci -nn` shows which one you have: `[8086:10d3]` is the 82574L and
`[8086:10c9]` the usual 82576. **The driver has not met a real card yet.** Linux does a
dozen things for these chips that this driver does not, first of all it waits longer after
a reset. The [README](README.md#known-hazards) lists them: look there first when a card
does not start, says that it has no address, or loses frames.

## A first program

A tester for the network sockets of a house. You carry a small PC from room to room, plug
it in, and it says whether the socket is good. Here the card is a model of its registers,
with a router at the other end of the cable:

<!-- example: examples/e1000_first.cpp -->
```cpp
// A tester for network sockets. Here the PC is a simulated one, with a router on its cable.
#include "card_bench.hpp"
#include "socket_check.hpp"

#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/io/address.hpp>

namespace {

vtr::task<void> test_socket(bench& on) {
  switch (co_await check_socket(on.card, on.buffers, on.time, home_router)) {
  case socket_state::good:
    std::puts("the socket is good: the router answers");
    break;
  case socket_state::nobody_answers:
    std::puts("there is a network, but no router answers");
    break;
  case socket_state::dead:
    std::puts("the socket is dead, or the cable is");
    break;
  }
}

vtr::task<void> go_through_the_house(bench& on) {
  try {
    // The first card of its kind in this PC. It wakes the program by the message of line 0.
    on.card.start(on.pc.first(e1000::is_card<e1000::e1000e_chip>), {.interrupt = on.pc.line(0)});
    std::printf("our card is %s\n", vtr::io::text(on.card.mac()).c_str());
    co_await test_socket(on);
    on.router.answers = false; // somebody switches the router off
    co_await test_socket(on);
    on.pc.unplug_cable(); // and pulls the cable out
    co_await test_socket(on);
  } catch (const vtr::failure& failed) {
    std::printf("the card: %s\n", failed.what());
  }
}

} // namespace

int main() {
  bench on;
  on.run(go_through_the_house(on));
}
```

<!-- output: examples/e1000_first.out -->
```text
our card is 52:54:00:12:34:56
the socket is good: the router answers
there is a network, but no router answers
the socket is dead, or the cable is
```

`bench`, from [`card_bench.hpp`](examples/card_bench.hpp), is a simulated PC with one card
in it, the router, a clock, the loop that runs the program, and memory for the frames.
`start` does all that the card needs, or throws and says what is wrong; the place is where
in the PC the card is plugged in. The test itself is a file of its own. It also takes the cards of [`virtio`](../virtio/USAGE.md), `lan95xx`
and a USB network adapter:

<!-- example: examples/socket_check.hpp#check -->
```cpp
enum class socket_state { dead, nobody_answers, good };

// Three times, a second apart: "who has this address?", to everybody on the cable.
template <class Card>
vtr::task<void> ask(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& time,
                    vtr::io::ipv4_address router, vtr::io::cancel_token stop) {
  namespace ethernet = vtr::ethernet;
  constexpr auto everybody = vtr::io::mac_address::broadcast();
  for (int i = 0; i < 3; ++i) {
    vtr::lease question = buffers.try_acquire();
    if (!question.empty()) {
      const std::span<std::byte> frame =
          question.append(ethernet::header_size + ethernet::arp_size);
      ethernet::write(frame, {everybody, card.mac(), ethernet::type_arp});
      ethernet::write_arp(frame.subspan(ethernet::header_size),
                          {ethernet::arp_op::request, card.mac(), {}, {}, router});
      (void)card.try_transmit(std::move(question)); // no room now: there is a next time
    }
    if (!co_await time.sleep_for(vtr::time::seconds(1), stop))
      co_return;
  }
}

// Takes frames from the card until one is the router's answer.
template <class Card>
vtr::task<void> listen(Card& card, vtr::lease buffer, vtr::io::ipv4_address router,
                       vtr::io::cancel_token stop, bool& answered) {
  namespace ethernet = vtr::ethernet;
  while (!answered) {
    auto got = co_await card.receive(std::move(buffer), stop); // gives an empty one for a full one
    if (!got.status)
      co_return; // `ask` is done
    const std::span<const std::byte> frame = got.buffer.bytes();
    if (const auto top = ethernet::parse(frame); top && top->type == ethernet::type_arp)
      if (const auto arp = ethernet::parse_arp(frame.subspan(ethernet::header_size)))
        answered = arp->op == ethernet::arp_op::reply && arp->sender_ip == router;
    buffer = std::move(got.buffer);
  }
}

// Nobody else uses the card meanwhile, and `buffers` has two free. Throws a vtr::failure when the
// card itself fails.
template <class Card>
vtr::task<socket_state> check_socket(Card& card, vtr::buffer_pool& buffers,
                                     vtr::exec::executor& time, vtr::io::ipv4_address router) {
  (void)card.link_changed(); // looks, and link_up() has the news
  if (!card.link_up()) {     // the two ends of a cable first agree on a speed: that takes seconds
    const auto comes = co_await vtr::io::within(time, vtr::time::seconds(10), [&](auto stop) {
      return vtr::io::link_change(card, time, stop);
    });
    if (!comes)
      co_return socket_state::dead;
  }

  vtr::lease buffer = buffers.try_acquire();
  if (buffer.empty())
    vtr::io::raise_failure(vtr::io::error::no_buffer_space);
  bool answered = false;
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, ask(card, buffers, time, router, stop.token()),
                               listen(card, std::move(buffer), router, stop.token(), answered));
  if (answered)
    co_return socket_state::good;
  (void)card.link_changed(); // has somebody pulled the cable meanwhile?
  co_return card.link_up() ? socket_state::nobody_answers : socket_state::dead;
}
```

- **The question works in any house whose router's address you know.** "Who has
  192.168.1.1?" goes to everybody on the cable, and the sender may leave its own address
  open. A big switch in an office may let nothing through for the first 30 seconds: ask
  for longer there.
- **You give the card an empty buffer and get back a full one.** The buffer is a
  `vtr::lease`: whoever holds it owns the memory, and it goes back to its pool when you
  drop it. `receive` keeps yours for a later frame, and gives you the one that the frame
  is in. Nothing is copied. `clear()` a buffer that you fill again yourself.
- **`try_transmit` returns at once.** The frame is then the card's, and leaves in the
  background. When 255 are under way already it says `no_buffer_space`, and the frame is
  gone. Short frames are filled up to the 60 bytes that a cable wants. The largest has
  1514 bytes, or 1518 with a VLAN tag, and a larger one throws.
- **To send or receive allocates nothing,** and the driver has no coroutines of its own: a
  `receive` waits in the frame of the task that awaits it. The buffers come from your
  pool, and `start` takes 8 KB for its lists from the page heap, until `shutdown`. Your
  tasks have their frames on the heap, and `link_change` has one while it waits.
- **`when_any` runs two tasks until one ends,** and cancels the other through `stop`. So
  the test is over with the answer, or after the third question. It takes more than two as
  well, and is in `<vtr/exec/when_any.hpp>`.
- **One `receive` at a time.** A second one, while the first waits, comes back at once
  with `no_buffer_space`. So the test needs the card to itself: not beside a network
  stack.
- **`receive` and `try_transmit` throw** a `vtr::failure` when the card fails. The others
  do not.
- **Frames wait in the card until somebody takes them,** also those of the last room, and
  what you sent without a cable leaves when there is one again. For a new room `shutdown`
  the card and `start` it again.

You link `vtr::e1000`, `vtr::executor` and `vtr::ethernet`, and for the bench
`vtr::simulation`.
[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Use the real card

On a PC the firmware has given the card its address, and `e1000::card` finds it on the PCI
bus. It is the driver, its memory and its interrupt in one object. This tests the socket
of every card in the machine that has one kind of chip:

<!-- example: examples/e1000_pc.cpp#cards -->
```cpp
namespace hw = vtr::x86_64; // the processor's side of an image
namespace e1000 = vtr::e1000;
using pc_type = vtr::pci::host<hw::pci_config_access, hw::uncached_mmio, hw::identity_dma>;

// Tests the socket of each card that has the chip `Chip`, and returns how many there are.
template <class Chip>
int test_cards(const char* name, pc_type& pc, vtr::exec::executor& time, hw::idle_source& idle,
               vtr::exec::interrupt_source& interrupts, vtr::machine::msi_message line,
               vtr::io::ipv4_address router, void (*print)(const char*, ...)) {
  // Static, because the card's 31 KB are too much for some stacks: the first call's `pc` and `time`
  // are the ones that it keeps.
  static vtr::paged_buffer_pool<> buffers{2048}; // one frame each
  static e1000::card<Chip, pc_type, vtr::exec::executor> card(pc, time, buffers);
  int found = 0;
  for (const vtr::pci::address place : pc.all(e1000::is_card<Chip>)) {
    ++found;
    try {
      card.start(place, {.interrupt = line});
      const auto state =
          vtr::exec::run(time, check_socket(card, buffers, time, router), idle, interrupts, card);
      print("%s: %s\n", name,
            state == socket_state::good   ? "good"
            : state == socket_state::dead ? "dead"
                                          : "no router answers");
    } catch (const vtr::failure& failed) {
      print("%s: %s\n", name, failed.what());
    }
    card.shutdown(); // which gives its buffers back
  }
  return found;
}
```

If your PC has one card, `card.start(pc.first(e1000::is_card<Chip>), {.interrupt = line})`
is all. `start` resets the card, tells it how to interrupt, and gives it 255 of your
buffers for the frames that come. The program sleeps until the card calls. For both chips:

<!-- example: examples/e1000_pc.cpp#sockets -->
```cpp
// Returns how many Intel cards there are that this driver knows. `line` is the message that they
// send when a frame has come.
int test_sockets(pc_type& pc, vtr::exec::executor& time, hw::idle_source& idle,
                 vtr::exec::interrupt_source& interrupts, vtr::machine::msi_message line,
                 vtr::io::ipv4_address router, void (*print)(const char*, ...)) {
  return test_cards<e1000::e1000e_chip>("82574L", pc, time, idle, interrupts, line, router, print) +
         test_cards<e1000::igb_chip>("82576", pc, time, idle, interrupts, line, router, print);
}
```

These are the parts for x86-64, from `vtr::x86_64`; the clock, the sleep and the interrupt
line come from your image's start-up code. This repository's
[`x86_64-uefi`](../../platforms/x86_64-uefi/README.md) is complete start-up code: its
`pci_devices()` gives `pc`, and
[this program](../../platforms/x86_64-uefi/demo/guides_e1000_demo.cpp) shows the rest. A
test boots it on a PC of QEMU with three cards, and asks for the router 10.0.2.2, which
the network of one card does not have:

<!-- expected: ../../platforms/x86_64-uefi/CMakeLists.txt#guides_e1000_qemu -->
```text
82574L: good
82574L: no router answers
82576: good
3 cards
```

- **Name the card among the sources of `run`,** as `card` is here: that is where its
  frames are taken. The interrupt only wakes the processor. Two cards at once are two
  objects, and both are named; they may share a line.
- **A card without an interrupt works too:** leave `.interrupt` out, and the processor
  wakes 10,000 times a second to look. A line that never fires loses no frame either, but
  one may come a second late: the card is looked at once a second in any case.
- **After a start that throws** the card holds no memory and none of your buffers, and
  writes nowhere. You may start it again, or another one.
- **An `e1000::card` is for one chip,** so an image holds the code of the chips that it
  names. `e1000::e1000e_card` is the 82574L's, `e1000::igb_card` the 82576's.
- **`identity_dma` says that the card reaches memory directly.** The firmware must not
  have left an IOMMU on in between, the part of a PC that gives devices other addresses
  than the processor's. For a machine whose devices do not see the
  processor's caches the driver does not compile.
- `e1000::nic_device` is the driver without all this: you give it the registers, the
  memory and the interrupts. Take it where there is no PCI or no page heap.
- **`shutdown` drops what has not left yet.** A program that says something last waits
  until `card.tx_in_flight()` is 0, but not for ever: without a cable nothing leaves.

For a program on bare frames, `virtio`'s guide has
[more](../virtio/USAGE.md#without-addresses-and-sockets), and this card takes the same
code. For a web server or anything else with addresses, the way is the one that
[`virtio`'s guide](../virtio/USAGE.md#get-on-the-network) shows: `net::attach_device` and
`net::receive_loop` take this card as they take that one. The web application of this
repository boots on both chips so.

## When it goes wrong

What fails throws a `vtr::failure`, and its `what()` says it in words for the person who
runs the program. Here somebody plays with a PC, and at last puts a broken card in:

<!-- example: examples/e1000_faults.cpp#hands -->
```cpp
on.world.after(seconds(3), [&] { on.pc.unplug_cable(); });
on.world.after(seconds(7), [&] { on.pc.plug_cable(); });
on.world.after(seconds(12), [&] { on.pc.pull(0); }); // the card itself
on.run(bad_day(on));
on.run(bad_day(on)); // the slot is empty
on.pc.plug(0);
on.pc.card(0).opts().reset_sticks = true; // and the card that comes back is broken
on.run(bad_day(on));
```

The program counts frames, and says when the cable goes and comes. 300 frames arrive while
it does something else:

<!-- example: examples/e1000_faults.cpp#cable -->
```cpp
// Tells when the cable is pulled out and plugged in. For every card that knows it.
template <class Card>
vtr::task<void> watch_cable(Card& card, vtr::exec::executor& time, vtr::io::cancel_token stop) {
  while (const auto in = co_await vtr::io::link_change(card, time, stop))
    std::printf("%2d s: the cable is %s\n", static_cast<int>(time.now().ns / 1'000'000'000),
                *in ? "in" : "out");
}

vtr::task<void> count_frames(bench& on, vtr::io::cancel_token stop, int& frames) {
  vtr::lease buffer = on.buffers.try_acquire();
  while (true) {
    auto got = co_await on.card.receive(std::move(buffer), stop);
    if (!got.status)
      co_return;
    ++frames;
    buffer = std::move(got.buffer);
  }
}

vtr::task<void> bad_day(bench& on) {
  int frames = 0;
  try {
    on.card.start(on.pc.place(0), {.interrupt = on.pc.line(0)});
    for (int i = 0; i < 300; ++i) // they come while the program does something else
      on.pc.wire_frame(60);
    vtr::io::cancel_source stop;
    co_await vtr::exec::when_any(stop, watch_cable(on.card, on.time, stop.token()),
                                 count_frames(on, stop.token(), frames));
  } catch (const vtr::failure& failed) {
    std::printf("after %d frames: %s\n", frames, failed.what());
  }
}
```

`link_change`, from `<vtr/io/link_change.hpp>`, waits for the next change of any card's
cable. A card can be gone too, one in a drawer or a virtual machine's: then a waiting
`receive` and `link_change` throw within a second, and so does each later call.

<!-- output: examples/e1000_faults.out -->
```text
 3 s: the cable is out
 7 s: the cable is in
after 255 frames: I/O failure
after 0 frames: there is no device in this place: is it plugged in?
after 0 frames: the card does not come out of its reset
```

- **Frames wait for you, up to 255,** and on a real card a few more in its own memory.
  What comes after that is lost, as on any network, and nothing tells you: the driver does
  not read the card's own count of it. Its own counts are in `card.stats()`.
- **A cable that is out stops nothing.** `receive` goes on waiting, and `try_transmit`
  takes frames until its 255 places are full. `link_up()` has the news of the last look,
  which `link_change` or `link_changed()` takes.
- **A card that lost its settings,** because something reset it, counts as gone. `start`
  it again.
- **`shutdown` before the buffers go.** The card writes into them until then. The card's
  destructor does it too, so make the card after the buffers. When it is still there and
  does not react, the program stops with a panic: the card could write into that memory at
  any time. A card that is gone cannot, and there `shutdown` just works.
- **`start` holds the processor,** for microseconds when all is well and for 1.5 seconds
  at most with a broken card. Nothing else of your program runs meanwhile.

## Testing your program

`e1000::testing::sim_pc`, from `<vtr/e1000/testing/sim_pc.hpp>`, is a PC with cards in its
slots, and stands where `pc` does. `pc.add()` puts one in, and `pc.wire(frame)` is a frame
that arrives. `pc.card(0).sent` is what the card has sent, oldest first, before the
filling up to 60 bytes. The bench's router takes the frames from there; with
`router.answers = false` they stay. `pc.unplug_cable()` pulls the cable, `pc.pull(0)` the
card. `pc.card(0).violations` lists each rule of the chip that the driver broke, and stays
empty unless you change the driver. The clock is simulated, so the ten seconds that the
tester waits for a cable take no time. For the 82576 name `e1000::igb_chip` in place of
`e1000e_chip`.

With QEMU, `-netdev user,id=n1 -device e1000e,netdev=n1,romfile=` gives a machine the card
and a small network with a router at 10.0.2.2. The empty `romfile` keeps the firmware from
starting a driver of its own for the card. On a real PC, switch off starting from the
network in the firmware's settings: such a driver may still have the card when yours
comes.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

It carries this repository's web application on both of QEMU's cards. It has one queue
each way, lets the processor compute every checksum, and hears only what is sent to its
own address, to everybody or to a group: a program that listens to other machines' talk,
or a bridge, cannot be built on it.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `for (const vtr::pci::address place : pc.all(e1000::is_card<Chip>)) {` breaks 1: a
  program for either chip goes through the machine once for each, with an object for each.
  Wanted: one card type that finds out which chip it has.