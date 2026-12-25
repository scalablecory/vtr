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
| QEMU's Raspberry Pi 3 | no: it has no network chip. [`raspberry-pi`](../raspberry-pi/USAGE.md#get-on-the-network) runs the same program there with the USB adapter that QEMU offers instead |
| a Raspberry Pi 3B+ | no: it has a LAN7800, another language |
| a Raspberry Pi 1 B+ or a first 2 B | the same chip, but nothing here starts on their 32-bit processors; a 2 B v1.2 has 64 bits and was not tried |
| a USB adapter with a LAN9500 | behind a hub it should work, and was not tried: see ["On another board"](#on-another-board). Most adapters have an address of their own |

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

vtr::task<void> wake_one(bench& on, vtr::io::mac_address who) {
  const auto start = on.time.now();
  if (co_await wake(on.network, on.buffers, on.time, who))
    std::printf("it is awake, after %d s\n",
                static_cast<int>((on.time.now() - start).ns / 1'000'000'000));
  else
    std::puts("it does not wake up");
}

vtr::task<void> morning(bench& on) {
  co_await wake_one(on, on.pc.address);
  co_await wake_one(on, {{0x02, 0, 0, 0, 0, 0x99}}); // no such PC
}

} // namespace

int main() {
  bench on;
  on.run(morning(on));
}
```

<!-- output: examples/lan95xx_first.out -->
```text
it is awake, after 4 s
it does not wake up
```

`bench`, from [`pi_bench.hpp`](examples/pi_bench.hpp), has a model of the Pi's USB, the
chip on its hub, a PC with the address `02:00:00:00:00:4d` that needs three seconds to
start, and a loop on which time is simulated. Its `network` is a `pi::network_socket`,
from [`raspberry-pi`](../raspberry-pi/USAGE.md): this driver, with all that a Pi's network
socket needs around it. The rest is the same on a real board.

The chip is on the Pi's USB hub, beside the four sockets. `sockets` watches the hub and
gives the chip to `network`, which starts it, and starts it again when it was lost. Both
do so while their `run` runs:

<!-- example: examples/wake.hpp#beside -->
```cpp
// Runs `work`, and beside it the Pi's USB sockets with the network socket on them.
vtr::task<void> with_network(auto& usb, auto& network, vtr::exec::executor& time,
                             vtr::buffer_pool& buffers, vtr::task<void> work) {
  vtr::usb::sockets sockets(usb, time, buffers, network); // finds the chip
  vtr::io::cancel_source done;                            // the work has ended: so do the others
  co_await vtr::exec::when_any(done, sockets.run(done.token()), network.run(done.token()),
                               std::move(work));
}
```

When the work has ended, the two are asked to end as well. `sockets.run` runs once in a
program, so all that needs the network belongs in `work`.

Then the program itself:

<!-- example: examples/wake.hpp#wake -->
```cpp
// The frame that wakes a PC: to everybody, six bytes of 0xff and sixteen times its own address.
void call(auto& network, vtr::buffer_pool& buffers, const vtr::io::mac_address& who) {
  namespace ethernet = vtr::ethernet;
  constexpr auto everybody = vtr::io::mac_address::broadcast();
  constexpr std::uint16_t wake_up = 0x0842;
  vtr::lease frame = buffers.try_acquire();
  if (frame.empty())
    return; // the next call has better luck
  const std::span<std::byte> bytes = frame.append(ethernet::header_size + 17 * 6);
  ethernet::write(bytes, {everybody, network.mac(), wake_up});
  std::byte* place = &bytes[ethernet::header_size];
  ethernet::store_mac(place, everybody);
  for (int i = 0; i < 16; ++i)
    ethernet::store_mac(place += 6, who);
  (void)network.try_transmit(std::move(frame));
}

struct attempt {
  bool called = false, awake = false;
};

// Calls once a second, until `stop`.
vtr::task<void> keep_calling(auto& network, vtr::buffer_pool& buffers, vtr::exec::executor& time,
                             vtr::io::mac_address who, vtr::io::cancel_token stop, attempt& now) {
  // What has waited in the chip since the last time is heard now, and does not count.
  (void)co_await time.sleep_for(vtr::time::milliseconds(100), stop);
  while (!stop.requested()) {
    try {
      if (network.link_up()) {
        call(network, buffers, who);
        now.called = true;
      }
    } catch (const vtr::failure&) { // the chip is gone: network.run() brings it back
    }
    (void)co_await time.sleep_for(vtr::time::seconds(1), stop);
  }
}

// Waits for a frame from `who`, until `stop`.
vtr::task<void> hear(auto& network, vtr::buffer_pool& buffers, vtr::exec::executor& time,
                     vtr::io::mac_address who, vtr::io::cancel_token stop, attempt& now) {
  while (!stop.requested()) {
    try {
      const auto got = co_await network.receive(buffers.try_acquire(), stop);
      if (got.status && now.called && vtr::ethernet::load_mac(&got.buffer.bytes()[6]) == who) {
        now.awake = true;
        co_return;
      }
      continue;
    } catch (const vtr::failure&) { // the chip is gone, or not up yet
    }
    (void)co_await time.sleep_for(vtr::time::milliseconds(100), stop);
  }
}

inline vtr::task<void> pause(vtr::exec::executor& time, vtr::time::duration how_long,
                             vtr::io::cancel_token stop) {
  (void)co_await time.sleep_for(how_long, stop);
}

// Whether `who` is awake within a minute. It must not be running before: any frame counts.
vtr::task<bool> wake(auto& network, vtr::buffer_pool& buffers, vtr::exec::executor& time,
                     vtr::io::mac_address who) {
  attempt now;
  vtr::io::cancel_source over; // the first task that ends stops the others
  const auto stop = over.token();
  co_await vtr::exec::when_any(over, keep_calling(network, buffers, time, who, stop, now),
                               hear(network, buffers, time, who, stop, now),
                               pause(time, vtr::time::seconds(60), stop));
  co_return now.awake;
}
```

- **`when_any` runs its tasks until one ends.** It then asks the others to end, through
  `stop`, and waits until they have. So `wake` ends when a frame has come, or after the
  minute.
- **To send or receive allocates nothing,** but each task has its frame on the heap.
- **While the chip is gone, `receive` and `try_transmit` throw** a `vtr::failure`. That is
  so before the first start, too. Wait a little and try again, as `hear` does: the wait is
  needed, because a `receive` on a chip that is gone fails at once.
- **You give `receive` an empty buffer, and get a full one.** The buffer is a
  `vtr::lease`: whoever holds it owns the memory, and it goes back to its pool when you
  drop it. It needs 2048 bytes on a Pi (`network.facts().receive_room()`). An empty or a
  smaller one throws `invalid_argument`. When `got.status` is false, `stop` has ended the
  wait.
- **A frame that arrives while nobody is in `receive` waits in the chip,** which has room
  for about 20 KB. When that is full, new ones are lost and nobody counts them. A restart
  loses all that wait.
- **`try_transmit` returns at once.** The frame leaves in the background, and you hear no
  more of it. Up to 16 may wait in line; one of exactly 504 or 1016 bytes takes two
  places. When there is no place it says `no_buffer_space`, and the frame is gone. The
  buffer needs 8 bytes more than the frame.
- **The chip hears what is sent to it, to everybody or to any group,** but not what other
  machines say to each other. A PC that starts asks for an address with a frame to
  everybody, and that is what `hear` waits for.
- **The PC has to be ready for it.** Its system must have left the network card armed when
  it went off, and it must be on the same network, by cable. An old one may need more than
  a minute, and some PCs send a frame now and then while they are off.

You link `vtr::raspberry-pi`, `vtr::ethernet`, `vtr::executor` and `vtr::pools`, and for
the bench `vtr::simulation`. This library and `usb` come along with the first.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## On the real board

<!-- example: examples/lan95xx_pi.cpp#pi -->
```cpp
namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

vtr::task<void> morning(auto& network, vtr::buffer_pool& buffers, vtr::exec::executor& time,
                        vtr::io::mac_address who, bool& awake) {
  awake = co_await wake(network, buffers, time, who);
}

// The start-up has bound pi::usb_interrupt to line 0 of `interrupts`.
bool wake_from_pi(vtr::exec::executor& time, hw::idle_source& idle, interrupt_source& interrupts,
                  vtr::io::mac_address who) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  static pi::usb_port usb(board);
  static vtr::paged_buffer_pool<> buffers{2048};
  static pi::network_socket network(usb, board, time, buffers);
  try {
    usb.start();     // the firmware switches it on
    network.start(); // and knows the Pi's own address
  } catch (const vtr::failure& e) {
    hw::print("the Pi: %s\n", e.what());
    return false;
  }
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  bool awake = false;
  vtr::exec::run(
      time, with_network(usb, network, time, buffers, morning(network, buffers, time, who, awake)),
      idle, interrupts, usb_line);
  usb.shutdown(); // or it goes on writing into the buffers
  return awake;
}
```

This compiles, and has run nowhere: QEMU's Pi has no such chip. The same objects run on
QEMU with a USB adapter in its place, `pi::ecm_adapter`, which shows nothing about this
driver: see [`raspberry-pi`'s guide](../raspberry-pi/USAGE.md#get-on-the-network). That
guide also says [what your start-up has to do
before](../raspberry-pi/USAGE.md#put-it-on-the-pi).

- **`network.start()` asks the Pi's firmware for the address.** Every Pi has another. On a
  3B it normally begins with `b8:27:eb`, but do not test for that.
- **The other sockets are on the same hub.** For a keyboard or a stick, give its part to
  `vtr::usb::sockets` beside `network`, as that guide does.
- Link `vtr::aarch64` too.

For addresses and sockets, `net::attach_device` and `net::receive_loop` take `network`:
that guide's program has an address by DHCP, and asks a web server.

### On another board

`pi::network_socket` is for a Pi. An adapter with this chip on another board needs the
parts it is made of: `vtr::lan95xx::device` over any USB host controller, and to find and
start it `vtr::usb::cdc::hub_path` with `vtr::lan95xx::function_finder`, and
`vtr::usb::cdc::supervisor`. They are in [`usb`](../../libraries/platform/usb/README.md),
and need the hub for themselves. An adapter without a hub has no such path.

## When it goes wrong

Somebody pulls the cable out and puts it back, and then the chip fails for a second. The
program needs no line for it, because `network.run` starts the chip again. When you want
to tell somebody, wait for a change. Only one task may: each change is told once. On a
real board it begins with "there", when the cable is noticed:

<!-- example: examples/lan95xx_faults.cpp#watch -->
```cpp
// Tells when the cable or the chip has come or gone.
vtr::task<void> tell_changes(bench& on, vtr::io::cancel_token stop) {
  while (const auto up = co_await vtr::io::link_change(on.network, on.time, stop))
    std::printf("%2d s: the network is %s\n", seconds_now(on), *up ? "there" : "gone");
}
```

After a minute without an answer, it is good to know whether the network was there at all:

<!-- example: examples/lan95xx_faults.cpp#why -->
```cpp
// After `wake` found nobody: was it the network's fault?
void tell_why(auto& network) {
  if (!network.running())
    std::printf("the network chip does not run: %s\n", to_string(network.last_failure()).data());
  else if (!network.link_up())
    std::puts("no cable, or nothing at its other end");
}
```

Here is such a morning, with an old PC that needs twelve seconds. In the second one the Pi
is a 3B+, which has another chip:

<!-- output: examples/lan95xx_faults.out -->
```text
 3 s: the network is gone
 6 s: the network is there
 8 s: the network is gone
 9 s: the network is there
13 s: it is awake
the chip was started 2 times
60 s: it does not wake up
the network chip does not run: not connected
```

- **`not connected` means that nobody found the chip:** no power, or another chip (a 3B+).
  `invalid argument`, with this program's pool, means that it has no usable address: was
  `network.start()` called?
- **A cable that is pulled is no failure.** `receive` does not throw, and goes on waiting.
  `link_up()` says so about 0.1 s later.
- **`network.stats()` counts each start** and each that failed. After three failures in a
  row the chip's place on the hub is reset (`resets`). What is plugged into the Pi's other
  sockets does not notice any of it.
- **A frame that is sent while the cable is out is lost,** and nobody tells you. So
  `keep_calling` asks `link_up()` first, and calls again a second later.
- **When a frame got stuck half-way,** after two seconds, the chip is started again. It
  may still be waiting for the rest, and would take the next frame for that.
  `network.facts().stats().tx_cut` counts these. When the chip took nothing of a frame,
  the frame is given up, `tx_timeouts` counts it, and the chip is not started again.
- **To end for good,** stop the tasks, as `with_network` does, and then call
  `usb.shutdown()`. What was still being sent is lost.

## Testing your program

Tell the bench what will happen, and then run your program. This is from the morning
above; `on` is a `bench`:

<!-- example: examples/lan95xx_faults.cpp#script -->
```cpp
on.pc.starts_in = seconds(12); // an old one
on.world.after(seconds(3), [&] { on.chip.set_cable(false); });
on.world.after(seconds(6), [&] { on.chip.set_cable(true); });
on.world.after(seconds(8), [&] { on.hub.unplug(1); }); // the chip vanishes
on.world.after(seconds(9), [&] { on.hub.plug(1, &on.chip); });
on.run(bad_morning(on));
```

- `on.world.after` takes a time from now. The minute that `wake` waits takes no time.
- **What you push onto `on.chip.to_host` arrives:** a `std::vector<std::byte>` with a
  plain Ethernet frame, without the checksum at its end.
- **What the Pi has sent is in `on.pc.heard`.** The bench's PC says nothing until it is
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

- `struct board_lines { // your start-up's: opens a line that its interrupt handler shut`
  breaks 1: each program repeats three lines about interrupts, and binds the numbers.
  Wanted: `pi::interrupts`, which does both.
- `co_await vtr::exec::when_any(done, sockets.run(done.token()), network.run(done.token()),`
  breaks 1: the program runs two tasks for its network, beside its own. Wanted: one that
  the USB port's sockets run for their takers.
