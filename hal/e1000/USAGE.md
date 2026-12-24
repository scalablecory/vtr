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
// A tester for network sockets. Here the card is a register model, with a router on its cable.
#include "card_bench.hpp"
#include "socket_check.hpp"

#include <cstdio>
#include <vtr/core/failure.hpp>

namespace {

vtr::task<void> test_socket(bench& on) {
  try {
    switch (co_await check_socket(on.card, on.buffers, on.loop, home_router)) {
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
  } catch (const vtr::failure& failed) {
    std::printf("the card fails: %s\n", failed.what());
  }
}

} // namespace

int main() {
  e1000::testing::host_dma dma; // the way the card reaches memory
  nic chip(dma);
  static bench on{.chip = chip, .dma = dma};
  if (!on.start()) {
    std::puts("the card does not start");
    return 1;
  }
  const auto mac = on.card.mac().bytes;
  std::printf("our card is %02x:%02x:%02x:%02x:%02x:%02x\n", mac[0], mac[1], mac[2], mac[3], mac[4],
              mac[5]);

  on.run(test_socket(on));

  on.cable.answers = false; // somebody switches the router off
  on.run(test_socket(on));

  chip.set_link(false); // and pulls the cable out
  on.run(test_socket(on));

  on.card.shutdown(); // `on` outlives the chip that it uses
  return 0;
}
```

<!-- output: examples/e1000_first.out -->
```text
our card is 52:54:00:12:34:56
the socket is good: the router answers
there is a network, but no router answers
the socket is dead, or the cable is
```

`bench`, from [`card_bench.hpp`](examples/card_bench.hpp), is the model's surroundings:
the router, a clock, the loop that runs the program, memory for the card. The test itself
is a file of its own. It also takes the cards of [`virtio`](../virtio/USAGE.md), `lan95xx`
and a USB network adapter:

<!-- example: examples/socket_check.hpp#check -->
```cpp
enum class socket_state { dead, nobody_answers, good };

// Three times, a second apart: "who has this address?", to everybody on the cable.
template <class Card>
vtr::task<void> ask(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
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
    if (!co_await loop.sleep_for(vtr::time::seconds(1), stop))
      co_return;
    (void)card.link_changed(); // looks: has somebody pulled the cable?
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
                                     vtr::exec::executor& loop, vtr::io::ipv4_address router) {
  // The two ends of a cable first agree on a speed, which takes some seconds.
  const auto latest = loop.now() + vtr::time::seconds(10);
  (void)card.link_changed(); // looks, and link_up() has the news
  while (card.ready() && !card.link_up() && loop.now() < latest) {
    (void)co_await loop.sleep_for(vtr::time::milliseconds(100));
    (void)card.link_changed();
  }
  if (!card.ready())
    vtr::io::raise_failure(vtr::io::error::io_failure);
  if (!card.link_up())
    co_return socket_state::dead;

  vtr::lease buffer = buffers.try_acquire();
  if (buffer.empty())
    vtr::io::raise_failure(vtr::io::error::no_buffer_space);
  bool answered = false;
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, ask(card, buffers, loop, router, stop.token()),
                               listen(card, std::move(buffer), router, stop.token(), answered));
  if (answered)
    co_return socket_state::good;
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
  pool. Your tasks have their frames on the heap: here the largest has 1,144 bytes with
  Clang 20 and 448 with GCC 14.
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
  the card and `init` it again.

You link `vtr::e1000`, `vtr::executor`, `vtr::ethernet` and `vtr::pools`.
[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Use the real card

The driver needs what the start-up code of your image has: the way to the PCI devices, a
loop, interrupts. The card itself is five things together.

<!-- example: examples/e1000_pc.cpp#card -->
```cpp
namespace hw = vtr::x86_64; // the processor's side of an image
namespace e1000 = vtr::e1000;

struct pc_machine {
  hw::pci_config_access& config;           // the way to the PCI devices' settings
  const vtr::pci::host_bridge& bridge;     // where the processor sees their registers
  vtr::exec::executor& loop;               // runs the tasks
  vtr::exec::interrupt_source& interrupts; // brings the devices' interrupts to them
  hw::idle_source& idle;                   // sleeps until an interrupt
};
using pci_device = vtr::pci::device<hw::pci_config_access>;

// One card of the machine, and all that its driver works with. `Chip` is e1000::e1000e_chip or
// e1000::igb_chip.
template <class Chip>
struct pc_card {
  using driver = e1000::nic_device<vtr::regs::mmio_bus<>, hw::identity_dma, Chip>;

  e1000::pci_function registers;
  hw::identity_dma dma; // the card sees memory as the processor does
  alignas(128) std::array<std::byte, driver::memory_needed(256, 256)> rings{};
  vtr::paged_buffer_pool<> buffers{2048}; // one frame each; 255 wait in the card
  driver card; // the last member, so that it stops the card before the others go

  // `interrupt` is what the card sends when a frame has come.
  bool start(pci_device& device, const pc_machine& m, vtr::machine::msi_message interrupt) {
    return registers.probe(device, m.bridge, hw::uncached_mmio{}) &&
           registers.set_msix(0, interrupt) &&
           card.init(vtr::regs::mmio_bus<>(registers.registers()), dma, rings, buffers,
                     {.rx_vector = 0})
               .has_value();
  }
};
```

`probe` finds the card's registers. `set_msix` tells the card how to interrupt: number 0
of its interrupts (`.rx_vector = 0`) is the message that you give it. `init` resets the
card and gives it the first 255 buffers and the rings, two lists in which the card and the
driver tell each other which buffer is whose. Then look for the cards and test the socket
of each:

<!-- example: examples/e1000_pc.cpp#sockets -->
```cpp
template <class Chip>
vtr::task<void> test_socket(pc_card<Chip>& pc, vtr::exec::executor& loop,
                            vtr::io::ipv4_address router, void (*print)(const char*, ...)) {
  try {
    const auto state = co_await check_socket(pc.card, pc.buffers, loop, router);
    print("%s\n", state == socket_state::good   ? "good"
                  : state == socket_state::dead ? "dead"
                                                : "no router answers");
  } catch (const vtr::failure& failed) {
    print("the card fails: %s\n", failed.what());
  }
}

template <class Chip>
void test_card(pci_device& device, pc_machine& m, vtr::machine::msi_message interrupt,
               vtr::io::ipv4_address router, void (*print)(const char*, ...)) {
  static pc_card<Chip> pc; // 40 KB: too large for some stacks
  if (!pc.start(device, m, interrupt)) {
    print("the card does not start\n");
    return;
  }
  vtr::exec::run(m.loop, test_socket(pc, m.loop, router, print), m.idle, m.interrupts, pc.card);
  pc.card.shutdown(); // or the card goes on writing into the buffers
}
} // namespace

// Returns how many Intel cards there are that this driver knows.
int test_sockets(pc_machine& m, vtr::machine::msi_message interrupt, vtr::io::ipv4_address router,
                 void (*print)(const char*, ...)) {
  int found = 0;
  vtr::pci::enumerate(m.config, [&](pci_device& device) {
    if (device.vendor() != e1000::pci_vendor_intel)
      return;
    if (device.device_id() == e1000::device_82574l) {
      ++found;
      print("82574L: ");
      test_card<e1000::e1000e_chip>(device, m, interrupt, router, print);
    } else if (device.device_id() == e1000::device_82576) {
      ++found;
      print("82576: ");
      test_card<e1000::igb_chip>(device, m, interrupt, router, print);
    }
  });
  return found;
}
```

This repository's [`x86_64-uefi`](../../platforms/x86_64-uefi/README.md) is complete
start-up code, and
[calls this function](../../platforms/x86_64-uefi/demo/guides_e1000_demo.cpp). A test
boots it on a PC of QEMU with three cards, and asks for the router 10.0.2.2, which the
third card's network does not have:

<!-- expected: ../../platforms/x86_64-uefi/CMakeLists.txt#guides_e1000_qemu -->
```text
82574L: good
82576: good
82574L: no router answers
3 cards
```

- **The interrupt only wakes the processor.** It is the `pc.card` at the end of `run` that
  then picks up the frame. Every device that you use belongs there.
- **A `pc_card` is for one chip,** so an image holds the code of the chips that it names.
  A program for one machine names one.
- **`identity_dma` says that the card reaches memory directly.** The firmware must not
  have left an IOMMU on in between, the part of a PC that gives devices other addresses
  than the processor's. For a machine whose devices do not see the
  processor's caches the driver does not compile.
- **Two cards at once** are two `pc_card`s, each with an interrupt of its own
  (`message_for(0)`, `message_for(1)`) and its place in `run`.
- **`shutdown` drops what has not left yet.** A program that says something last waits
  until `card.tx_in_flight()` is 0, but not for ever: without a cable nothing leaves.

For a program on bare frames, `virtio`'s guide has
[more](../virtio/USAGE.md#without-addresses-and-sockets), and this card takes the same
code. For a web server or anything else with addresses, the way is the one that
[`virtio`'s guide](../virtio/USAGE.md#get-on-the-network) shows: `net::attach_device` and
`net::receive_loop` take this card as they take that one. The web application of this
repository boots on both chips so.

## When it goes wrong

`init` returns what is wrong. To a person, that comes down to this:

<!-- example: examples/e1000_faults.cpp#why -->
```cpp
const char* why(e1000::init_error e) {
  using enum e1000::init_error;
  switch (e) {
  case reset_timeout:
  case phy_timeout:
  case queue_timeout:
    return "it does not answer in time";
  case no_mac:
    return "it has no address of its own";
  case no_buffers:
    return "there are too few buffers, or they are smaller than 2048 bytes";
  case no_memory:
    return "the rings are too small, not on a multiple of 128, or out of the card's reach";
  case bad_config:
    return "a ring's size or a vector is not possible";
  }
  return "?";
}
```

`phy_timeout` can also mean that the part of the chip that drives the cable refuses, and
`no_mac` that the driver looked too early.

After that, the thing that happens every day is a cable that somebody pulls out:

<!-- example: examples/e1000_faults.cpp#cable -->
```cpp
// Once a second: is the cable in, and the card still there?
template <class Card>
vtr::task<void> watch_cable(Card& card, vtr::exec::executor& loop, vtr::io::cancel_token stop) {
  while (co_await loop.sleep_for(vtr::time::seconds(1), stop)) {
    const auto news = card.link_changed(); // nothing when all is as before
    const int now = static_cast<int>(loop.now().ns / 1'000'000'000);
    if (!card.ready()) {
      std::printf("%2d s: the card is gone\n", now);
      (void)co_await loop.sleep_for(vtr::time::seconds(1), stop); // the others notice it too
      co_return;
    }
    if (news)
      std::printf("%2d s: the cable is %s\n", now, *news ? "in" : "out");
  }
}
```

It also finds a card that is gone, which a PCI card in a drawer or a virtual machine can
be. Then a waiting `receive` and each later call throw a `vtr::failure`. Here is a program
that counts frames through such a day, after 300 came at once while it did something
else, and at last a card that never starts:

<!-- output: examples/e1000_faults.out -->
```text
300 frames while nobody looks: 45 are lost
 3 s: the cable is out
 7 s: the cable is in
12 s: the card is gone
the card fails after 255 frames: I/O failure
does not start: it does not answer in time
```

- **Frames wait for you, up to 255,** and on a real card a few more in its own memory.
  What comes after that is lost, as on any network, and nothing tells you: the driver does
  not read the card's own count of it. Its own counts are in `card.stats()`.
- **A cable that is out stops nothing.** `receive` goes on waiting, and `try_transmit`
  takes frames until its 255 places are full. Ask `link_up()` when it matters. It has the
  news of the last `link_changed()`, so call that now and then.
- **`shutdown` before the buffers go.** The card writes into them until then. The driver's
  destructor does it too, so make the driver the last member, as above. When the card is
  still there and does not react, the program stops with a panic: the card could write
  into that memory at any time. A card that is gone cannot, and there `shutdown` just
  works.

## Testing your program

`sim_nic<e1000::e1000e_chip>` is the model, and `sim_nic<e1000::igb_chip>` the one of the
82576; the bench names its chip in two places, `nic` and `bench::driver`.
`chip.deliver(frame)` is a frame that arrives. `chip.sent` is what the card has sent,
oldest first, before the filling up to 60 bytes. The bench's router takes the frames from
there; with `cable.answers = false` they stay. `chip.set_link(false)` pulls the cable,
`chip.opts().removed = true` the card. `chip.violations` lists each rule of the chip that
the driver broke, and stays empty unless you change the driver. The clock of the bench is
only a number, so the ten seconds that the tester waits for a cable take no time.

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

- `if (!pc.start(device, m, interrupt)) {` breaks 1: `pc_card` puts together by hand what
  every program needs, and the same again for each kind of card. Wanted: one `start` in
  the library, with the memory in its object.
- `return "it does not answer in time";` breaks 2: the errors of `init` have names and no
  text. Wanted: `describe(started.error())`.
- `(void)card.link_changed(); // looks: has somebody pulled the cable?` breaks 1: a
  program asks again and again whether the cable is in. Wanted:
  `co_await card.link_change(stop)`, which the card's interrupt ends.
- `#include "../tests/sim_nic.hpp" // the model: only a bench needs it` breaks 5: the
  model is in the library's own tests, where a program outside this repository cannot
  include it. Wanted: `#include <vtr/e1000/testing/sim_nic.hpp>`.
- Held by the release check: `vtr/e1000/nic.hpp nic_config`.
