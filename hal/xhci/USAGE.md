# xhci: a computer's USB ports without an operating system

The USB sockets of a PC, and of many boards, belong to one chip that speaks xHCI. Start a
program there without an operating system, and that chip does nothing until somebody has
reset it, given it rings of memory to read its orders from, and told it about each device.
This driver does that, and then the keyboards, sticks and network adapters of
[usb](../../libraries/platform/usb/USAGE.md) work in its ports. On a computer that runs
Linux you have all of this already, and `lsusb` lists what is plugged in: use that. A UEFI
program that has not left its firmware can ask the firmware for a keyboard or a disk.

Where it works today:

| your machine | |
| --- | --- |
| QEMU, as a PC (`q35`) or 64-bit Arm (`virt`) | yes: tests boot both with a stick, a keyboard and a hub |
| a real PC | not tried |
| Raspberry Pi 4B and 5 | no: their USB chips do not see memory as the processor does |
| anything behind a USB 3 hub, at USB 3 speed | no; what the hub runs at USB 2 speed, yes |

**It has not met a real controller yet**, and has no workaround for the faults of any one
chip. U-Boot has both, and for the Pi 4 also
[the driver](https://github.com/u-boot/u-boot/blob/master/drivers/pci/pcie_brcmstb.c) for
the bus that its USB chip is on. Only our own model of a controller has tried what some
real ones need: memory of their own, 64-byte contexts, power switched port by port,
firmware that has to let go first, and turning off the port of a device that failed.

## A first program

This says what is plugged into each port:

<!-- example: examples/xhci_first.cpp -->
```cpp
// Says what is plugged into each port of a simulated xHCI controller.
#include "xhci_bench.hpp"
#include "xhci_ports.hpp"

#include <print>

int main() {
  static bench on;
  vtr::usb::testing::storage_model stick(
      {.speed = vtr::usb::speed::super, .bulk_packet = 1024, .blocks = 65536});
  vtr::usb::testing::keyboard_model keyboard;
  vtr::usb::testing::hub_model hub;
  on.chip.attach(1, &stick);
  on.chip.attach(5, &keyboard);
  on.chip.attach(8, &hub);

  if (!on.start()) {
    std::println("the controller does not start");
    return 1;
  }
  std::println("{} ports", on.controller.ports());
  vtr::lease scratch = vtr::lease::borrow(usb_memory);
  on.run(show_ports(on.controller, on.executor, scratch, [](const plugged_in& found) {
    std::println("port {}, USB {}: {:04x}:{:04x}, {}", found.port, found.usb_version, found.vendor,
                 found.product, found.kind);
  }));
}
```

<!-- output: examples/xhci_first.out -->
```text
8 ports
port 1, USB 3: 46f4:0001, a stick or a disk
port 5, USB 2: 0627:0001, a keyboard
port 8, USB 2: 0409:55aa, a hub
```

`bench` is a controller with eight ports and simulated time, from
[xhci_bench.hpp](examples/xhci_bench.hpp). `show_ports` is the program, and runs unchanged
on a board:

<!-- example: examples/xhci_ports.hpp#ports -->
```cpp
struct plugged_in {
  unsigned port, usb_version; // 2 or 3
  std::uint16_t vendor, product;
  std::string_view kind; // or why it did not say
};

inline std::string_view kind_of(const vtr::usb::device& device,
                                std::span<const std::byte> configuration) {
  if (device.descriptor.device_class == 9)
    return "a hub";
  if (vtr::usb::hid::find_keyboard(configuration))
    return "a keyboard";
  if (vtr::usb::msc::find_storage(configuration))
    return "a stick or a disk";
  return "something else";
}

// Tells `show` about each port with something in it. Afterwards `controller.ready()` says
// whether the controller still runs. A device that a port notices only after the 200 ms here
// is missing from the list, without a word.
template <class Controller>
vtr::task<void> show_ports(Controller& controller, vtr::exec::executor& time, vtr::lease& scratch,
                           void (*show)(const plugged_in&)) {
  co_await time.sleep_for(vtr::time::milliseconds(200));
  for (unsigned port = 1; port <= controller.ports(); ++port) {
    vtr::usb::device device;
    const auto met = co_await meet(controller, time, port, device, scratch);
    if (!met && met.error() == vtr::io::error::not_connected)
      continue;
    show({port, controller.port_major(port), device.descriptor.vendor, device.descriptor.product,
          met ? kind_of(device, scratch.bytes()) : to_string(met.error())});
  }
}
```

Each blue socket on a computer is two ports, one for USB 3 and one for USB 2, and the
device decides which of them it uses. For a device that is slow to appear, take [the
watcher](#notice-what-comes-and-goes), which keeps looking. Link `vtr::xhci` and
`vtr::executor`, and for the bench `vtr::simulation`.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a board

On a PCI bus the controller is a device like any other, and on a PC the firmware has given
it its address. This finds it, turns it on, and later runs the program on it:

<!-- example: examples/xhci_pc.cpp#pc -->
```cpp
namespace pci = vtr::pci;

// Turns the first USB controller on and returns where the firmware has put its registers.
std::optional<pci::bar> find_usb(vtr::x86_64::pci_config_access config) {
  std::optional<pci::bar> found;
  pci::enumerate(config, [&found](auto& device) {
    if (found || device.class_code() != 0x0c || device.subclass() != 0x03 ||
        device.read8(pci::reg::revision + 1) != 0x30) // serial bus, USB, xHCI
      return;
    const pci::bar registers = device.read_bar(0);
    if (!registers.present() || registers.base.value == 0)
      return; // the firmware has left it out
    device.set_command(pci::cmd::memory | pci::cmd::bus_master);
    found = registers;
  });
  return found;
}

bool show_usb(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&)) {
  return show_on<vtr::x86_64::identity_dma, vtr::x86_64::tsc_clock>(registers, size, show);
}
```

Many PCs have more than one USB controller: this takes the first, and the sockets of the
others stay dead. It is written for memory that the controller reaches directly, so the
firmware must not have left an IOMMU on in between.

On a board without such firmware the program gives out the addresses itself:

<!-- example: examples/xhci_board.cpp#find -->
```cpp
namespace pci = vtr::pci;

// Gives the PCI devices their addresses and turns the USB controller on. Returns where its
// registers are on the bus. `free` is the memory that the board has for devices.
std::optional<pci::resource> find_usb(pci::ecam_access config, const pci::resources& free) {
  static pci::topology<32> found;
  pci::assign(config, free, found);
  for (const pci::node& node : found) {
    if (node.class_code != 0x0c0330 || !node.complete()) // serial bus, USB, xHCI
      continue;
    pci::device(config, node.addr).set_command(pci::cmd::memory | pci::cmd::bus_master);
    return node.bar[0];
  }
  return std::nullopt;
}
```

Both return an address on the bus. Your start-up asks the board where the processor sees
it (`pci_bridge().to_phys(...)`), maps those registers as device memory, gives the page
heap its memory, and calls `show_usb`. The images that our tests boot do that, [on a
PC](../../platforms/x86_64-uefi/demo/guides_demo.cpp) and [on
Arm](../../platforms/aarch64-kernel/demo/guides_demo.cpp). What `show_usb` runs is the
same for both:

<!-- example: examples/xhci_board.hpp#show -->
```cpp
struct no_sleep { // the loop asks again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

// `registers` is where the image has mapped them, as device memory.
template <class Dma, class Clock>
bool show_on(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&)) {
  using bus = vtr::regs::mmio_bus<>;
  alignas(64) static std::array<std::byte, 4096> memory; // the controller writes here
  static Dma dma;                                        // how the controller sees memory
  static Clock clock;
  static vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  static vtr::xhci::host<bus, Dma> controller;

  if (!controller.init(bus(registers), size, dma, vtr::time::clock_ref(clock)))
    return false;
  vtr::lease scratch = vtr::lease::borrow(memory);
  no_sleep idle;
  vtr::exec::run(executor, show_ports(controller, executor, scratch, show), idle, controller);
  return controller.ready();
}
```

QEMU has such a controller. Tests boot these functions on its PC, `q35`, and on its Arm
machine, `virt`, with a stick, a keyboard and a hub, and both say:

<!-- expected: ../../platforms/x86_64-uefi/CMakeLists.txt#guides_qemu -->
```text
guides: usb: port 1, USB 3: 46f4:0001, a stick or a disk
guides: usb: port 6, USB 2: 0627:0001, a keyboard
guides: usb: port 8, USB 2: 0409:55aa, a hub
```

The memory for the controller comes from the page heap: 8 KiB when it starts, more if the
chip asks for some of its own, and 16 KiB for each device. The controller has to see
memory as the processor does. `identity_dma` says that it does, so take it only for such
a board; with `noncoherent_dma`, which is the true one for a Raspberry Pi 4B or 5, the
program does not compile. On the Pi 5 the USB chip is no PCI device of its own either: it
is a part of RP1, and `find_usb` does not find it.

This loop never sleeps. One that does wakes for the controller's interrupt and at
`controller.next_due()`, as [a demo](../../platforms/aarch64-kernel/demo/xhci_demo.cpp)
does.

## Notice what comes and goes

`usb::root_watcher` looks at the ports, asks each new device what it is, and tells an
object of yours, the sink. This one prints, and reads a stick meanwhile:

<!-- example: examples/xhci_watch.cpp#sink -->
```cpp
// Tells what comes and goes, and reads one stick until it is pulled out or a read fails.
struct ports_sink {
  bench::driver& controller;
  vtr::exec::executor& time;
  vtr::io::cancel_token stop;
  usb::msc::disk<bench::driver, vtr::exec::executor> disk{controller, time};
  vtr::exec::task_scope reader{time};
  usb::device stick{};
  usb::place where{};

  void connected(usb::place at, const usb::device& found,
                 std::span<const std::byte> configuration) {
    std::println("port {}: {:04x}:{:04x}", at.port, found.descriptor.vendor,
                 found.descriptor.product);
    const auto storage = usb::msc::find_storage(configuration);
    if (!storage || reader.live() != 0)
      return;
    stick = found;
    where = at;
    try {
      if (reader.spawn(read_on(*storage)))
        return;
    } catch (const vtr::out_of_space&) { // for the task itself
    }
    std::println("port {}: no memory to read it", at.port);
  }
  vtr::task<void> disconnected(usb::place at) {
    std::println("port {}: gone", at.port);
    if (at == where)
      co_await reader.join(); // from here on nothing uses `stick`
  }
  void failed(usb::place at, vtr::io::error why) {
    std::println("port {}: {}", at.port, to_string(why));
  }

  vtr::task<void> read_on(usb::msc::storage_function function) try {
    if (const auto ready = co_await disk.start(stick, function, stop); !ready) {
      std::println("the stick: {}", to_string(ready.error()));
      co_return;
    }
    vtr::lease block = vtr::lease::borrow(stick_memory);
    while (!stop.requested()) { // the first block, ten times a second
      block.clear();
      auto got = co_await disk.read_blocks(0, 1, std::move(block), stop);
      block = std::move(got.buffer);
      co_await time.sleep_for(milliseconds(100), stop);
    }
  } catch (const vtr::failure& lost) {
    std::println("the stick: {}", lost.what());
  }
};
```

Give the watcher, from `<vtr/usb/root_watch.hpp>`, the controller, the timers and the
sink. All three outlive it. `run` then watches until `stop`:

<!-- example: examples/xhci_watch.cpp#watch -->
```cpp
vtr::task<void> watch(bench& on, vtr::io::cancel_token stop) {
  static ports_sink sink{on.controller, on.executor, stop};
  static usb::root_watcher ports(on.controller, on.executor, sink);
  vtr::lease scratch = vtr::lease::borrow(usb_memory);
  co_await ports.run(scratch, stop);
  co_await sink.reader.join();
}
```

Here a keyboard is there from the start, a stick comes, and the keyboard goes. The plug of
the next one loses contact for 5 ms while the watcher resets its port. Then somebody pulls
the stick out, and plugs in something that never gets ready:

<!-- example: examples/xhci_watch.cpp#bench -->
```cpp
vtr::io::cancel_source stop;
on.chip.attach(5, &keyboard);
on.world.after(milliseconds(1000), [&] { on.chip.attach(6, &stick); });
on.world.after(milliseconds(2000), [&] { on.chip.detach(5); });
on.world.after(milliseconds(3000), [&] { on.chip.attach(5, &loose); });
on.world.after(milliseconds(3180), [&] { on.chip.detach(5); }); // the plug still moves
on.world.after(milliseconds(3185), [&] { on.chip.attach(5, &loose); });
on.world.after(milliseconds(4000), [&] { on.chip.detach(6); });
on.world.after(milliseconds(5000), [&] { on.chip.attach(7, &silent); });
on.world.after(milliseconds(15000), [&] { stop.request_cancel(); });
on.run(watch(on, stop.token()));
```

<!-- output: examples/xhci_watch.out -->
```text
port 5: 0627:0001
port 6: 46f4:0001
port 5: gone
port 5: 0627:0001
the stick: not connected
port 6: gone
port 7: timed out
```

The loose plug is reported once, when it sits. Of a device that leaves while it is being
asked the sink hears nothing. The stick's task may notice the loss before the watcher
does. The device in port 7 always says "not yet", and is given up after about 6 seconds:
its first try has 1 second, and the second has the 5 that USB allows for each answer.

- **`connected`** is a plain function: copy the device, start a task, return. The device
  has its address by then, and `configuration` is good until you return. Catch what your
  code throws there: it would come out of `run`, and the device is not told again.
- **`disconnected`** comes for a device that was `connected`: it is gone, its port went
  off, or the controller stopped. It gives you the port, so remember what was there.
  Requests to the device end by themselves, which is how `read_on` learns of it. Return
  when nothing uses the device any more, because the next one gets its address. This has
  to end: until then this `run` serves no other port, and `stop` waits too.
- **`failed`** comes once, after two tries, and then the device is asked nothing more
  until somebody pulls it out. `no_buffer_space` is the exception: there was no memory,
  address or slot free. It comes once too, but the watcher goes on trying a few times a
  second, so `connected` may still follow. The other reasons are
  [below](#when-it-goes-wrong).

This sink reads the first stick only, until it is pulled out or a read fails. A second
one that is plugged in meanwhile is printed and forgotten.

`stop` ends `run` at once, unless the controller is just giving a device its address,
which it may take up to 5 seconds for. The sink is not told. The next `run` goes on where
this one stopped: it does not tell of the connected devices again, so start your own tasks
again, with the new `stop`. If the controller itself stops, `run` ends after
`disconnected` for each device, and `controller.ready()` is false. Call `init` then, and
`run` again, with a new lease if `scratch` has come back empty.

One `run` asks one device at a time. A mute one holds up the next by its first second. Its
second try gives way as soon as there is something new at another port, and begins again
later. After three times it runs to its end, 5 seconds or more. Two `run`s at once serve
two ports, `vtr::when_all(ports.run(one, stop), ports.run(two, stop))`, with 4 KiB of
static memory for each as in `usb_memory`. A device that is mute from the start holds up
both all the same: until a device has its address, USB lets no other new one speak. If a
sink throws out of one `run`, the other goes on, and `when_all` tells you when both have
ended.

**A failed device exchanged within a tenth of a second goes unnoticed**, because the
watcher looks ten times a second. So does one that is exchanged while no `run` is on. One
that is in use may be exchanged as fast as you like: the driver knows that it lost it.

From here on the watcher gives out the addresses. What else asks for one, such as a
`usb::hub_device`, has to go through `ports.bus()`, which it takes in the controller's
place. `meet` and `show_ports` do not, so do not use them beside the watcher.

## Use one port

A program whose stick is there from the start needs no watcher. After `init` it waits, as
`show_ports` does, because a port sees its device only some time after it gets power.
`meet` then does what the watcher does inside, once:

<!-- example: examples/xhci_ports.hpp#meet -->
```cpp
// `canceled` without a `stop` is a device that did not answer within 5 seconds.
inline std::unexpected<vtr::io::error> failed(vtr::io::error why,
                                              const vtr::io::cancel_token& stop) {
  const bool silent = why == vtr::io::error::canceled && !stop.requested();
  return std::unexpected(silent ? vtr::io::error::timed_out : why);
}

// Resets a port, gives the device in it an address and reads into `scratch` what it can do.
// `not_connected`: the port is empty. A device that was in use there has to be started again.
template <class Controller>
vtr::task<vtr::io::result<void>> meet(Controller& controller, vtr::exec::executor& time,
                                      unsigned port, vtr::usb::device& device, vtr::lease& scratch,
                                      vtr::io::cancel_token stop = {}) {
  auto root = controller.root_port(port);
  const auto speed = co_await vtr::usb::reset_root_port(root, time, stop, vtr::time::duration{});
  if (!speed)
    co_return failed(speed.error(), stop);
  const auto address = static_cast<std::uint8_t>(port); // no two ports share one
  if (const auto known =
          co_await vtr::usb::enumerate(controller, time, *speed, address, scratch, device, stop);
      !known)
    co_return failed(known.error(), stop);
  const auto read =
      co_await vtr::usb::read_configuration(controller, time, device, 0, scratch, stop);
  if (!read)
    co_return failed(read.error(), stop);
  co_return vtr::io::result<void>{};
}
```

After `meet`, a device is `usb`'s business. This reads from a stick:

<!-- example: examples/xhci_stick.cpp#stick -->
```cpp
// `device` and `disk` stay where they are for as long as the stick is used, and nothing ever
// frees `memory`, because the controller writes into it: make all three `static`.
template <class Controller, class Disk>
vtr::task<void> read_stick(Controller& controller, vtr::exec::executor& time, unsigned port,
                           std::span<std::byte> memory, usb::device& device, Disk& disk) try {
  vtr::lease scratch = vtr::lease::borrow(memory);
  if (const auto met = co_await meet(controller, time, port, device, scratch); !met) {
    std::println("port {}: {}", port, to_string(met.error()));
    co_return;
  }
  const auto found = usb::msc::find_storage(scratch.bytes());
  if (!found) {
    std::println("port {}: that is no stick", port);
    co_return;
  }
  if (const auto ready = co_await disk.start(device, *found, {}); !ready) {
    std::println("port {}: {}", port, to_string(ready.error()));
    co_return;
  }
  const auto shape = disk.geometry();
  std::println("port {}: {} blocks of {} bytes", port, shape.block_count, shape.block_size);
  scratch.clear();
  const auto got = co_await disk.read_blocks(0, 1, std::move(scratch));
  if (got.status)
    std::println("port {}: the first byte is {:02x}", port,
                 std::to_integer<unsigned>(got.buffer.bytes()[0]));
} catch (const vtr::failure& failed) {
  std::println("port {}: {}", port, failed.what());
}
```

<!-- example: examples/xhci_stick.cpp#call -->
```cpp
static usb::device device;
static usb::msc::disk<bench::driver, vtr::exec::executor> disk(on.controller, on.executor);
for (const unsigned port : {1u, 2u, 5u})
  on.run(read_stick(on.controller, on.executor, port, usb_memory, device, disk));
```

Port 1 has a stick, port 2 nothing and port 5 a keyboard:

<!-- output: examples/xhci_stick.out -->
```text
port 1: 65536 blocks of 512 bytes
port 1: the first byte is eb
port 2: not connected
port 5: that is no stick
```

`disk` is in `<vtr/usb/mass_storage.hpp>`. One will do for one stick after another, also
after a stick that failed: `start` begins anew.

[usb's guide](../../libraries/platform/usb/USAGE.md) has the keyboard and the rules for
writing to a stick. Where a function there takes a `host` and asks for `host.port()`, give
it a port of this controller: `auto port = controller.root_port(5);`. The `meet` of that
guide gives every device address 1, which is right for one port. With several, each needs
an address of its own, as here. What is plugged into a hub is reached with
`usb::hub_device` on the watcher's `bus()`, or on a `usb::shared_bus` of your own, at USB
2 speed or less. A USB 3 hub is two hubs in one, and only its USB 2 half works here.
Keyboards and mice are on that half. Whether a USB 3 stick then moves over to it, nobody
has tried.

**The controller writes into the program's memory by itself**, until it has been stopped.
That is why the memory above is `static`. A request that has ended, well or not, has given
its memory back, so the next one can use it. `controller.shutdown()` stops the controller.
If it does not stop, then or after an error of its own, `controller.wedged()` is true. The
requests that were on their way come back without their memory, which stays the
controller's.

## When it goes wrong

`init` returns why the controller does not start:

<!-- example: examples/xhci_faults.cpp#why -->
```cpp
const char* why(vtr::xhci::init_error error) {
  switch (error) {
  case vtr::xhci::init_error::no_device:
    return "no xHCI controller at this address";
  case vtr::xhci::init_error::unsupported:
    return "a controller without 4 KiB pages";
  case vtr::xhci::init_error::reset_timeout:
    return "it does not come out of its reset";
  case vtr::xhci::init_error::halt_timeout:
    return "it does not stop, or does not start";
  case vtr::xhci::init_error::no_memory:
    return "no memory, or none that the controller can reach";
  }
  return "";
}
```

`no_device` is a wrong address, or a PCI device whose memory access is off. After
`halt_timeout`, try again later. A controller can also stop while the program runs, by an
error of its own or because it no longer takes orders, which is noticed after 5 seconds.
Then every request ends with `closed`, every port looks empty, and `controller.ready()` is
false. `init` starts it again, and each device has to be met again:

<!-- example: examples/xhci_faults.cpp#again -->
```cpp
const auto look = [] {
  vtr::lease scratch = vtr::lease::borrow(usb_memory);
  on.run(show_ports(on.controller, on.executor, scratch, [](const plugged_in& found) {
    std::println("port {}: {}", found.port, found.kind);
  }));
  if (!on.controller.ready())
    std::println("the controller has stopped");
};
look();
on.chip.host_error(); // it reports an error of its own
look();
start();
look();
```

After two starts that failed and one that did not, this prints:

<!-- output: examples/xhci_faults.out -->
```text
it does not come out of its reset
no memory, or none that the controller can reach
started
port 5: a keyboard
the controller has stopped
started
port 5: a keyboard
```

What `meet` returns, and the sink's `failed` hears:

- `timed_out`: the device is there, but always says "not yet".
- `unsupported`: it refuses a request.
- `io_failure`: it does not answer at all, its answers arrive broken or make no sense, or
  its port does not come on.
- `message_too_long`: it says more about itself than `scratch` holds, for which the
  watcher makes one try only, or it sends more than it was asked for.
- `not_connected`: it was lost, or the controller did not take it. From `meet` also: the
  port is empty, or the controller has stopped, so ask `controller.ready()`.
- `no_buffer_space`: no memory or no slot for one more device, or `scratch` is where the
  controller cannot reach.
- `canceled`, from `meet` alone: its `stop` was used.

A task that gets no memory for itself throws `vtr::out_of_space`, which is a
`vtr::failure`. The watcher catches its own and tries again.

**A broken device costs time, and the next one works.** Two old sticks and a keyboard:

<!-- example: examples/xhci_drawer.cpp#drawer -->
```cpp
// A stick that takes an address and then says nothing.
testing::breaking<testing::storage_model> silent;
silent.how = testing::breaks::silent;
silent.at = 2;
// One that refuses the first thing it is asked.
testing::breaking<testing::storage_model> refuses;
refuses.how = testing::breaks::stall;
testing::keyboard_model keyboard;
on.chip.attach(5, &silent);
on.chip.attach(6, &refuses);
on.chip.attach(7, &keyboard);
```

The program is `show_ports` again, with a stopwatch:

<!-- output: examples/xhci_drawer.out -->
```text
port 5: timed out
port 6: unsupported
port 7: a keyboard
5687 ms in all
```

`breaking` is in `<vtr/usb/testing/next_port.hpp>`, and `at` counts the requests from 0,
which it is unless you set it. The silent stick took 5 of those seconds, and the ports
after it waited, because `show_ports` meets one device at a time. Keep that in code of
your own: every new USB device answers at the same address until it gets its own. The
watcher keeps it for you.

**What you then read is the device in the port you asked for**, also when the one before
it failed without an address. The driver takes no more answers from that one, and turns a
USB 2 port off when the next port is reset. `controller.port(n).connected` stays true
meanwhile, and `meet` on that port turns it on again. A device that works keeps its port.

## Testing your program

The bench is the driver itself over a model of the chip's registers. The model keeps the
rules of the real thing: it refuses an access to memory that it was not given, and writes
down each rule that the driver breaks in `chip.violations`. `chip.attach(5, &keyboard)`
plugs something in and `chip.detach(5)` pulls it out, also in the middle of a program with
`world.after`, as above. These two starts fail on purpose:

<!-- example: examples/xhci_faults.cpp#start -->
```cpp
const auto start = [] {
  const auto started = on.start();
  std::println("{}", started ? "started" : why(started.error()));
};
on.chip.cnr_sticks = true; // a chip that never gets ready
start();
on.chip.cnr_sticks = false;
on.memory_access.refuse_static = true; // memory that it cannot reach
start();
on.memory_access.refuse_static = false;
start();
```

What the model shows is that your program is right about xHCI as we read it. It says
nothing about cables, power or the habits of a real chip.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

What `usb` can drive works in every port, on the bench and in QEMU, and the watcher says
what comes and goes. A program that wants one port still writes `meet` itself, and no real
controller has been tried.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `#include "../tests/sim_xhci.hpp" // the model: only a bench needs it` breaks 5: the
  model is in the driver's own tests, where a program outside this repository cannot
  include it. Wanted: `#include <vtr/xhci/testing/sim_xhci.hpp>`.
- `const auto address = static_cast<std::uint8_t>(port); // no two ports share one` breaks
  1: without the watcher or a `usb::shared_bus` the program gives out the addresses, and
  with either it still writes the steps around them. Wanted:
  `const auto device = co_await controller.meet(port);`.
- `void connected(usb::place at, const usb::device& found,` breaks 1: a hub that is
  plugged in needs a second sink, of another shape, for its own ports. Wanted: one sink
  for `usb::hub_watcher` and this.
- `struct no_sleep { // the loop asks again and again` breaks 3: a loop that sleeps has to
  be told by hand when the driver needs it. Wanted: `exec::run` that asks the driver.
- `return "no xHCI controller at this address";` breaks 2: the errors have names and no
  text. Wanted: `describe(started.error())`.
- "Isochronous endpoints, streams, USB 3 hubs" breaks 4: headsets and cameras do not work.
  Wanted: isochronous transfers.
