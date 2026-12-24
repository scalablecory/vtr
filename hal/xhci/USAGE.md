# xhci: a computer's USB ports without an operating system

The USB sockets of a PC, and of many boards, belong to one chip that speaks xHCI. Start a
program there without an operating system, and that chip does nothing until somebody has
reset it, given it rings of memory to read its orders from, and told it about each device.
This driver does that, and then every port works with the keyboards, sticks and network
adapters of [usb](../../libraries/platform/usb/USAGE.md). On a computer that runs Linux you
have all of this already, and `lsusb` lists what is plugged in: use that. A UEFI program
that has not left its firmware can ask the firmware for a keyboard or a disk. And U-Boot
has an xHCI driver that real computers have tried, which this one has yet to be.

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
// whether the controller still runs.
template <class Controller>
vtr::task<void> show_ports(Controller& controller, vtr::exec::executor& time, vtr::lease& scratch,
                           void (*show)(const plugged_in&)) {
  co_await time.sleep_for(vtr::time::milliseconds(200)); // until the ports notice their devices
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
device decides which of them it uses. Link `vtr::xhci` and `vtr::executor`, and for the
bench `vtr::simulation`.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Put it on a board

On a PCI bus the controller is a device like any other. This finds it and turns it on:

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

Leave `assign` out where firmware has given the devices their addresses, as on a PC, and
read them with `pci::device::read_bar`. Your start-up then maps those registers as device
memory, gives the page heap its memory, and calls this:

<!-- example: examples/xhci_board.cpp#show -->
```cpp
struct no_sleep { // the loop asks again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

// `registers` is where the image has mapped them, as device memory.
bool show_usb(std::uintptr_t registers, std::uint64_t size, void (*show)(const plugged_in&)) {
  using bus = vtr::regs::mmio_bus<>;
  alignas(64) static std::array<std::byte, 4096> memory; // the controller writes here
  static vtr::aarch64::identity_dma dma;                 // it sees memory as the processor does
  static vtr::aarch64::counter_clock clock;
  static vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  static vtr::xhci::host<bus, vtr::aarch64::identity_dma> controller;

  if (!controller.init(bus(registers), size, dma, vtr::time::clock_ref(clock)))
    return false;
  vtr::lease scratch = vtr::lease::borrow(memory);
  no_sleep idle;
  vtr::exec::run(executor, show_ports(controller, executor, scratch, show), idle, controller);
  return controller.ready();
}
```

QEMU has such a controller, and a test boots these two functions on its `virt` machine with
a stick, a keyboard and a hub:

<!-- expected: ../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_virt_qemu -->
```text
guides: usb: port 1, USB 3: 46f4:0001, a stick or a disk
guides: usb: port 6, USB 2: 0627:0001, a keyboard
guides: usb: port 8, USB 2: 0409:55aa, a hub
```

**The driver has not met a real controller yet**, only QEMU's and the bench's. Of the
boards here, the Raspberry Pi 4B and 5 have such ports, and nothing in this repository
brings their controllers up so far.

The memory for the controller comes from the page heap: 8 KiB when it starts, more if the
chip asks for some of its own, and 16 KiB for each device. The controller has to see
memory as the processor does. `identity_dma` says that it does, so take it only for such
a board; with a `dma` whose type says otherwise the program does not compile.

This loop never sleeps. One that does wakes for the controller's interrupt and at
`controller.next_due()`, as [a demo](../../platforms/aarch64-kernel/demo/xhci_demo.cpp)
does.

## Notice what comes and goes

<!-- example: examples/xhci_watch.cpp#watch -->
```cpp
// Until `stop` is requested, or the controller itself has stopped.
template <class Controller>
vtr::task<void> watch(Controller& controller, vtr::exec::executor& time, vtr::lease& scratch,
                      vtr::io::cancel_token stop) {
  std::array<bool, 256> there{}; // by port
  while (controller.ready() && !stop.requested()) {
    for (unsigned port = 1; port <= controller.ports(); ++port) {
      const bool now = controller.port(port).connected;
      if (now == there[port])
        continue;
      there[port] = now;
      vtr::usb::device device;
      if (!now)
        std::println("port {}: gone", port);
      else if (const auto met = co_await meet(controller, time, port, device, scratch); met)
        std::println("port {}: {:04x}:{:04x}", port, device.descriptor.vendor,
                     device.descriptor.product);
      else
        std::println("port {}: {}", port, to_string(met.error()));
    }
    co_await time.sleep_for(milliseconds(100), stop);
  }
}
```

Here a keyboard is there from the start, a stick comes, the keyboard goes, and somebody
pulls the next one out again at once:

<!-- example: examples/xhci_watch.cpp#bench -->
```cpp
vtr::io::cancel_source stop;
on.chip.attach(5, &keyboard);
on.world.after(milliseconds(1000), [&] { on.chip.attach(6, &stick); });
on.world.after(milliseconds(2000), [&] { on.chip.detach(5); });
on.world.after(milliseconds(3000), [&] { on.chip.attach(5, &loose); });
on.world.after(milliseconds(3150), [&] { on.chip.detach(5); }); // before it has said a word
on.world.after(milliseconds(4000), [&] { stop.request_cancel(); });

vtr::lease scratch = vtr::lease::borrow(usb_memory);
on.run(watch(on.controller, on.executor, scratch, stop.token()));
```

<!-- output: examples/xhci_watch.out -->
```text
port 5: 0627:0001
port 6: 46f4:0001
port 5: gone
port 5: not connected
port 5: gone
```

`meet` is what every device goes through first:

<!-- example: examples/xhci_ports.hpp#meet -->
```cpp
// Nobody cancels here: `canceled` is a device that did not answer within 5 seconds.
inline std::unexpected<vtr::io::error> failed(vtr::io::error why) {
  return std::unexpected(why == vtr::io::error::canceled ? vtr::io::error::timed_out : why);
}

// Resets a port, gives the device in it an address and reads into `scratch` what it can do.
// `not_connected`: the port is empty. A device that was in use there has to be started again.
template <class Controller>
vtr::task<vtr::io::result<void>> meet(Controller& controller, vtr::exec::executor& time,
                                      unsigned port, vtr::usb::device& device,
                                      vtr::lease& scratch) {
  auto root = controller.root_port(port);
  const auto speed = co_await vtr::usb::reset_root_port(root, time, {}, vtr::time::duration{});
  if (!speed)
    co_return failed(speed.error());
  const auto address = static_cast<std::uint8_t>(port); // no two ports share one
  if (const auto known =
          co_await vtr::usb::enumerate(controller, time, *speed, address, scratch, device, {});
      !known)
    co_return failed(known.error());
  const auto read = co_await vtr::usb::read_configuration(controller, time, device, 0, scratch, {});
  if (!read)
    co_return failed(read.error());
  co_return vtr::io::result<void>{};
}
```

A device that was exchanged for another within a tenth of a second goes unnoticed here. A
request to the old one says `not connected`: call `meet` on that port again then. `stop`
waits for a `meet` that is under way, which takes seconds when a device hangs. USB has 127
addresses, so with more ports than that give them out by a count of your own.

## Use what is plugged in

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
`usb::hub_device`.

**The controller writes into the program's memory by itself**, until it has been stopped.
That is why the memory above is `static`. A request that has ended, well or not, has given
its memory back, so the next one can use it. `controller.shutdown()` stops the controller.
If it does not stop, `controller.wedged()` is true, and the memory stays the controller's.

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
Then every request ends with `closed`, and `controller.ready()` is false. `init` starts it
again, and each device has to be met again:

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

What `meet` returns: `not_connected`, the port is empty; `timed_out`, the device does not
answer; `unsupported`, it refuses a request; `io_failure`, its answers arrive broken;
`message_too_long`, it says more about itself than `scratch` holds; and `no_buffer_space`,
there was no memory for one more device. A task that gets no memory for itself throws
`vtr::out_of_space`, which is a `vtr::failure`.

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

`breaking` is in `<vtr/usb/testing/next_port.hpp>`, and `at` counts the requests from 0.
The silent stick took 5 of those seconds, and the ports after it waited, because
`show_ports` and `watch` meet one device at a time. Keep that: every new USB device
answers at the same address until it gets its own.

**What you then read is the device in the port you asked for**, also when the one before
it failed without an address. The driver takes no more answers from that one, and turns a
USB 2 port off when the next port is reset. `connected` stays true meanwhile, and `meet` on
that port turns it on again. A device that works keeps its port. `watch` tries a device
once, and again when somebody has pulled it out and put it back.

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

Everything that `usb` can drive works on every port, on the bench and on QEMU. Getting from
a port to a device takes a page of code that each program writes again, and no real
controller has been tried.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `#include "../tests/sim_xhci.hpp" // the model: only a bench needs it` breaks 5: the
  model is in the driver's own tests, where a program outside this repository cannot
  include it. Wanted: `#include <vtr/xhci/testing/sim_xhci.hpp>`.
- `const auto address = static_cast<std::uint8_t>(port); // no two ports share one` breaks
  1: the program gives out the addresses, one of the steps that every program repeats.
  Wanted: `const auto device = co_await controller.meet(port);`.
- `if (now == there[port])` breaks 4: the controller reports each change of a port, and the
  program cannot wait for it. Wanted: `co_await controller.port_changed(stop);`.
- `struct no_sleep { // the loop asks again and again` breaks 3: a loop that sleeps has to
  be told by hand when the driver needs it. Wanted: `exec::run` that asks the driver.
- `return "no xHCI controller at this address";` breaks 2: the errors have names and no
  text. Wanted: `describe(started.error())`.
- "Isochronous endpoints, streams, USB 3 hubs" breaks 4: headsets and cameras do not work.
  Wanted: isochronous transfers.
