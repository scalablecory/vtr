# cadence: the network and serial ports of a Zynq UltraScale+ board, without Linux

You have a board with one of AMD's Zynq UltraScale+ chips, a ZCU102 perhaps, and a program
on it without an operating system. It should say something: over the network cable, or
first of all over the serial port. Both devices in the chip are bought designs from
Cadence. These are their drivers: you hand the network one memory, and it carries frames
between that memory and the cable. On top you send and receive frames yourself, or put a
[network stack](../../libraries/net/netstack/README.md) there and have addresses and
sockets.

A frame goes straight into your buffer of 2048 bytes, nothing is allocated for it, and a
task that waits for one lets the others run. And you can run the whole program at your PC
before you have the board, against models that lose the cable or a frame when you say so.

That is for a program that has the board to itself. Linux's driver for this network
controller, `macb`, has run on real boards for many years. Without Linux, AMD's own
drivers, `emacps` and `uartps`, come with its tools and know the boards.

Where it works today:

| your board | |
| --- | --- |
| QEMU's `xlnx-zcu102` | yes: tests boot it, with this repository's web application too |
| a real ZCU102, or another board with that chip | not tried; the network needs settings of the chip that nothing here makes |
| a Raspberry Pi 5 | no: the network controller is of this kind, but nothing here connects it yet |
| a Zynq-7000 | the serial port is the same and not tried; its network controller is refused |

**The drivers have not met real hardware yet.** The settings are
[further down](#use-the-real-board). The network driver hears only frames that are sent to
its own address, to everybody or to a group: it cannot watch what other machines say to
each other.

## A first program

Who is on this network? You plug the board into a home network, and it lists the machines
that answer. Here the controller is a model of its registers, with three machines on its
cable:

<!-- example: examples/cadence_first.cpp -->
```cpp
// Who is on this network? Here the board is a register model, with three machines on its cable.
#include "board_bench.hpp"
#include "who_is_here.hpp"

#include <cstdarg>
#include <cstdio>
#include <vtr/core/failure.hpp>

namespace {

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

vtr::task<void> look_around(bench& on) {
  try {
    const char* wrong = co_await connect(on.card, on.loop);
    if (wrong != nullptr) {
      print("%s\n", wrong);
      co_return;
    }
    const unsigned machines = co_await who_is_here(on.card, on.buffers, on.loop, home, &print);
    print("%u machines\n", machines);
  } catch (const vtr::failure& failed) {
    print("the network controller fails: %s\n", failed.what());
  }
}

} // namespace

int main() {
  vtr::cadence::testing::host_dma dma; // the way the controller reaches memory
  vtr::cadence::testing::sim_gem chip(dma);
  static bench on{.chip = chip, .dma = dma};
  on.cable.hosts = {1, 20, 77};
  if (!on.start()) {
    std::puts("the network controller does not start");
    return 1;
  }
  on.run(look_around(on));

  chip.set_cable(false); // somebody pulls the cable out
  on.run(look_around(on));

  on.card.shutdown(); // `on` outlives the chip that it uses
}
```

<!-- output: examples/cadence_first.out -->
```text
192.168.1.1 is 02:00:00:00:00:01
192.168.1.20 is 02:00:00:00:00:14
192.168.1.77 is 02:00:00:00:00:4d
3 machines
nothing is at the other end of the cable
```

`bench`, from [`board_bench.hpp`](examples/board_bench.hpp), is the model's surroundings:
the machines, a clock, the loop that runs the program, memory for the controller. `home`
there is the network 192.168.1.0. Two steps are left, and they are the same on a board.
The first is the cable. A chip of its own drives it, the PHY, and has to agree on a speed
with the far end:

<!-- example: examples/who_is_here.hpp#cable -->
```cpp
// Finds the chip that drives the cable, and has it agree with the far end on one of `speeds`,
// which takes some seconds. Returns what is wrong, or nullptr when there is a link.
template <class Card>
vtr::task<const char*> connect(Card& card, vtr::exec::executor& loop,
                               vtr::phy::advertisement speeds = {}) {
  auto wires = card.mdio();
  const auto address = vtr::phy::find_c22(wires);
  if (!address)
    co_return "no chip for the cable answers";
  vtr::phy::c22_phy phy(wires, *address);
  if (!phy.start_autoneg(speeds))
    co_return "the chip for the cable cannot do these speeds";
  for (int tenths = 0; tenths < 100; ++tenths) {
    (void)co_await loop.sleep_for(vtr::time::milliseconds(100)); // first, as it starts anew
    const auto link = phy.status();
    if (link && link->up) {
      card.set_link(*link); // the controller has to send at that speed
      co_return nullptr;
    }
  }
  co_return "nothing is at the other end of the cable";
}
```

The second asks for each address, and listens at the same time:

<!-- example: examples/who_is_here.hpp#scan -->
```cpp
using print_function = void (*)(const char*, ...);

// "Who has this address?", to everybody on the cable, for the addresses from .1 to .254 of a
// `network` that ends in .0, each once.
template <class Card>
vtr::task<void> ask_for_all(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                            vtr::io::ipv4_address network, vtr::io::cancel_token stop) {
  namespace ethernet = vtr::ethernet;
  constexpr auto everybody = vtr::io::mac_address::broadcast();
  for (std::uint32_t host = 1; host <= 254; ++host) {
    vtr::lease question = buffers.try_acquire();
    if (!question.empty()) {
      const std::span<std::byte> frame =
          question.append(ethernet::header_size + ethernet::arp_size);
      ethernet::write(frame, {everybody, card.mac(), ethernet::type_arp});
      ethernet::write_arp(frame.subspan(ethernet::header_size),
                          {ethernet::arp_op::request, card.mac(), {}, {}, {network.value + host}});
      (void)card.try_transmit(std::move(question)); // refused when 255 are under way
    }
    if (!co_await loop.sleep_for(vtr::time::milliseconds(2), stop))
      co_return;
  }
  (void)co_await loop.sleep_for(vtr::time::seconds(1), stop); // for the slow ones
}

// Takes frames from the card, and tells of each machine that answers, once.
template <class Card>
vtr::task<void> hear_answers(Card& card, vtr::lease buffer, vtr::io::ipv4_address network,
                             vtr::io::cancel_token stop, print_function print,
                             std::bitset<256>& here) {
  namespace ethernet = vtr::ethernet;
  while (true) {
    auto got = co_await card.receive(std::move(buffer), stop); // gives an empty one for a full one
    if (!got.status) {
      if (got.status.error() != vtr::io::error::canceled) // that is `stop`
        print("cannot listen: is somebody else receiving?\n");
      co_return;
    }
    const std::span<const std::byte> frame = got.buffer.bytes();
    const auto top = ethernet::parse(frame);
    const auto arp = top && top->type == ethernet::type_arp
                         ? ethernet::parse_arp(frame.subspan(ethernet::header_size))
                         : std::nullopt;
    if (arp && arp->op == ethernet::arp_op::reply &&
        arp->sender_ip.value >> 8 == network.value >> 8) {
      const auto ip = arp->sender_ip;
      const auto& mac = arp->sender_mac.bytes;
      if (!here[ip.octet(3)])
        print("%u.%u.%u.%u is %02x:%02x:%02x:%02x:%02x:%02x\n", ip.octet(0), ip.octet(1),
              ip.octet(2), ip.octet(3), mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
      here.set(ip.octet(3));
    }
    buffer = std::move(got.buffer);
  }
}

// How many machines answer. Nobody else uses the card meanwhile. Throws a vtr::failure when the
// card fails.
template <class Card>
vtr::task<unsigned> who_is_here(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                                vtr::io::ipv4_address network, print_function print) {
  vtr::lease buffer = buffers.try_acquire();
  if (buffer.empty())
    vtr::io::raise_failure(vtr::io::error::no_buffer_space);
  std::bitset<256> here;
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(
      stop, ask_for_all(card, buffers, loop, network, stop.token()),
      hear_answers(card, std::move(buffer), network, stop.token(), print, here));
  co_return static_cast<unsigned>(here.count());
}
```

- **"Who has 192.168.1.20?" is a frame to everybody on the cable,** and the machine with
  that address answers with the number of its network card. In `write_arp` stand our own
  number and address, then theirs. We have no address, so ours is empty, and their number
  is the question. Each address is asked once. A machine that sleeps, or is behind a
  router, does not answer.
- **Not while machines join the network.** To one that is just trying an address, such a
  question can look as if somebody else wanted that address.
- **You give the controller an empty buffer and get back a full one.** The buffer is a
  `vtr::lease`: whoever holds it owns the memory, and it goes back to its pool when you
  drop it. `receive` keeps yours for a later frame, and gives you the one that the frame
  is in. Nothing is copied, as long as yours has 2048 bytes. Into a smaller one the frame
  is copied, and when it does not fit you get `message_too_long`.
- **`try_transmit` returns at once.** The frame is then the controller's, and leaves in
  the background. When 255 are under way already it says `no_buffer_space`, and the frame
  is gone. The largest has 1514 bytes, or 1518 with a VLAN tag, and a larger one throws.
- **To send or receive allocates nothing,** and the driver has no coroutines of its own: a
  `receive` waits in the frame of the task that awaits it. The buffers come from your
  pool. Your tasks have their frames on the heap: here the largest has 1,320 bytes with
  Clang 20 and 480 with GCC 14.
- **`when_any` runs tasks, two or more, until one ends.** It then asks the others to end,
  through `stop`, and waits until they have. So `hear_answers` ends when the last question
  has had its second.
- **One `receive` at a time.** A second one, while the first waits, comes back at once
  with `no_buffer_space`. So the scan needs the controller to itself: not beside a network
  stack.
- **`receive` and `try_transmit` throw** a `vtr::failure` when the controller fails, also a
  `receive` that was already waiting. After that only another `init` helps.

You link `vtr::cadence`, `vtr::ethernet`, `vtr::executor` and `vtr::pools`. The rest of what
the two headers include, `phy`, `async-io` and `time`, comes along with these.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Use the real board

<!-- example: examples/cadence_board.cpp#board -->
```cpp
using registers = vtr::regs::mmio_bus<>;
using memory = vtr::aarch64::identity_dma; // the controller sees the processor's caches
using controller = vtr::cadence::gem_device<registers, memory>;

struct no_sleep { // the loop asks the controller again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> look_around(controller& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                            vtr::io::ipv4_address network, unsigned& machines) {
  const print_function print = &vtr::aarch64::print;
  try {
    // Only 1000 Mbit/s: at the others the controller needs another clock, too.
    const char* wrong = co_await connect(card, loop, {.mbps10 = false, .mbps100 = false});
    if (wrong != nullptr)
      print("%s\n", wrong);
    else
      machines = co_await who_is_here(card, buffers, loop, network, print);
  } catch (const vtr::failure& failed) {
    print("the network controller fails: %s\n", failed.what());
  }
}

// `base` is where the controller's registers are, `clock_hz` the clock that drives them, and `mac`
// the number of this network card, or zeros for the one that the firmware has set. Returns how
// many machines answer.
unsigned scan_network(std::uint64_t base, std::uint32_t clock_hz, vtr::io::mac_address mac,
                      vtr::io::ipv4_address network) {
  static vtr::aarch64::counter_clock clock;
  static vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  static vtr::paged_buffer_pool<> buffers{2048}; // one frame each
  alignas(64) static std::array<std::byte, controller::memory_needed(256, 256)> rings;
  static memory dma;
  static controller card; // the last one, as it uses the others

  const auto started = card.init(registers(base), dma, rings, buffers,
                                 {.interrupts = false, .mac = mac, .pclk_hz = clock_hz});
  if (!started) {
    vtr::aarch64::print("the network controller does not start: %s\n", why(started.error()));
    return 0;
  }
  no_sleep idle;
  unsigned machines = 0;
  vtr::exec::run(loop, look_around(card, buffers, loop, network, machines), idle, card);
  card.shutdown(); // or it goes on writing into the buffers
  return machines;
}
```

The start-up code of your image has mapped the controller's registers as device memory,
has called `vtr::aarch64::init_counter()`, without which no time passes, and has memory
for coroutines and exceptions. This repository's
[`aarch64-kernel`](../../platforms/aarch64-kernel/README.md) is such code, and
[calls this function](../../platforms/aarch64-kernel/demo/guides_cadence_demo.cpp) with
what the device tree says. A test boots it on QEMU's board, whose small network has a
router and a name server:

<!-- expected: ../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_cadence_qemu -->
```text
10.0.2.2 is 52:55:0a:00:02:02
10.0.2.3 is 52:55:0a:00:02:03
2 machines
```

- **On a real chip the controller does not see the processor's caches** until the chip is
  told to let it. `identity_dma` says that it does, and nothing here tells the chip. QEMU
  has no caches, so there it works. **Without that setting do not start this driver:** the
  controller would take old memory for addresses, and write frames there. It may only be
  possible to make it in the boot loader.
- **The boot loader does the rest, too:** the controller's clocks and its reset, the pins to
  the PHY, and the PHY's own reset and delays. Nothing here does any of it.
- **At 10 or 100 Mbit/s the controller needs a slower clock,** which another part of the
  chip makes. `set_link` changes the controller only. So this program offers the far end
  1000 Mbit/s and nothing else, and with an old switch it finds nobody.
- **Which controller?** The chip has four. QEMU connects its network to the first, at
  `0xff0b'0000`; the socket of a real ZCU102 is on the fourth, at `0xff0e'0000`. Take the
  address from your board's device tree, where the controllers in use are marked `okay`.
- **`clock_hz` sets how fast it talks to the PHY.** The device tree has the number only when
  the clock is a fixed one; else your boot loader knows it, often 100 MHz. With 0 the
  setting stays as the firmware left it.
- **`connect` takes the first PHY that answers.** When several controllers share one
  connection to their PHYs, take the PHY's address from the device tree instead.
- **It takes half a megabyte** for the 256 frames that wait, from the pages of your image,
  and `rings` and `card` have some ten thousand bytes each: that is why they are `static`.
- **The loop never sleeps here.** The controller has an interrupt, and a program can sleep
  until it comes. [This one](../../platforms/aarch64-kernel/demo/gem_demo.cpp) does: it
  leaves `.interrupts` on, binds the interrupt (`bind_irq`), and gives `run` the loop's
  `idle_source` and its own `irq`. That one calls `card.acknowledge()`, then turns the
  interrupt on again. The `card` at the end of `run` picks up the frames.
- **`shutdown` before the buffers go.** The controller writes into them until then. It
  also drops what has not left yet: look at `card.tx_in_flight()` until it is 0, but not
  for ever. Do that in a task, between two `sleep_for`, as the number only changes while
  `run` runs.

For addresses and sockets, `net::attach_device` and `net::receive_loop` take this
controller as [`virtio`'s guide](../virtio/USAGE.md#get-on-the-network) shows them with
another. Only its `watch_cable` does not fit, as this controller does not know about the
cable. Take [the one below](#when-it-goes-wrong), and call `address.link_changed(link.up)`
in it.

## Talk over the serial port

A command line, here on a model of the port:

<!-- example: examples/cadence_serial.cpp#start -->
```cpp
// On a ZCU102: vtr::regs::mmio_bus<>(0xff00'0000), and a clock of 100 MHz.
vtr::cadence::uart port(bench.registers.bus());
if (!port.init(100'000'000, 115'200))
  return 1; // the clock cannot make this speed, or the port does not come out of its reset
say(port, "ready\n");
std::string line;
```

<!-- example: examples/cadence_serial.cpp#serial -->
```cpp
template <class Port>
void say(Port& port, std::string_view text) {
  for (const char c : text) {
    if (c == '\n')
      port.put('\r'); // a terminal wants both
    port.put(c);
  }
}

// Reads what has been typed, and answers each whole line. Call it now and then.
template <class Port>
void serve(Port& port, std::string& line) {
  for (int c = port.get(); c >= 0; c = port.get()) {
    if (c == '\n')
      continue;      // some terminals send it after the Enter key
    if (c != '\r') { // the Enter key
      if (line.size() < 80)
        line.push_back(static_cast<char>(c));
      continue;
    }
    if (line == "hello")
      say(port, "hello yourself\n");
    else
      say(port, "I only know hello\n");
    line.clear();
  }
}
```

Somebody types `hello` and then `reboot`:

<!-- output: examples/cadence_serial.out -->
```text
ready
hello yourself
I only know hello
```

- **`init` picks the nearest speed that the clock can make,** and refuses one that is more
  than 3% off, because the other side would read garbage. It also says `false` when the port
  does not come out of its reset in time. The port's registers are mapped as device memory
  before, as the controller's are.
- **Nothing is echoed.** Who types sees it only when the terminal shows it, or when you
  `put` each character back.
- **`put` waits while the port is full,** for a time that has an end. Then the character
  is lost, and `port.dropped()` counts it.
- **What is typed waits in the port,** which holds 64 characters. What comes after that is
  lost, so call `serve` often enough, or use the interrupt: `enable_receive_interrupt()`,
  and `port.receive(f)` in its handler, which gives `f` each character. Turn the interrupt
  on again after that, not before.
- With `aarch64-kernel` the port is already the console. Print with that there.

This part needs `vtr::cadence` alone, from `<vtr/cadence/uart.hpp>`.

## When it goes wrong

`init` returns what is wrong. To a person, that comes down to this:

<!-- example: examples/why.hpp#why -->
```cpp
inline const char* why(vtr::cadence::gem_init_error error) {
  using enum vtr::cadence::gem_init_error;
  switch (error) {
  case not_gem:
    return "another or an older controller is at this address, or none";
  case unsupported:
    return "a kind of this controller that the driver does not know";
  case no_mac:
    return "it has no address of its own: give one in the configuration";
  case no_buffers:
    return "there are too few buffers, or they are smaller than 2048 bytes";
  case no_memory:
    return "the rings are too small, not on a multiple of 64, or out of its reach";
  case bad_config:
    return "a ring's size or the clock is not possible";
  }
  return "?";
}
```

After that, the thing that happens every day is a cable that somebody pulls out. The
controller does not notice, only the PHY does, so ask it. `phy` is the `c22_phy` of
`connect`, and its first `link_changed()` tells how things are:

<!-- example: examples/cadence_faults.cpp#watch -->
```cpp
// Once a second: is the cable in? With another speed the controller has to change, too.
template <class Card, class Phy>
vtr::task<void> watch_cable(Card& card, Phy& phy, vtr::exec::executor& loop,
                            vtr::io::cancel_token stop) {
  while (co_await loop.sleep_for(vtr::time::seconds(1), stop)) {
    const auto news = phy.link_changed();
    if (!news || !*news)
      continue; // all is as before, or the chip does not answer
    const vtr::phy::link_status link = **news;
    card.set_link(link);
    const int now = static_cast<int>(loop.now().ns / 1'000'000'000);
    if (link.up)
      std::printf("%2d s: the cable is in, %u Mbit/s\n", now, link.mbps);
    else
      std::printf("%2d s: the cable is out\n", now);
  }
}
```

Here is a program through such a day. Then a frame cannot be sent, 300 frames come at once
while the program does something else, and at last there is an older controller:

<!-- output: examples/cadence_faults.out -->
```text
 1 s: the cable is in, 1000 Mbit/s
 4 s: the cable is out
 8 s: the cable is in, 1000 Mbit/s
frames that did not go out: 1
300 frames while nobody looks: 44 are lost
does not start: another or an older controller is at this address, or none
```

- **Frames wait for you, up to 256.** What comes after that is lost, as on any network.
- **A frame that could not be sent takes the others with it** that were waiting to leave.
  Nothing throws. `card.stats()` counts them, in `tx_dropped` or `tx_errors`, so look at
  both. The next frame goes out as if nothing had been. When the controller does not even
  stop after that, each later call throws.
- **A cable that is out stops nothing.** `receive` goes on waiting, and `try_transmit`
  takes frames. They are lost, and nothing counts them.
- **`watch_cable` ends before `card.shutdown()`.** After that nobody can ask the PHY, and
  the program would stop with a message.

## Testing your program

`sim_gem` is the model. `chip.deliver(frame)` is a frame that arrives, as bytes, and
`chip.sent` is what the controller has sent, oldest first; the bench's machines take the
frames from there. To let one arrive at a certain moment, write a task that sleeps and then
delivers it, and give it to `when_any` beside yours, as `hands` in
[`cadence_faults.cpp`](examples/cadence_faults.cpp) does. `chip.set_cable(false)` pulls the
cable, `true` puts it back, and `chip.opts().tx_fail_bits` makes the next frame fail. The
model fills `chip.sent` without a cable, too. `chip.violations` lists each rule of the controller that the driver
broke, and stays empty unless you change the driver. The clock of the bench is only a
number, so the ten seconds that `connect` waits for a cable take no time.

With QEMU, `-M xlnx-zcu102 -netdev user,id=n0 -net nic,netdev=n0` gives the board's first
controller a small network with a router at 10.0.2.2.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

It carries this repository's web application on QEMU's board. It has one queue each way,
and lets the processor compute every checksum.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `using memory = vtr::aarch64::identity_dma; // the controller sees the processor's caches`
  breaks 4: on a real chip that is not so by itself, and the driver does not compile for a
  controller that does not see them. Wanted: `noncoherent_dma` here, with the rings in
  memory that is not cached.
- `card.set_link(*link); // the controller has to send at that speed` breaks 1: the
  program carries the speed from the PHY to the controller, and the clock is not done at
  all. Wanted: `co_await card.link_up(stop)`.
- `return "a ring's size or the clock is not possible";` breaks 2: the errors of `init`
  have names and no text. Wanted: `describe(started.error())`.
- `for (int c = port.get(); c >= 0; c = port.get()) {` breaks 1: a program asks the serial
  port again and again. Wanted: `co_await port.read_line(line)`.
- `#include "../tests/sim_gem.hpp" // the model: only a bench needs it` breaks 5: the
  model is in the library's own tests, where a program outside this repository cannot
  include it. Wanted: `#include <vtr/cadence/testing/sim_gem.hpp>`.
- Held by the release check: `vtr/cadence/gem.hpp gem_config`, `tests/gem_test.cpp`.
