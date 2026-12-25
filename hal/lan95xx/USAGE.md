# lan95xx: the network socket of a Raspberry Pi 3B, without Linux

You have written a program that runs on a Raspberry Pi 3B by itself, and it has to reach
the network. The Pi's network socket is not a part of its processor: behind it is a USB
device, the LAN9514, which speaks a language of its own. This is a driver for it. You hand
it frames, and it gives you the ones that arrive. On top you use frames yourself, or put a
[network stack](../../libraries/net/netstack/README.md) there and have addresses and
sockets.

When the chip fails, it is started again without your doing anything, and your tasks go on
where they were waiting. And you can pull that cable at your PC, in a test, on a model of
the Pi's network socket.

That is for a program that has the Pi to itself. Linux's driver, `smsc95xx`, has met
millions of these chips. Without Linux, [Circle](https://github.com/rsta2/circle) and
U-Boot have drivers for it that run on real Pis.

Where it works today:

| your board | |
| --- | --- |
| our model of the chip | yes: that is where it was written and tested |
| a real Raspberry Pi 3B | not tried; nothing of it has met a real chip |
| QEMU's Raspberry Pi 3 | no: it has no network chip; [`usb`](../../libraries/platform/usb/USAGE.md) knows the adapter that QEMU offers instead |
| a Raspberry Pi 3B+ | no: it has a LAN7800, another language |
| a Raspberry Pi 1 B+ or a first 2 B | the same chip, but nothing here starts on their 32-bit processors; a 2 B v1.2 has 64 bits and was not tried |
| a USB adapter with a LAN9500 | behind a hub, on a board without such a chip of its own, it should work, and was not tried; without a hub the second half of this page does not fit. Most adapters have an address of their own |

**The model and the driver come from one reading of the chip's manual.** Where that was
wrong, both are. So expect the first real Pi to find something, and start with `print`
lines around it.

## A first program

A small Pi that never sleeps wakes the big PC in the morning. A PC that is off, but
plugged in, still listens for one special frame, when its firmware settings allow it
("Wake on LAN"). Then the Pi says how long it took. Here the Pi and the PC are models:

<!-- example: examples/lan95xx_first.cpp -->
```cpp
// Wakes a PC over the network. Here the Raspberry Pi and the PC are models.
#include "pi_bench.hpp"
#include "wake.hpp"

#include <cstdio>

namespace {

vtr::task<void> morning(bench& on, vtr::io::mac_address who) {
  const auto start = on.loop.now();
  if (co_await wake(on.socket, on.buffers, on.loop, who))
    std::printf("it is awake, after %d s\n",
                static_cast<int>((on.loop.now() - start).ns / 1'000'000'000));
  else
    std::puts("it does not wake up");
}

} // namespace

int main() {
  static bench on;
  on.socket.card.use_address({{0xb8, 0x27, 0xeb, 0x12, 0x34, 0x56}}); // the Pi's own

  on.run(morning(on, on.pc.address));
  on.run(morning(on, {{0x02, 0, 0, 0, 0, 0x99}})); // no such PC
}
```

<!-- output: examples/lan95xx_first.out -->
```text
it is awake, after 4 s
it does not wake up
```

`bench`, from [`pi_bench.hpp`](examples/pi_bench.hpp), has a model of the Pi's USB, the
chip on its hub, a PC with the address `02:00:00:00:00:4d` that needs three seconds to
start, and a loop on which time is simulated. The rest is the same on a real board. First,
the way to the chip:

<!-- example: examples/wake.hpp#socket -->
```cpp
// The network socket of a Pi 3B: a chip on the hub that is on the board's one USB port.
template <class Host>
struct network_socket {
  using executor = vtr::exec::executor;
  using pool = vtr::buffer_pool;
  using card_type = vtr::lan95xx::device<Host, executor>;
  using path_type = vtr::usb::cdc::hub_path<Host, executor, pool, vtr::lan95xx::function_finder>;

  card_type card;                                                         // sends and receives
  path_type path;                                                         // finds it on the hub
  vtr::usb::cdc::supervisor<card_type, path_type, executor, pool> keeper; // starts it, again too

  network_socket(Host& usb, executor& loop, pool& buffers)
      : card(usb, loop), path(usb, loop, buffers), keeper(card, path, loop, buffers) {}
};
```

- **`card` is the driver.** It sends and receives.
- **`path` finds the chip.** The Pi has one USB port, on it is a hub, and on the hub are
  the network chip and the four sockets. `function_finder` says which device to take.
- **`keeper` starts the chip, and starts it again** when it was lost. It works as long as
  its `run` runs.
- **The Pi's own address is not in the chip.** The Pi's firmware knows it, and
  `use_address` gives it to the card, before the card starts. Without one it does not
  start.

Then the program itself:

<!-- example: examples/wake.hpp#wake -->
```cpp
// The frame that wakes a PC: to everybody, six bytes of 0xff and sixteen times its own address.
template <class Card>
void call(Card& card, vtr::buffer_pool& buffers, const vtr::io::mac_address& who) {
  namespace ethernet = vtr::ethernet;
  constexpr auto everybody = vtr::io::mac_address::broadcast();
  constexpr std::uint16_t wake_up = 0x0842;
  vtr::lease frame = buffers.try_acquire();
  if (frame.empty())
    return; // the next call has better luck
  const std::span<std::byte> bytes = frame.append(ethernet::header_size + 17 * 6);
  ethernet::write(bytes, {everybody, card.mac(), wake_up});
  std::byte* place = &bytes[ethernet::header_size];
  ethernet::store_mac(place, everybody);
  for (int i = 0; i < 16; ++i)
    ethernet::store_mac(place += 6, who);
  (void)card.try_transmit(std::move(frame));
}

// Calls once a second, until `stop`.
template <class Card>
vtr::task<void> keep_calling(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                             vtr::io::mac_address who, vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    try {
      if (card.link_up())
        call(card, buffers, who);
    } catch (const vtr::failure&) { // the chip is gone: the keeper brings it back
    }
    (void)co_await loop.sleep_for(vtr::time::seconds(1), stop);
  }
}

// Waits for a frame from `who`, until `stop`.
template <class Card>
vtr::task<void> hear(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                     vtr::io::mac_address who, vtr::io::cancel_token stop, bool& awake) {
  while (!stop.requested()) {
    try {
      const auto got = co_await card.receive(buffers.try_acquire(), stop);
      if (got.status && vtr::ethernet::load_mac(&got.buffer.bytes()[6]) == who) {
        awake = true;
        co_return;
      }
      continue;
    } catch (const vtr::failure&) { // the chip is gone, or not up yet
    }
    (void)co_await loop.sleep_for(vtr::time::milliseconds(100), stop);
  }
}

inline vtr::task<void> pause(vtr::exec::executor& loop, vtr::time::duration time,
                             vtr::io::cancel_token stop) {
  (void)co_await loop.sleep_for(time, stop);
}

// Whether `who` is awake within a minute. It must not be running before: any frame counts.
template <class Socket>
vtr::task<bool> wake(Socket& socket, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                     vtr::io::mac_address who) {
  // Start the chip afresh: a frame may wait in it since the last call, and would count.
  (void)co_await socket.card.detach({});
  bool awake = false;
  vtr::io::cancel_source stop; // the first task that ends stops the others
  const auto until = stop.token();
  co_await vtr::exec::when_any(stop, socket.keeper.run(until), socket.card.run(until),
                               keep_calling(socket.card, buffers, loop, who, until),
                               hear(socket.card, buffers, loop, who, until, awake),
                               pause(loop, vtr::time::seconds(60), until));
  co_return awake;
}
```

- **Two tasks belong to the card,** `keeper.run` and `card.run`. The second one notices
  when the cable comes and goes. Without it `link_up()` stays false on a real board, and
  this program never calls.
- **`when_any` runs all five until one ends.** It then asks the others to end, through
  `stop`, and waits until they have. So the program ends when a frame has come, or after
  the minute. A hub that does not answer can add five seconds.
- **To send or receive allocates nothing,** but each task has its frame on the heap. While
  all is quiet, the card's two hold about 1,600 and 400 bytes with Clang 20, and 1,700 and
  630 with GCC 14. While the chip starts, `keeper` awaits `card.start()`, whose frame
  alone has 3,808 and 1,248. `wake` itself has 2,592 and 288, and your three tasks at most
  544 and 776 each.
- **While the chip is gone, `receive` and `try_transmit` throw** a `vtr::failure`. That is
  so before the first start, too. Wait a little and try again, as `hear` does: the wait is
  needed, because a `receive` on a chip that is gone fails at once.
- **You give `receive` an empty buffer, and get a full one.** The buffer is a
  `vtr::lease`: whoever holds it owns the memory, and it goes back to its pool when you
  drop it. It needs `card.receive_room()` bytes, 2048 on a Pi once the chip has started.
  An empty or a smaller one throws `invalid_argument`. When `got.status` is false, `stop`
  has ended the wait.
- **A frame that arrives while nobody is in `receive` waits in the chip,** which has room
  for about 20 KB. When that is full, new ones are lost and nobody counts them. A restart
  loses all that wait.
- **`try_transmit` returns at once.** The frame leaves in the background, and you hear no
  more of it. Up to 16 may wait in line; one of exactly 504 or 1016 bytes takes two
  places. When there is no place it says `no_buffer_space`, and the frame is gone. The
  buffer needs 8 bytes more than the frame.
- **The card hears what is sent to it, to everybody or to any group,** but not what other
  machines say to each other. A PC that starts asks for an address with a frame to
  everybody, and that is what `hear` waits for.
- **The PC has to be ready for it.** Its system must have left the network card armed when
  it went off, and it must be on the same network, by cable. An old one may need more than
  a minute, and some PCs send a frame now and then while they are off.

You link `vtr::lan95xx`, `vtr::usb`, `vtr::ethernet`, `vtr::executor` and `vtr::pools`,
and for the bench `vtr::simulation`.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## On the real board

<!-- example: examples/lan95xx_pi.cpp#pi -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;
using ram = vtr::aarch64::noncoherent_memory; // the controller does not see the caches
using dma = vtr::machine::linear_dma_domain<ram>;
using usb_host = vtr::dwc2::host<vtr::dwc2::splits<registers>, dma>;

struct no_sleep { // the loop asks again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> morning(network_socket<usb_host>& socket, vtr::buffer_pool& buffers,
                        vtr::exec::executor& loop, vtr::io::mac_address who, bool& awake) {
  awake = co_await wake(socket, buffers, loop, who);
}

// Call it once.
bool wake_from_pi(vtr::io::mac_address who) {
  constexpr std::uint64_t ram_on_the_bus = 0xc000'0000; // where devices find address 0
  alignas(64) static std::uint32_t words[16];
  static pi::firmware<registers, ram> firmware(registers(0x3f00'b880), words, ram_on_the_bus);
  if (!firmware.set_power_domain(pi::power_device::usb_hcd, true))
    vtr::aarch64::print("USB: the firmware does not say that it has power\n"); // it may have
  const auto own = firmware.mac_address();
  if (!own) {
    vtr::aarch64::print("the firmware does not say the Pi's own address\n");
    return false;
  }

  static dma memory(dma::window{vtr::phys_addr{0}, vtr::dma_addr{ram_on_the_bus}, 1u << 30});
  static usb_host host;
  if (!host.init(registers(0x3f98'0000), memory)) {
    vtr::aarch64::print("the USB controller does not start\n");
    return false;
  }

  static vtr::aarch64::counter_clock clock;
  static vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  static vtr::paged_buffer_pool<> buffers{2048};
  static network_socket<usb_host> socket(host, loop, buffers);
  socket.card.use_address({*own});

  no_sleep idle;
  bool awake = false;
  vtr::exec::run(loop, morning(socket, buffers, loop, who, awake), idle, host);
  return awake;
}
```

This compiles, and has run nowhere: QEMU's Pi has no such chip. Its USB part is the one of
[`dwc2`'s guide](../dwc2/USAGE.md#put-it-on-a-raspberry-pi-3b), which QEMU runs, and
which explains the power, the two views of the memory and the loop that never sleeps.

- **`own` comes from the Pi's firmware.** Every Pi has another. On a 3B it normally begins
  with `b8:27:eb`, but do not test for that.
- **Your start-up** has mapped the memory from `0x3f00'0000` on as device memory, turned
  the caches on, called `vtr::aarch64::init_counter()`, and has memory for coroutines,
  exceptions and a console. [`aarch64-kernel`](../../platforms/aarch64-kernel/README.md)
  is one.
- Link `vtr::dwc2`, `vtr::bcm2835` and `vtr::aarch64` too.
- The other sockets are on the same hub, and `path` owns the hub. A program that wants a
  keyboard as well has to look after the hub itself, as in
  [`dwc2`'s guide](../dwc2/USAGE.md#read-a-keyboard-in-any-socket).

For addresses and sockets, `net::attach_device` and `net::receive_loop` take this card, as
[`virtio`'s guide](../virtio/USAGE.md#get-on-the-network) shows them with another.

## When it goes wrong

Somebody pulls the cable out and puts it back, and then the chip fails for a second. The
program needs no line for it, because `keeper` starts the chip again. When you want to
tell somebody, ask the card now and then. Only one task may ask: each change is told once.
On a real board it begins with "back", when the cable is noticed:

<!-- example: examples/lan95xx_faults.cpp#watch -->
```cpp
// Four times a second: has the cable or the chip come or gone?
vtr::task<void> tell_changes(bench& on, vtr::io::cancel_token stop) {
  while (co_await on.loop.sleep_for(vtr::time::milliseconds(250), stop))
    while (const auto now_up = on.socket.card.link_changed())
      std::printf("%2d s: the network is %s\n", seconds_now(on), *now_up ? "back" : "gone");
}
```

After a minute without an answer, it is good to know whether the network was there at all:

<!-- example: examples/lan95xx_faults.cpp#why -->
```cpp
// After `wake` found nobody: was it the network's fault?
void tell_why(bench& on) {
  const auto& card = on.socket.card;
  if (!card.ready())
    std::printf("the chip does not start: %s\n", to_string(on.socket.keeper.last_error()).data());
  else if (!card.link_up())
    std::puts("no cable, or nothing at its other end");
}
```

Here is such a morning, with an old PC that needs twelve seconds. In the second one nobody
has given the chip its address:

<!-- output: examples/lan95xx_faults.out -->
```text
 3 s: the network is gone
 6 s: the network is back
 8 s: the network is gone
10 s: the network is back
13 s: it is awake
the chip was started 2 times
60 s: it does not wake up
the chip does not start: invalid argument
```

- **`invalid argument`, with this program's pool, means no usable address:** call
  `use_address`. `not connected` means that the chip was not reached: no power, another
  chip (a 3B+), or it failed when it was asked for its name. `canceled` means that the
  keeper was still trying when it was stopped.
- **`card.run` handles the cable, and `keeper` the chip.** A cable that is pulled does not
  make `receive` throw, which goes on waiting. `link_up()` says so about 0.1 s later.
- **`keeper.stats().recoveries` counts each start,** the first one too. Each start resets
  the whole USB port, and with it what is plugged into the Pi's other sockets.
- **A frame that is sent while the cable is out is lost,** and nobody tells you. So
  `keep_calling` asks `link_up()` first, and calls again a second later.
- **When a frame got stuck half-way,** after two seconds, the chip is started again. It
  may still be waiting for the rest, and would take the next frame for that.
  `card.stats().tx_cut` counts these. When the chip took nothing of a frame, the frame is
  given up, `tx_timeouts` counts it, and the chip is not started again.
- **To end for good,** stop `keeper.run` and `card.run` and wait until both have ended.
  Then `co_await card.detach({})`, while the USB host still runs. It waits at most a
  second, and says `timed_out` if the controller has not let go. What was still being sent
  is lost. Destroy the card before the pool: it keeps one buffer.

## Testing your program

Tell the bench what will happen, and then run your program. This is from the morning
above; `on` is a `static bench`:

<!-- example: examples/lan95xx_faults.cpp#script -->
```cpp
on.pc.starts_in = seconds(12); // an old one
on.world.after(seconds(3), [] { on.chip.set_cable(false); });
on.world.after(seconds(6), [] { on.chip.set_cable(true); });
on.world.after(seconds(8), [] { on.hub.unplug(1); }); // the chip vanishes
on.world.after(seconds(9), [] { on.hub.plug(1, &on.chip); });
on.run(bad_morning(on));
```

- `on.world.after` takes a time from now. The minute that `wake` waits takes no time.
- **What you push onto `on.chip.to_host` arrives:** a `std::vector<std::byte>` with a plain
  Ethernet frame, without the checksum at its end.
- **What the card has sent is in `on.pc.heard`.** The bench's PC says nothing until it is
  called.
- The model carries frames while its cable is out, too, and keeps all that wait. A real
  chip does neither.
- `on.chip.violations` lists the mistakes that the model knows. It stays empty unless you
  change the driver.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

It carries 100 Mbit/s at most, as the chip does, one frame at a time, and the processor
computes every checksum. The first frame from a real Pi 3B is what is missing most.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `using path_type = vtr::usb::cdc::hub_path<Host, executor, pool, vtr::lan95xx::function_finder>;`
  breaks 1: a card, a path and a keeper, with ten types between them, before the first
  frame. Wanted: `pi::network_socket socket(usb, time);`. An adapter that is not behind a
  hub has no such path at all.
- `co_await vtr::exec::when_any(stop, socket.keeper.run(until), socket.card.run(until),`
  breaks 1: the program runs the driver's two tasks. Wanted: `socket.run(until)`.
- `socket.card.use_address({*own});` breaks 1: the program asks the firmware for the
  address and hands it on. Wanted: the socket above does it.
- `struct no_sleep { // the loop asks again and again` breaks 4: the interrupt of the USB
  controller is the program's to carry. Wanted: the interrupt in `dwc2`'s `init`.
- `#include "../tests/sim_lan95xx.hpp" // the model: only a bench needs it` breaks 5: the
  model is in the driver's own tests, where a program outside this repository cannot
  include it. Wanted: `#include <vtr/lan95xx/testing/sim_lan95xx.hpp>`.
