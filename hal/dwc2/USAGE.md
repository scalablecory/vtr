# dwc2: the USB sockets of a Raspberry Pi 3, without Linux

You have written a program that runs on a Raspberry Pi 3 by itself, and now somebody has
to type into it. The keyboard is a USB device, and the chip's USB controller does nothing
until a driver has reset it, set up its queues and told it where to put each answer. This
is that driver. It is for the controller that chip makers license from Synopsys, DWC2, and
that is in every Raspberry Pi up to the 3 and in the Zeros.
[`usb`](../../libraries/platform/usb/USAGE.md) knows the keyboards, sticks and network
adapters on top.

Your program meets a device in a few lines, one `co_await` after the other, and goes on
with its other work while the device thinks. And you can plug in, type and pull out at
your PC, in a test, on a model of the Pi's controller and hub.

That is for a program that has the Pi to itself. Linux has all of this, tried on millions
of boards. Without Linux, [Circle](https://github.com/rsta2/circle) has a driver for this
controller that has met real Pis for years.

Where it works today:

| your board | |
| --- | --- |
| QEMU's Raspberry Pi 3 (`raspi3b`) | yes: tests boot it with keyboards, sticks, hubs and a network adapter |
| a real Raspberry Pi 3B | not tried; a keyboard there needs a part that only our own model has run |
| a real Raspberry Pi 3A+ or Zero 2 W | not tried; one socket and no hub, so less to go wrong |
| a Raspberry Pi 1, Zero or first 2 | the same controller, but nothing here starts on their 32-bit processors |
| a Raspberry Pi 4 or 5 | its big sockets are [another controller's](../xhci/USAGE.md) |
| the Pi as a device, plugged into a PC | no |

**It has not met real hardware yet.**

## A first program

A Pi 3B has four sockets and a network chip, but its controller has one port. A hub on the
board sits between them: port 1 of the hub is the network chip, and 2 to 5 are the
sockets. This says what is plugged in, on a model of such a board, without the chip:

<!-- example: examples/dwc2_first.cpp -->
```cpp
// What is plugged into this Raspberry Pi 3B? Here the board is a model.
#include "pi_bench.hpp"
#include "usb_list.hpp"

#include <cstdarg>
#include <cstdio>

namespace {

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

vtr::task<void> look(bench& on) {
  vtr::usb::hub_device hub(on.host, on.executor, on.memory);
  vtr::usb::device board;
  if (const auto started = co_await start_hub(hub, board); !started) {
    print("the board's hub: %s\n", text(started.error()));
    co_return;
  }
  (void)co_await list_sockets(hub, &print);
}

} // namespace

int main() {
  static bench on;
  vtr::usb::testing::keyboard_model keyboard(vtr::usb::speed::low);
  vtr::usb::testing::storage_model stick;
  on.hub.plug(3, &keyboard);
  on.hub.plug(4, &stick);
  if (!on.start()) {
    std::puts("the controller does not start");
    return 1;
  }
  on.run(look(on));
}
```

<!-- output: examples/dwc2_first.out -->
```text
socket 3: 0627:0001, a keyboard
socket 4: 46f4:0001, a stick or a disk
```

What it calls is a file of its own, and is the same on a board:

<!-- example: examples/usb_list.hpp#list -->
```cpp
using print_function = void (*)(const char*, ...);

inline const char* text(vtr::io::error e) { return to_string(e).data(); } // ends in a zero

inline const char* kind_of(std::span<const std::byte> configuration) {
  if (vtr::usb::hid::find_keyboard(configuration))
    return "a keyboard";
  if (vtr::usb::msc::find_storage(configuration))
    return "a stick or a disk";
  return "something else";
}

// Tells of each device on `hub`, which has started. False: the hub was lost meanwhile.
template <class Hub>
vtr::task<bool> list_sockets(Hub& hub, print_function print) {
  vtr::lease scratch = hub.acquire();
  for (std::uint8_t socket = 1; socket <= hub.ports(); ++socket) {
    vtr::usb::device device;
    const auto address = static_cast<std::uint8_t>(socket + 1); // the hub has 1
    auto met = co_await hub.enumerate_port(socket, address, scratch, device, {});
    if (!hub.host().port().enabled) {
      print("the hub is gone\n");
      co_return false;
    }
    if (!met && met.error() == vtr::io::error::not_connected)
      continue; // nothing is plugged in
    if (met) {
      const auto read =
          co_await vtr::usb::read_configuration(hub.host(), hub.timers(), device, 0, scratch, {});
      if (!read)
        met = std::unexpected(read.error());
    }
    if (met)
      print("socket %u: %04x:%04x, %s\n", socket, device.descriptor.vendor,
            device.descriptor.product, kind_of(scratch.bytes()));
    else
      print("socket %u: %s\n", socket, text(met.error()));
  }
  co_return true;
}

// Gives the hub on the board its address and starts it. `board` stays where it is while the hub
// is used.
template <class Hub>
vtr::task<vtr::io::result<void>> start_hub(Hub& hub, vtr::usb::device& board) {
  const auto speed = co_await vtr::usb::reset_root_port(hub.host(), hub.timers(), {});
  if (!speed)
    co_return std::unexpected(speed.error());
  vtr::lease scratch = hub.acquire();
  const auto met =
      co_await vtr::usb::enumerate(hub.host(), hub.timers(), *speed, 1, scratch, board, {});
  scratch.reset();
  if (!met)
    co_return met;
  co_return co_await hub.start(board, {});
}
```

- **`start_hub`** resets the controller's port, gives the hub there address 1, and starts
  it: the hub gives its sockets power, and has a moment until the devices are awake.
- **`list_sockets`** goes from socket to socket, once: a device that wakes up later is not
  in the list. `enumerate_port` gives the device its address. No two devices may have the
  same one.
- **Which functions take what:** what looks for a device takes the hub, and what then
  talks to it takes `hub.host()`, the controller. A program that uses the device
  afterwards keeps its `vtr::usb::device`, one for each.
- **The controller's driver allocates nothing, and has no coroutines. `usb`'s calls are
  coroutines:** their frames come from the heap, and go back when the call is done. The
  largest here, `enumerate_port`'s, has 2,536 bytes with Clang 20. GCC 14 makes more and
  smaller ones, of 816 bytes at most.
- `not_connected` from a socket means that it is empty, or that the hub itself is lost.
  `hub.host().port()`, the controller's own port, tells the two apart.
- `scratch` is memory from the pool. When there is no more, it is empty, and the call that
  gets it says `invalid_argument`.
- A keyboard with sockets of its own is a hub with a keyboard behind it. The list calls it
  "something else", and nothing here looks behind a second hub.

`bench`, from [`pi_bench.hpp`](examples/pi_bench.hpp), is the board: the controller, its
hub, and simulated time. Link `vtr::dwc2`, `vtr::executor` and `vtr::pools`, and for the
bench `vtr::simulation`.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a Raspberry Pi 3B

<!-- example: examples/dwc2_pi.cpp#pi -->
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

vtr::task<void> look(usb_host& host, vtr::exec::executor& time, bool& good) {
  static vtr::paged_buffer_pool<> memory{2048};
  vtr::usb::hub_device hub(host, time, memory);
  vtr::usb::device board;
  const auto started = co_await start_hub(hub, board);
  if (!started) {
    vtr::aarch64::print("the board's hub: %s\n", text(started.error()));
    co_return;
  }
  good = co_await list_sockets(hub, &vtr::aarch64::print);
}

bool list_usb_of_pi() {
  constexpr std::uint64_t ram_on_the_bus = 0xc000'0000; // where devices find address 0
  alignas(64) static std::uint32_t words[16];
  // The program's only one: a second one could take a late answer to this one for its own.
  static pi::firmware<registers, ram> firmware(registers(0x3f00'b880), words, ram_on_the_bus);
  if (!firmware.set_power_domain(pi::power_device::usb_hcd, true))
    vtr::aarch64::print("USB: the firmware does not say that it has power\n"); // it may have

  static dma memory(dma::window{vtr::phys_addr{0}, vtr::dma_addr{ram_on_the_bus}, 1u << 30});
  static usb_host host;
  if (const auto started = host.init(registers(0x3f98'0000), memory); !started) {
    vtr::aarch64::print("USB: %s\n", why(started.error()));
    return false;
  }

  static vtr::aarch64::counter_clock clock;
  static vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  no_sleep idle;
  bool good = false;
  vtr::exec::run(executor, look(host, executor, good), idle, host);
  return good;
}
```

A test boots this on QEMU's Pi, with a hub, a keyboard and a stick:

<!-- expected: ../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_usb_qemu -->
```text
socket 3: 0627:0001, a keyboard
socket 4: 46f4:0001, a stick or a disk
```

On a real board the network chip comes first, as "something else" in "socket 1".

- **`splits` is what a Pi 3B needs.** Its hub runs at high speed, and most keyboards do
  not. A controller has to ask such a hub for each of their packets in two steps, and
  `dwc2::splits` around the registers adds that. Without it `enumerate_port` returns
  `unsupported` for every slow device. QEMU's hub is slow itself and needs no steps, so
  only our model has run them.
- **The firmware has the switch.** The controller may have no power until
  `set_power_domain` asks for it, and `init` then finds no controller. `firmware` stays the
  program's only one: when it gets no answer in time, one may still come, into `words`.
- **The controller does not see the processor's caches,** which `noncoherent_memory` takes
  care of. It finds the memory at another address than the processor does, too: that is
  `ram_on_the_bus`.
- `host` is 35 KB large and the controller writes into it, so it is `static`.
- **The loop never sleeps here.** The controller has an interrupt. A program that sleeps
  gives `host` to `exec::run` all the same, which starts each request, and has a task that
  waits for the interrupt, calls `host.poll()` and turns the interrupt on again, as
  [this one](../../platforms/aarch64-kernel/demo/usb_demo.cpp) does. With a slow device
  behind the hub it may come 8,000 times a second.

The function wants a start-up that has mapped the memory from `0x3f00'0000` on as device
memory, turned the caches on, called `vtr::aarch64::init_counter()`, and has memory for
coroutines, exceptions and a console. Without the counter no time passes, and the program
hangs. [`aarch64-kernel`](../../platforms/aarch64-kernel/README.md) is one, and
[calls it](../../platforms/aarch64-kernel/demo/guides_usb_demo.cpp). Link `vtr::bcm2835`
and `vtr::aarch64` too.

On a 3A+ or a Zero 2 W no hub is between. With a keyboard in the socket `start_hub`
returns `unsupported`, and with nothing in it, after two seconds, `not_connected`.
[`usb`'s guide](../../libraries/platform/usb/USAGE.md) has the program for one socket.
With a hub of your own in it, this one works there too.

On another maker's chip with this controller, give `init` a third argument, often
`vtr::dwc2::bits::gahbcfg_hbstlen_incr4`. Without it the setting is the Pi's. The part
that drives the wires has to be like the Pi's, or set up before. Version 4 of the
controller is refused, as `no_device`.

## Read a keyboard in any socket

`usb::hub_watcher`, from `<vtr/usb/hub_watch.hpp>`, looks at the hub for you, and tells an
object of yours what comes and goes. This one reads the first keyboard:

<!-- example: examples/dwc2_keys.cpp#sink -->
```cpp
using vtr::time::milliseconds;

// Takes the first keyboard that comes, and prints what is typed on it. The controller writes into
// `keys` by itself: make one that is never destroyed.
template <class Hub>
struct keyboard_socket {
  using keyboard = vtr::usb::hid::keyboard<typename Hub::host_type, typename Hub::timer_type>;

  Hub& hub;
  vtr::exec::task_scope tasks{hub.timers()};
  vtr::usb::device device{};
  std::optional<keyboard> keys{};
  std::uint8_t used = 0; // the socket, 0 for none
  std::optional<vtr::io::cancel_source> gone{};

  // Something is in a socket. True: it is taken, and disconnected() will say when it goes.
  vtr::task<bool> connected(std::uint8_t socket, vtr::io::cancel_token stop) {
    if (used != 0)
      co_return false;
    vtr::lease scratch = hub.acquire();
    const auto address = static_cast<std::uint8_t>(socket + 1); // the hub has 1
    const auto met = co_await hub.enumerate_port(socket, address, scratch, device, stop);
    if (!met)
      co_return refuse(socket, text(met.error()));
    const auto read =
        co_await vtr::usb::read_configuration(hub.host(), hub.timers(), device, 0, scratch, stop);
    if (!read)
      co_return refuse(socket, text(read.error()));
    const auto found = vtr::usb::hid::find_keyboard(scratch.bytes());
    if (!found)
      co_return refuse(socket, "no keyboard");
    keys.emplace(hub.host(), hub.timers());
    const auto ready = co_await keys->start(device, *found, std::move(scratch), stop);
    if (!ready)
      co_return refuse(socket, text(ready.error()));
    gone.emplace();
    if (!tasks.spawn(use(gone->token())))
      co_return refuse(socket, "no memory");
    used = socket;
    std::printf("socket %u: a keyboard\n", socket);
    co_return true;
  }

  // It was pulled out. When this ends, nothing uses `device` or `keys`.
  vtr::task<void> disconnected(std::uint8_t socket) {
    if (used == 0 || socket != used)
      co_return;
    gone->request_cancel();
    co_await tasks.join();
    used = 0;
    std::printf("socket %u: gone\n", socket);
  }

  static bool refuse(std::uint8_t socket, const char* because) {
    std::printf("socket %u: %s\n", socket, because);
    return false;
  }

  vtr::task<void> use(vtr::io::cancel_token until) {
    while (!until.requested()) {
      try {
        co_await vtr::when_all(keys->run(until), show(until));
      } catch (const vtr::out_of_space&) {
        std::puts("no memory to read the keyboard"); // and again in a second
      }
      co_await hub.timers().sleep_for(milliseconds(1000), until);
    }
  }

  vtr::task<void> show(vtr::io::cancel_token until) {
    while (!until.requested()) {
      while (const auto key = keys->next())
        if (key->pressed && key->ascii != 0)
          std::printf("%c\n", key->ascii);
      co_await hub.timers().sleep_for(milliseconds(10), until);
    }
  }
};
```

The watcher gets the hub and the object:

<!-- example: examples/dwc2_keys.cpp#watch -->
```cpp
vtr::task<void> watch(bench& on, vtr::io::cancel_token stop) {
  static vtr::usb::hub_device hub(on.host, on.executor, on.memory);
  static vtr::usb::device board;
  if (const auto started = co_await start_hub(hub, board); !started) {
    std::printf("the board's hub: %s\n", text(started.error()));
    co_return;
  }
  static keyboard_socket<decltype(hub)> socket{hub};
  static vtr::usb::hub_watcher watcher(hub, socket);
  const auto end = co_await watcher.run(stop);
  if (!stop.requested())
    std::printf("the board's hub: %s\n", text(end));
  co_await socket.disconnected(socket.used); // `stop` leaves the keyboard in use
}
```

Somebody types an h, moves the keyboard to another socket, with a stick in between, and
types an i:

<!-- example: examples/dwc2_keys.cpp#bench -->
```cpp
vtr::io::cancel_source stop;
on.hub.plug(2, &keyboard);
on.world.after(milliseconds(1000), [&] { keyboard.type(0x0b); }); // h
on.world.after(milliseconds(1500), [&] { on.hub.unplug(2); });
on.world.after(milliseconds(2000), [&] { on.hub.plug(3, &stick); });
on.world.after(milliseconds(3000), [&] { on.hub.plug(5, &keyboard); });
on.world.after(milliseconds(4000), [&] { keyboard.type(0x0c); }); // i
on.world.after(milliseconds(5000), [&] { stop.request_cancel(); });
on.run(watch(on, stop.token()));
```

<!-- output: examples/dwc2_keys.out -->
```text
socket 2: a keyboard
h
socket 2: gone
socket 3: no keyboard
socket 5: a keyboard
i
socket 5: gone
```

- **`connected` returns true for a device that it keeps,** also when it only lists it. Only
  then does `disconnected` come for it. One object may keep the devices of several sockets.
- **After false, also after an error, the socket is off** until its device is pulled out and
  something is plugged in, the same one or another. So this object does not notice a second
  keyboard when the first one goes.
- **On a real Pi 3B `connected` hears of port 1 too,** and false turns the network chip
  off. A program that wants the network returns true there, and starts
  [`lan95xx`](../lan95xx/README.md) on it.
- **`disconnected` has to wait until nothing uses the device.** `keys->run` does not end
  by itself when the keyboard goes: `gone` ends it. An object that has nothing running on
  its device has nothing to wait for.
- The watcher calls one function at a time. While `connected` meets a slow device, seconds
  may pass until `disconnected` tells of another.
- A device that is pulled out during `connected` ends its requests with an error: return
  false, and no `disconnected` comes.
- **`run` ends when `stop` is requested, or when the controller's port loses the hub.** On
  a Pi 3B the hub is soldered on, so that means trouble on the board. Begin again with
  `start_hub`. `stop` calls no `disconnected`, so `watch` does it.
- A hub that stays silent or refuses its requests does not end `run`, which tries again.
  `watcher.stats().port_errors` counts these.

[`usb`'s guide](../../libraries/platform/usb/USAGE.md) says more about keys, and reads and
writes sticks. Its functions take this controller, and a device that `enumerate_port` has
met.

## When it goes wrong

`init` says why the controller does not start:

<!-- example: examples/why.hpp#why -->
```cpp
inline const char* why(vtr::dwc2::init_error error) {
  switch (error) {
  case vtr::dwc2::init_error::no_device:
    return "no controller that this driver knows is at this address, or it has no power";
  case vtr::dwc2::init_error::unsupported:
    return "a controller that cannot fetch data from memory";
  case vtr::dwc2::init_error::reset_timeout:
    return "it does not come out of its reset";
  case vtr::dwc2::init_error::mode_timeout:
    return "it does not become a host";
  case vtr::dwc2::init_error::no_memory:
    return "it cannot reach the driver's memory";
  }
  return "";
}
```

This has memory that the controller cannot reach, then a stick that says "not yet" to
everything, one whose answers do not arrive, and at last a hub that is lost, first while
the program looks at its sockets, and then before it starts:

<!-- example: examples/dwc2_faults.cpp#faults -->
```cpp
const auto start = [] {
  const auto started = on.start();
  std::puts(started ? "started" : why(started.error()));
};
on.memory_access.capacity = 0; // memory that it cannot reach
start();
on.memory_access.capacity = -1;
start();

testing::breaking<testing::storage_model> busy; // takes an address, then only says "not yet"
busy.how = testing::breaks::silent;
busy.at = 2;
testing::breaking<testing::storage_model> broken; // its answers do not arrive
broken.how = testing::breaks::error;
testing::keyboard_model keyboard(vtr::usb::speed::low);
on.hub.plug(2, &busy);
on.hub.plug(3, &broken);
on.hub.plug(4, &keyboard);
on.run(look(on));

on.world.after(vtr::time::milliseconds(1000), [&] { on.chip.detach(); }); // the hub itself
on.run(look(on));
on.run(look(on));
```

<!-- output: examples/dwc2_faults.out -->
```text
it cannot reach the driver's memory
started
socket 2: timed out
socket 3: I/O failure
socket 4: 0627:0001, a keyboard
the hub is gone
the board's hub: not connected
```

- **A device that says "not yet" costs 5 seconds,** and ends in `timed_out`. One that says
  nothing at all fails at once, with `io_failure`, or behind a fast hub with
  `unsupported`.
- **The next device works,** with one exception. A fast hub may keep a packet for a slow
  device that failed, and then refuse every slow device. `host.split_counts().uncleared`
  counts those packets. `start_hub` resets the hub, after which each device has to be met
  again.
- **A device that is pulled out ends its requests** with `not_connected` when it was on
  the controller's own port. Behind a hub the controller does not see that: its requests
  fail one by one, until the watcher tells you.
- After `host.shutdown()` every request ends with `closed`. Then `host.init` may start it
  again, and each device has to be met again.
  When `start_hub` goes on saying `not_connected` after a short circuit in a socket, do
  this first.
- **A canceled request waits for the controller to let go of the memory,** without a time
  limit, and so does `stop` while a request runs. A controller that never does keeps the
  request. It is the one place here that a broken chip can hold up a program for good.
- With slow devices behind the hub the loop has to come round more often than every 250
  µs. `host.split_counts().late` counts the packets that came too late: a key may be
  missing, or stay down.

`host.stats()` counts the requests that failed on the wire, and
`host.split_counts().retries` the packets that were tried again.

## Testing your program

`on.hub.plug(3, &keyboard)` and `on.hub.unplug(3)` are somebody's hand, and with
`on.world.after` they come in the middle of a program. Its times are
`vtr::time::milliseconds`, and `on.run` returns when the program ends, whether they came or
not. `on.hub.plug` is for the board's hub; for a board without one, give `on.chip.attach`
the device. The models of a keyboard, a stick, a network adapter and of devices that break
are `usb`'s. A program may have several of each, and plug one in again after it was pulled
out. `keyboard.type(0x0b)` presses the key with that number, an h.

`on.chip.violations` lists each rule of the controller that the driver broke, and
`on.memory_access.mismatched` counts memory given back wrongly. There should be none of either.
`on.chip.tt` makes the hub slow, busy or forgetful with slow devices.

With QEMU, `-M raspi3b -device usb-hub,port=1 -device usb-kbd,port=1.3` has a keyboard in
the third socket.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

Everything that `usb` can drive works on QEMU's Pi, and slow devices behind a fast hub
work on our model of one. The first keyboard on a real Pi 3B is what is missing most.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `co_await vtr::usb::enumerate(hub.host(), hub.timers(), *speed, 1, scratch, board, {});`
  breaks 1: four calls come before the first socket. Wanted:
  `const auto hub = co_await usb::start_hub(host, time);`.
- `const auto address = static_cast<std::uint8_t>(socket + 1); // the hub has 1` breaks 1:
  the program gives out the addresses. Wanted: `hub.meet(socket)`, which takes a free one.
- `vtr::task<bool> connected(std::uint8_t socket, vtr::io::cancel_token stop) {` breaks 1:
  fifty lines around a keyboard. Wanted: `usb::keyboards keys(hub)` that reads every
  keyboard there is.
- `if (!firmware.set_power_domain(pi::power_device::usb_hcd, true))` breaks 1: power, bus
  addresses and caches are the board's, and every program writes them again. Wanted:
  `pi::usb_port port(clock)`.
- `struct no_sleep { // the loop asks again and again` breaks 4: the controller's
  interrupt is the program's to carry to `poll`. Wanted: the interrupt in `init`.
- `#include "../tests/sim_dwc2.hpp" // the model: only a bench needs it` breaks 5: the
  model is in the driver's own tests, where a program outside this repository cannot
  include it. Wanted: `#include <vtr/dwc2/testing/sim_dwc2.hpp>`.
- "Isochronous transfers, high-bandwidth endpoints" breaks 4: headsets and cameras do not
  work. Wanted: isochronous transfers.
