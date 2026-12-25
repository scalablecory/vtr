# usb: keyboards, sticks and network adapters without an operating system

Plug a keyboard into a PC and it types. On a board with no operating system, plugging it
in does nothing. Somebody has to reset the port, give the device an address, read what it
says about itself, and then speak the language of its kind, all under time limits, because
a device may stop answering or be pulled out at any moment.

This library is that somebody. The same tasks run on a simulated port, where a test can
pull the plug, and on a board's USB controller.

## A first program

This says what is plugged in:

<!-- example: examples/usb_first.cpp -->
```cpp
// Says what is plugged into a simulated USB port.
#include "usb_meet.hpp"

#include <array>
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

namespace usb = vtr::usb;

vtr::task<void> show(auto& host, vtr::exec::executor& time) {
  alignas(64) static std::array<std::byte, 4096> memory;
  static usb::device device;
  vtr::lease scratch = vtr::lease::borrow(memory);
  if (const auto met = co_await meet(host, time, device, scratch, {}); !met) {
    std::puts(met.error() == vtr::io::error::not_connected ? "nothing is plugged in"
                                                           : "it does not answer as it should");
    co_return;
  }
  const char* kind = usb::hid::find_keyboard(scratch.bytes())  ? "a keyboard"
                     : usb::msc::find_storage(scratch.bytes()) ? "a stick or a disk"
                                                               : "something else";
  std::printf("%04x:%04x is %s\n", device.descriptor.vendor, device.descriptor.product, kind);
}

int main() {
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  usb::testing::sim_host port;
  usb::testing::keyboard_model keyboard;

  vtr::exec::run(executor, show(port, executor), world, port);
  port.attach(&keyboard);
  vtr::exec::run(executor, show(port, executor), world, port);
}
```

<!-- output: examples/usb_first.out -->
```text
nothing is plugged in
0627:0001 is a keyboard
```

`meet` is what every device goes through first:

<!-- example: examples/usb_meet.hpp#meet -->
```cpp
// Waits up to two seconds for a device on the controller's own port, gives it address 1 and
// leaves in `scratch` what its first configuration offers. `device` and the memory of `scratch`
// stay where they are for as long as the device is used.
template <vtr::usb::host_controller Host>
vtr::task<vtr::io::result<void>> meet(Host& host, vtr::exec::executor& time,
                                      vtr::usb::device& device, vtr::lease& scratch,
                                      vtr::io::cancel_token stop) {
  const auto speed = co_await vtr::usb::reset_root_port(host, time, stop);
  if (!speed)
    co_return std::unexpected(speed.error());
  if (const auto known = co_await vtr::usb::enumerate(host, time, *speed, 1, scratch, device, stop);
      !known)
    co_return known;
  const auto read = co_await vtr::usb::read_configuration(host, time, device, 0, scratch, stop);
  if (!read)
    co_return std::unexpected(read.error());
  co_return vtr::io::result<void>{};
}
```

A device says about itself which kinds it can be, and `find_keyboard` and `find_storage`
look for theirs in what it said. Link `vtr::usb` and `vtr::executor`, and for the
simulated port `vtr::simulation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Any socket, and hubs

`meet` sees one device in the controller's own port. `usb::sockets` sees every device in
every socket, also behind hubs, as they come and go. It offers each one to the objects
that you give it. This one only wants to be told, since its `connected` returns nothing:

<!-- example: examples/usb_sockets.hpp#doorman -->
```cpp
struct doorman {
  void connected(vtr::usb::socket at, const vtr::usb::device& found,
                 std::span<const std::byte> configuration) {
    std::printf("%s in %s\n", vtr::usb::name_of(found, configuration), vtr::usb::text(at).c_str());
  }
  void disconnected(vtr::usb::socket at) {
    std::printf("nothing in %s\n", vtr::usb::text(at).c_str());
  }
  void failed(vtr::usb::socket at, vtr::io::error) {
    std::printf("the device in %s does not work\n", vtr::usb::text(at).c_str());
  }
};
```

`usb::stick` takes the first stick that comes, and the next when that one is gone:

<!-- example: examples/usb_sockets.hpp#together -->
```cpp
// The controller writes into these: make a `static` one.
template <class Host>
struct everything {
  vtr::paged_buffer_pool<> buffers{2048};
  doorman door;
  vtr::usb::stick<Host, vtr::exec::executor> stick;
  vtr::usb::sockets<Host, vtr::exec::executor, doorman, decltype(stick)> usb;

  everything(Host& host, vtr::exec::executor& time)
      : stick(host, time), usb(host, time, buffers, door, stick) {}

  vtr::task<void> run(vtr::exec::executor& time, vtr::io::cancel_source& stop) {
    co_await vtr::exec::when_any(stop, usb.run(stop.token()),
                                 keep_reading(stick, time, stop.token()));
  }
};
```

It is a block device like the one in [Read a stick](#read-a-stick). Each stick is a new
medium, so ask for it with `find_medium()` before the first request and after a failure:

<!-- example: examples/usb_sockets.hpp#reading -->
```cpp
// Reads whichever stick is plugged in, once a second.
template <class Stick>
vtr::task<void> keep_reading(Stick& stick, vtr::exec::executor& time, vtr::io::cancel_token stop) {
  alignas(64) static std::array<std::byte, 4096> memory;
  bool ready = false;
  while (co_await time.sleep_for(vtr::time::milliseconds(1000), stop)) {
    if (!ready) {
      const auto found = co_await stick.find_medium(stop);
      ready = found.has_value();
      if (ready)
        std::printf("reading the stick in %s\n", vtr::usb::text(stick.at()).c_str());
      continue;
    }
    try {
      const auto got = co_await stick.read_blocks(0, 1, vtr::lease::borrow(memory), stop);
      // got.buffer has the block, if got.status says so.
    } catch (const vtr::io_failure& failed) {
      std::printf("the stick: %s\n", failed.what());
      ready = false;
    }
  }
}
```

Here a hub has a keyboard and a stick, and after five seconds the stick is pulled out:

<!-- example: examples/usb_sockets.cpp#bench -->
```cpp
usb::testing::hub_model hub(4);
usb::testing::keyboard_model keyboard;
usb::testing::storage_model stick({.blocks = 65536});
hub.plug(1, &keyboard);
hub.plug(3, &stick);
port.attach(&hub);
vtr::io::cancel_source stop;
world.after(milliseconds(5000), [&] { hub.unplug(3); });
world.after(milliseconds(8000), [&] { stop.request_cancel(); });
vtr::exec::run(executor, all.run(executor, stop), world, port);
```

<!-- output: examples/usb_sockets.out -->
```text
a hub in socket 1
a keyboard in socket 1 of the hub in socket 1
a USB stick or disk in socket 3 of the hub in socket 1
reading the stick in socket 3 of the hub in socket 1
the stick: not connected
nothing in socket 3 of the hub in socket 1
```

**The first stick may be the wrong one**, for example the one that the PC was started
from. A third argument of `usb::stick` is a coroutine of yours that may read the stick and
says whether you meant it. `vtr/usb/stick.hpp` shows one.

- The numbers of the sockets are the controller's and the hubs'. No case has them printed
  on it, and a socket of USB 3 has two.
- `usb::sockets` has the controller to itself. Nothing else may call `meet` on it.
- A `usb::sockets` runs once. After a stop, make a new one.
- Each hub takes about 2 KB of coroutine frames and one buffer while it is plugged in.
- On a Raspberry Pi 3B the network is behind the same hub as the sockets, and our driver
  for it wants that hub to itself. So a program there has the sockets or the network, and
  not both.

## Read a keyboard that comes and goes

<!-- example: examples/usb_typing.hpp#typing -->
```cpp
// The controller writes into these, so make one that is never destroyed: a `static` one.
template <class Host>
struct keyboard_port {
  alignas(64) std::array<std::byte, 4096> memory{};
  vtr::usb::device device;
  std::optional<vtr::usb::hid::keyboard<Host, vtr::exec::executor>> keys;
};

// Gives `put` each character that is typed, until the keyboard is pulled out (not_connected) or
// `stop` is requested (canceled). `unsupported`: what is plugged in is no keyboard.
template <class Host>
vtr::task<vtr::io::error> typing(Host& host, vtr::exec::executor& time, keyboard_port<Host>& on,
                                 void (*put)(char), vtr::io::cancel_token stop) {
  vtr::lease scratch = vtr::lease::borrow(on.memory);
  if (const auto met = co_await meet(host, time, on.device, scratch, stop); !met)
    co_return met.error();
  const auto found = vtr::usb::hid::find_keyboard(scratch.bytes());
  if (!found)
    co_return vtr::io::error::unsupported;
  auto& keys = on.keys.emplace(host, time);
  if (const auto ready = co_await keys.start(on.device, *found, std::move(scratch), stop); !ready)
    co_return ready.error();

  vtr::io::cancel_source end;
  vtr::exec::task_scope reading(time);
  reading.spawn(keys.run(end.token()));
  while (host.port().enabled && !stop.requested()) {
    co_await time.sleep_for(vtr::time::milliseconds(10));
    while (const auto key = keys.next())
      if (key->pressed && key->ascii != 0)
        put(key->ascii);
  }
  end.request_cancel(); // run() does not end by itself, not even without a keyboard
  co_await reading.join();
  co_return stop.requested() ? vtr::io::error::canceled : vtr::io::error::not_connected;
}
```

This ends when the keyboard is pulled out, so the program runs it again and again:

<!-- example: examples/usb_typing.cpp#again -->
```cpp
template <class Host>
vtr::task<void> keep_typing(Host& host, vtr::exec::executor& time, keyboard_port<Host>& on,
                            vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    const auto why = co_await typing(host, time, on, [](char c) { std::printf("%c\n", c); }, stop);
    std::puts(say(why));
    co_await time.sleep_for(milliseconds(1000), stop); // and look again
  }
}
```

The characters are those of a US keyboard, and Enter is `'\n'`. `key->usage` is the number
of the key, for another layout or for keys that are no character, those of the number pad
among them. A key that is held down comes once, and Caps Lock is a key like any other:
repeating and shifting are your program's. `put` may request the stop. Keys that wait
already still come after it.

While somebody types, nothing is allocated. Each task that you or the library awaits takes
a frame from the heap: a few when a device is met, and one for `run`. Reading a stick
takes them for each request.

**The controller writes into the variables of `keyboard_port` by itself**, for as long as
the keyboard is used. A variable that ends too early is memory that somebody else owns by
then. That is why they are `static`.

## Read a stick

A stick becomes an `io::block_device`, which has numbered blocks and no files:

<!-- example: examples/usb_stick.cpp#stick -->
```cpp
// The controller writes into these: make a `static` one.
template <class Host>
struct stick_port {
  stick_port(Host& host, vtr::exec::executor& time) : disk(host, time) {}
  alignas(64) std::array<std::byte, 4096> memory{}; // a block has 512 to 4096 bytes
  usb::device device;
  usb::msc::disk<Host, vtr::exec::executor> disk;
};

template <class Host>
vtr::task<vtr::io::result<void>> open_stick(Host& host, vtr::exec::executor& time,
                                            stick_port<Host>& on, vtr::io::cancel_token stop) {
  vtr::lease scratch = vtr::lease::borrow(on.memory);
  if (const auto met = co_await meet(host, time, on.device, scratch, stop); !met)
    co_return std::unexpected(met.error());
  const auto found = usb::msc::find_storage(scratch.bytes());
  if (!found)
    co_return std::unexpected(vtr::io::error::unsupported);
  co_return co_await on.disk.start(on.device, *found, stop);
}

// Says what is in block 0: a stick that a PC can use ends it with 55 aa.
template <class Host>
vtr::task<void> look(stick_port<Host>& on) try {
  const auto shape = on.disk.geometry();
  const auto got = co_await on.disk.read_blocks(0, 1, vtr::lease::borrow(on.memory));
  if (!got.status) {
    std::puts("another request runs");
    co_return;
  }
  const auto block = got.buffer.bytes();
  const bool marked = block[510] == std::byte{0x55} && block[511] == std::byte{0xaa};
  std::printf("%u MiB, %s\n",
              static_cast<unsigned>(shape.block_count * shape.block_size / (1024 * 1024)),
              marked ? "with a partition table or a file system" : "empty");
} catch (const vtr::failure& failed) {
  std::printf("no answer: %s\n", failed.what());
}
```

For files there are [fat](../../storage/fat/README.md) and
[exfat](../../storage/exfat/README.md). They want a disk that returns its failures, so
give them `usb::msc::legacy::disk` from `vtr/usb/mass_storage_legacy.hpp` in place of
`usb::msc::disk`.

**Writing can lose data**, and four rules keep it:

- What was written after the last `disk.flush()` is gone when the stick is pulled out. A
  few sticks have no such command, and `flush()` returns well all the same;
  `disk.stats().sync_refused` counts that.
- When a flush throws, write again all that you wrote since the last good one, and then
  flush again. A second flush alone can succeed for data that is gone. The disk itself
  makes the next flush fail when the stick lost its power for a moment and says so, and
  once after you `start()` a stick while something was not flushed.
- Destroy the file system's volume before you `start()` another stick. Otherwise what the
  first one still had to write goes onto the second.
- A card that was exchanged in its reader can go unnoticed when the connection fails in
  that moment.

## Put it on a board

The same `typing`, on a Raspberry Pi 3A+ or Zero 2 W with no operating system:

<!-- example: examples/usb_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;
using ram = vtr::aarch64::noncoherent_memory; // the USB block does not see the caches
using dma = vtr::machine::linear_dma_domain<ram>;

struct no_sleep { // the loop asks again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> keep(vtr::task<vtr::io::error> work, vtr::io::error& out_end) {
  out_end = co_await std::move(work);
}

vtr::io::error typing_on_pi(void (*put)(char), vtr::io::cancel_token stop) {
  constexpr std::uint64_t ram_on_the_bus = 0xc000'0000; // where devices find address 0
  alignas(64) static std::uint32_t words[16];
  pi::firmware<registers, ram> firmware(registers(0x3f00'b880), words, ram_on_the_bus);
  if (!firmware.set_power_domain(pi::power_device::usb_hcd, true))
    return vtr::io::error::io_failure;

  static dma memory(dma::window{vtr::phys_addr{0}, vtr::dma_addr{ram_on_the_bus}, 1u << 30});
  static vtr::dwc2::host<registers, dma> port;
  if (!port.init(registers(0x3f98'0000), memory))
    return vtr::io::error::io_failure;

  static pi::system_clock<registers> clock{registers(0x3f00'3000)};
  static vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  static keyboard_port<vtr::dwc2::host<registers, dma>> on;
  no_sleep idle;
  auto end = vtr::io::error::io_failure;
  vtr::exec::run(executor, keep(typing(port, executor, on, put, stop), end), idle, port);
  return end;
}
```

QEMU has a model of the chip and of a keyboard, and a test types on it:

<!-- expected: ../../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_raspi3b_qemu -->
```text
guides: usb: vtr was typed
```

It has not run on a real Pi. Your start-up maps the memory from 0x3f00'0000 on as device
memory, turns the caches on, and calls this once, as [a
demo](../../../platforms/aarch64-kernel/demo/guides_pi_demo.cpp) does. Link `vtr::dwc2`,
`vtr::bcm2835` and `vtr::aarch64` too.

These two boards have one port with nothing in between. On the Zero 2 W it is the small
socket marked USB, and the keyboard needs an adapter (OTG). A Pi 3B has a hub on the
board, and so does many a keyboard. Then the port has a hub on it, and `typing` returns
`unsupported`. The way behind one is [`usb::sockets`](#any-socket-and-hubs), or
`usb::hub_device` by hand, and on this controller a slow device there also needs
`vtr/dwc2/splits.hpp`. [A
demo](../../../platforms/aarch64-kernel/demo/usb_demo.cpp) for the Pi 3B does both.

Other controllers are [hal/dwc2](../../../hal/dwc2/README.md)'s, on other chips, and
[hal/xhci](../../../hal/xhci/README.md), which PCs have. A network adapter is
`usb::cdc::ecm_device`, and `cdc::supervisor` brings it back after it was gone. On Linux
and Windows the system has the ports, and there is no way to them here.

## When it goes wrong

`meet` and the `start` functions return an `io::error`:

- `not_connected`: nothing is plugged in, or no longer. A card reader without a card says
  the same.
- `timed_out`: it is there, and one request had no answer for 5 seconds.
- `unsupported`: it is not of this kind, or refused a request.
- `io_failure`: it answers, and the answers make no sense or do not arrive whole.
- `message_too_long`: it says more about itself than `scratch` holds.
- `canceled`: its token was requested.

**A stick's reads and writes throw** instead, as those of every block device do.
`failed.what()` says why, and `failed.code()` is for the program. Here the stick is pulled
out, and then a reader comes without its card:

<!-- example: examples/usb_stick.cpp#faults -->
```cpp
port.detach(); // pulled out
run(look(on));
stick.medium = false; // a card reader without a card
port.attach(&stick);
run(show(port, executor, on));
run(look(on));
```

<!-- output: examples/usb_stick.out -->
```text
ready
32 MiB, empty
32 MiB, with a partition table or a file system
no answer: not connected
no stick, or no card in it
no answer: not connected
```

A stick that hangs can hold a request for 30 seconds before it fails.

What no error tells you: that the keyboard is gone. `keys.run()` goes on waiting, so
`typing` looks at `host.port().enabled` itself. That is only right for a device in the
controller's own port, because behind a hub the port to look at is the hub's.

## Testing your program

The simulated port takes the models of a keyboard, a stick and others, and lets go of them
when the test says so:

<!-- example: examples/usb_typing.cpp#bench -->
```cpp
vtr::sim::world world;
vtr::sim::virtual_clock clock(world);
vtr::exec::executor executor{vtr::time::clock_ref(clock)};
static usb::testing::sim_host port;
static keyboard_port<usb::testing::sim_host> on;

usb::testing::keyboard_model keyboard;
usb::testing::storage_model stick;
port.attach(&keyboard);
world.after(milliseconds(500), [&] {
  keyboard.press(0x02, {0x0b}); // shift and H
  keyboard.type(0x0c);          // I
});
world.after(milliseconds(1000), [&] { port.detach(); });
world.after(milliseconds(2500), [&] { port.attach(&keyboard); });
world.after(milliseconds(3000), [&] { keyboard.type(0x1e); }); // 1
world.after(milliseconds(3500), [&] { port.attach(&stick); });
```

<!-- output: examples/usb_typing.out -->
```text
H
i
nothing is plugged in
1
nothing is plugged in
that is no keyboard
```

The model presses keys by their number: a to z are 0x04 to 0x1d, 1 to 9 and 0 are 0x1e to
0x27, and Enter is 0x28.

Five seconds pass in no time. `sim_host` can also fail the next transfers, and the stick's
model can stall, lie about its status and break off in the middle.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Once a device is ready, it is pleasant: characters come out of a queue, and a stick is a
block device. The way there is long, and each program walks it again.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const auto speed = co_await vtr::usb::reset_root_port(host, time, stop);` breaks 1:
  three calls with nine arguments come before the first line about a keyboard. Wanted:
  `const auto device = co_await usb::meet(host, time, stop);`.
- `while (host.port().enabled && !stop.requested()) {` breaks 4: the program has to notice
  by itself that the keyboard has gone. Wanted: `keys.run()` that returns `not_connected`.
- `while (const auto key = keys.next())` breaks 1: keys are polled every 10 ms. Wanted:
  `const auto key = co_await keys.pressed(stop);`.
- `alignas(64) std::array<std::byte, 4096> memory{};` breaks 4: the program has to know
  the size and the alignment. Wanted: a device that brings its own.
- `const char* say(vtr::io::error why) {` breaks 2: `not_connected` stands for an empty
  port and for a reader without a card. Wanted: an error for each.
- Held by the release check: `tests/hid_test.cpp`, `tests/recovery_test.cpp`.
