# virtio: a virtual machine's disk and network card, without Linux

Your program boots by itself in a virtual machine. There is no operating system in it, so
there is no `/dev/vda` and no `eth0` either: a disk and a network card sit on the PCI bus,
speak a language called virtio, and wait. (The firmware can read a disk for you, but only
until you send it away; then the drivers are yours to bring.) This library speaks it. It
gives you a disk whose blocks you read and write with `co_await`, and a card that a
network stack can stand on.

**In a program on Linux you do not need it.** The kernel has these drivers, and a file or
a socket is three lines. Take this library when the machine is all yours. Its devices are
on PCI, with the interface of virtio 1.0 or later.

### Where it works today

| Your virtual machine | Does it work? |
| --- | --- |
| QEMU with KVM, on a PC | yes, disk and network card |
| QEMU pretending to be a 64-bit Arm machine | yes, disk and network card |
| QEMU's `microvm`, and Firecracker unless you ask it for PCI | no: their devices are not on PCI |
| VirtualBox | not tried; you can choose a virtio network card there |
| Google's cloud, and others built on KVM | not tried |
| Amazon's cloud | no: it has a network card and disks of its own |
| VMware | no: it has devices of its own |
| Hyper-V, Azure | no: Hyper-V's devices are in [`hyperv`](../hyperv/USAGE.md) |

A disk or a card that breaks, hangs or lies has been seen only on this library's simulated
devices.

## A first program

A machine that counts its starts. It keeps the number on its disk, in block 0, so the
number is still there after the power was off. Here is a run on your PC, on a simulated
disk that comes with this repository's tests.

<!-- example: examples/virtio_first.cpp -->
```cpp
// A virtual machine that counts its starts on its disk, switched on three times. Here the disk is
// a simulated one from the driver's own tests; in the machine it is the real one.
#include "../tests/sim_blk_device.hpp" // the simulated disk
#include "../tests/sim_device.hpp"     // and the memory that it works on
#include "start_counter.hpp"

#include <array>
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/virtio/blk.hpp>

namespace virtio = vtr::virtio;

namespace {

using hardware = virtio::testing::sim_blk_device;
using driver = virtio::blk_device<hardware, virtio::testing::host_dma>;

// The simulated disk answers at once, so nobody sleeps here, and the clock stands still.
struct no_wait {
  vtr::time::instant now() const noexcept { return {}; }
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> machine_life(driver& disk, vtr::lease buffer) {
  std::printf("start number %u\n", co_await count_start(disk, std::move(buffer)));
}

// From power on to power off: only the disk is still there the next time.
bool switch_on(hardware& device) {
  virtio::testing::host_dma dma;
  alignas(64) std::array<std::byte, driver::memory_needed(128)> rings{};
  driver disk;
  if (!disk.init(device, dma, rings, {})) {
    std::puts("the disk does not start");
    return false;
  }
  std::array<std::byte, 4096> storage; // room for one block
  no_wait machine;
  vtr::exec::executor loop{vtr::time::clock_ref(machine)};
  vtr::exec::run(loop, machine_life(disk, vtr::lease::borrow(storage)), machine, disk);
  return true;
}

} // namespace

int main() {
  hardware device; // 1 MiB of zeros
  std::memcpy(device.disk.data(), "starts: ", 8);
  return switch_on(device) && switch_on(device) && switch_on(device) ? 0 : 1;
}
```

The part that the real machine runs too is in its own file:

<!-- example: examples/start_counter.hpp -->
```cpp
// Counts a machine's starts on its disk. The disk's first block says "starts: " and then the
// number, four bytes with the lowest first.
#pragma once

#include <cstring>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/error.hpp>

// Adds one and returns the new number. Returns 0, and writes nothing, for a disk that does not
// say "starts: ": it is somebody else's. Throws a vtr::failure when the disk fails.
template <class Disk>
vtr::task<unsigned> count_start(Disk& disk, vtr::lease buffer) {
  auto read = co_await disk.read_blocks(0, 1, std::move(buffer)); // block 0, one block
  if (!read.status)
    vtr::io::raise_failure(read.status.error());
  std::byte* block = read.buffer.bytes().data();
  if (std::memcmp(block, "starts: ", 8) != 0)
    co_return 0;

  const unsigned starts = vtr::load_le32(block + 8) + 1;
  vtr::store_le32(block + 8, starts);
  const auto written = co_await disk.write_blocks(0, std::move(read.buffer));
  if (!written.status)
    vtr::io::raise_failure(written.status.error());
  if (const auto safe = co_await disk.flush(); !safe) // now a power cut cannot undo it
    vtr::io::raise_failure(safe.error());
  co_return starts;
}
```

<!-- output: examples/virtio_first.out -->
```text
start number 1
start number 2
start number 3
```

- **A buffer is lent, not copied.** `vtr::lease` hands your 4096 bytes to the disk, and
  each answer brings them back in `.buffer`. The disk writes into them while you wait. A
  `lease` can also come from a pool of buffers.
- **Call `buffer.clear()` before you read into the same buffer again.** A read adds its
  blocks after the bytes that are there already. Without `clear` you look at the old
  block, and `write_blocks`, which writes all that is in the buffer, writes both.
- **`flush` is when it counts.** A finished `write_blocks` may still be in the host's
  memory. After `flush`, every write that had finished before is on the disk, as far as
  the host tells the truth.
- **A disk that fails throws.** What `.status` can still hold is a full queue, or that you
  canceled the request yourself, and `raise_failure` throws those too.
- **The mark `starts: ` is there for safety.** Block 0 of somebody else's disk holds their
  partition table. The program writes only where it finds its own mark.
- **Blocks have the disk's size,** mostly 512 bytes, sometimes 4096, and up to 64 KiB.
  `disk.geometry()` has `block_size`, `block_count`, and `max_transfer_blocks`, which is
  how many one call may take. A read needs a buffer with room for all of its blocks, or it
  throws.

You link `vtr::virtio`, `vtr::executor` and `vtr::coro`.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Use the real disk

In the machine, the driver needs what your image's start-up code has set up: the way to
the PCI devices, a loop, interrupts. Put it in one place:

<!-- example: examples/machine.hpp#machine -->
```cpp
namespace hw = vtr::x86_64; // the processor's side of an image

struct vm_machine {
  hw::pci_config_access& config;           // the way to the PCI devices' settings
  const vtr::pci::host_bridge& bridge;     // where the processor sees their registers
  vtr::exec::executor& loop;               // runs the tasks
  vtr::exec::interrupt_source& interrupts; // brings the devices' interrupts to them
  hw::idle_source& idle;                   // sleeps until an interrupt
  hw::tsc_clock& clock;
};
using pci_device = vtr::pci::device<hw::pci_config_access>;
```

These are the parts for x86-64, from `vtr::x86_64`. For Arm there is `vtr::aarch64`, where
some have other names. This repository's
[`x86_64-uefi`](../../platforms/x86_64-uefi/README.md) and
[`aarch64-uefi`](../../platforms/aarch64-uefi/README.md) are complete start-up code, and
give you all of them.

A disk is then four things together: its registers, the way it sees your memory, a piece
of memory that the driver and the device share, and the driver.

<!-- example: examples/virtio_disk.cpp#disk -->
```cpp
namespace virtio = vtr::virtio;

// One disk of the machine, and all that its driver works with.
struct vm_disk {
  using driver = virtio::blk_device<virtio::pci_transport, hw::identity_dma>;

  virtio::pci_transport registers;
  hw::identity_dma dma; // how the device sees memory
  alignas(64) std::array<std::byte, driver::memory_needed(128)> rings{};
  driver disk; // the last member, so that it stops the device before the others go

  // `interrupt` is what the device sends when it has an answer.
  bool start(pci_device& device, const vm_machine& m, vtr::machine::msi_message interrupt) {
    return registers.probe(device, m.bridge, hw::uncached_mmio{}) &&
           registers.set_msix(0, interrupt) &&
           disk.init(registers, dma, rings, {.vector = 0}).has_value();
  }
};
```

`probe` finds the registers, `set_msix` tells the device how to interrupt, and `init` does
the greeting that the specification asks for. After that `disk` is used as on your PC. The
program looks at every disk that it finds, until one has the mark:

<!-- example: examples/virtio_disk.cpp#count -->
```cpp
vtr::task<void> count_on(vm_disk& vm, vtr::exec::executor& loop, vtr::lease buffer,
                         unsigned& starts) {
  try {
    co_await careful_count(vm.disk, loop, std::move(buffer), starts); // 30 seconds at most
  } catch (const vtr::failure&) {
    // This disk is broken, or does not answer. There may be another.
  }
}

// The number of this start, from the first disk that says "starts: ". 0 when there is none, or
// when it fails.
unsigned count_start_of(vm_machine& m, vtr::machine::msi_message interrupt) {
  static std::array<std::byte, 4096> storage;
  unsigned starts = 0;
  vtr::pci::enumerate(m.config, [&](pci_device& device) {
    const bool is_disk = device.vendor() == virtio::pci_vendor &&
                         (device.device_id() == virtio::pci_device_blk_modern ||
                          device.device_id() == virtio::pci_device_blk_transitional);
    if (!is_disk || starts != 0)
      return;
    vm_disk vm;
    if (vm.start(device, m, interrupt))
      vtr::exec::run(m.loop, count_on(vm, m.loop, vtr::lease::borrow(storage), starts), m.idle,
                     m.interrupts, vm.disk);
  });
  return starts;
}
```

`msi_message` is what your interrupt controller wants to be told, and `message_for(0)` of
`vtr::x86_64::apic_lines` makes one. `run` sleeps while the disk works, and the
interrupt wakes it. The interrupt only wakes the processor. It is the `vm.disk` at the end
of the call that then picks up the answer. Every device that you use belongs there, after
`m.interrupts`.

**`careful_count` is `count_start` with a time limit.** The driver has none, and one disk
that hangs would keep the machine from the others.
["When it goes wrong"](#when-it-goes-wrong) shows it.

To try it, make a disk of 1 MiB whose first bytes are `starts: `, and give it to QEMU with
`-drive if=none,id=d0,format=raw,file=disk.img -device virtio-blk-pci,drive=d0`. This is
what a test of this repository sees when the image starts, counts twice, and leaves the
disk that it booted from alone:

<!-- expected: ../../platforms/x86_64-uefi/CMakeLists.txt#guides_virtio_qemu -->
```text
start number 1
start number 2
```

A real program wants files, not blocks. [`fat`](../../libraries/storage/fat/README.md)
stands on a disk like this one.

## Get on the network

The card is started in the same way as the disk. It also needs buffers, because frames
arrive whether or not somebody waits for them.

<!-- example: examples/virtio_network.cpp#card -->
```cpp
namespace virtio = vtr::virtio;
namespace net = vtr::net;

// The machine's network card, and all that its driver works with.
struct vm_card {
  using driver = virtio::net_device<virtio::pci_transport, hw::identity_dma>;

  virtio::pci_transport registers;
  hw::identity_dma dma;
  alignas(64) std::array<std::byte, driver::memory_needed(256)> rings{};
  vtr::paged_buffer_pool<> buffers{2048}; // one frame each; up to 256 wait in the card
  driver card; // the last member, so that it stops the device before the others go

  // `interrupt` is what the device sends when a frame has come.
  bool start(pci_device& device, const vm_machine& m, vtr::machine::msi_message interrupt) {
    return registers.probe(device, m.bridge, hw::uncached_mmio{}) &&
           registers.set_msix(0, interrupt) &&
           card.init(registers, dma, rings, buffers, {.rx_vector = 0}).has_value();
  }
};
```

What comes out of the card is Ethernet frames. For addresses and sockets, put a
`vtr::net::stack` on it, and let the [`dhcp`](../../libraries/net/dhcp/USAGE.md) client
get the machine an address:

<!-- example: examples/virtio_network.cpp#network -->
```cpp
// Your program goes here. This one waits for the address, 30 seconds at most, and tells it.
vtr::task<void> work(net::stack& stack, vtr::exec::executor& loop,
                     void (*tell)(vtr::io::ipv4_address)) {
  const auto latest = loop.now() + vtr::time::seconds(30);
  while (stack.interface().address.is_any() && loop.now() < latest)
    (void)co_await loop.sleep_for(vtr::time::milliseconds(50));
  tell(stack.interface().address);
}

// Once a second: is the cable in, and the card well? A card that has given up reads as a cable
// that is out, and `card.ready()` is then false.
vtr::task<void> watch_cable(vm_card::driver& card, auto& address, vtr::exec::executor& loop,
                            vtr::io::cancel_token stop) {
  while (co_await loop.sleep_for(vtr::time::seconds(1), stop))
    if (const auto up = card.link_changed()) // nothing when all is as before
      address.link_changed(*up);
}

// The program beside the DHCP client, which gives the address back when the program ends.
vtr::task<void> with_address(net::stack& stack, vm_card& vm, vtr::exec::executor& loop,
                             vtr::random::key secret, void (*tell)(vtr::io::ipv4_address)) {
  auto socket = net::legacy::udp_bind(stack, vtr::dhcp::client_port);
  if (!socket)
    co_return; // somebody else has the client's port
  net::dhcp_host_adapter host(stack);
  vtr::dhcp::client address(*socket, loop, host, vm.card.mac(), vm.buffers, {.seed = secret});
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, work(stack, loop, tell), address.run(stop.token()),
                               watch_cable(vm.card, address, loop, stop.token()));
}

vtr::task<void> machine_life(net::stack& stack, vm_card& vm, vtr::exec::executor& loop,
                             vtr::random::key secret, void (*tell)(vtr::io::ipv4_address)) {
  net::attach_device(stack, vm.card); // what the stack sends goes to the card,
  vtr::io::cancel_source unplug;      // and receive_loop brings what the card receives
  co_await vtr::exec::when_any(unplug, with_address(stack, vm, loop, secret, tell),
                               net::receive_loop(stack, vm.card, vm.buffers, unplug.token()));
}

// Call it once, with the machine's one card: `vm` keeps the registers that it found first. False
// when the card does not start. The two secrets come from the machine's entropy.
bool run_on(pci_device& device, vm_machine& m, vtr::machine::msi_message interrupt,
            vtr::random::key stack_secret, vtr::random::key dhcp_secret,
            void (*tell)(vtr::io::ipv4_address)) {
  static vm_card vm; // too large for most stacks
  if (!vm.start(device, m, interrupt))
    return false;
  net::protocol_stack<net::stack_protocols{.tcp = false}> stack(
      {.secret = stack_secret, .mac = vm.card.mac()}, {.connections = 0, .listeners = 0},
      vtr::time::clock_ref(m.clock), vm.buffers, {});
  vtr::exec::run(m.loop, machine_life(stack, vm, m.loop, dhcp_secret, tell), m.idle, m.interrupts,
                 vm.card, stack);
  vm.card.shutdown(); // or the card goes on writing into the buffers
  return true;
}
```

With `-netdev user,id=n0 -device virtio-net-pci,netdev=n0`, QEMU has a small network with
a DHCP server for the machine. The address comes after some five seconds, most of which
the client spends asking whether a neighbor has it already:

<!-- expected: ../../platforms/x86_64-uefi/CMakeLists.txt#guides_virtio_qemu -->
```text
my address: 10.0.2.15
```

- **The program ends in order.** When `work` returns, the DHCP client still gives the
  address back, `receive_loop` stops only after that, and the card last.
- **One `vm_card` is for one card.** For a second card make a second one, with an
  interrupt of its own and its place in `run`.
- **TCP is a word away.** `net::stack_protocols{.tcp = false}` leaves it out here, which
  makes the image smaller. With it, the stack wants connections, listeners and pools for
  their data.
- **The driver takes no memory by itself.** The rings are yours: 28 KB for a card of 256
  places and under 5 KB for a disk of 128. So are the frame buffers, half a megabyte when
  all 256 wait in the card. The card's object is 32 KB more, which is why it is `static`
  above and not on a stack. Waiting for a block or a frame allocates nothing; your own
  coroutines have their frames.

### Without addresses and sockets

Two machines on one network can also send each other bare Ethernet frames:

<!-- example: examples/virtio_frames.cpp#lamp -->
```cpp
// A frame is 6 bytes of the receiver's address, 6 of the sender's, 2 of its kind, and then the
// message. Our kind is 0x88b5, which is free for anybody's experiments. The message is one byte,
// 1 for on and 0 for off, and the lamp sends it back to say that it is done.
template <class Card>
vtr::task<void> lamp(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                     vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    vtr::lease buffer = buffers.try_acquire();
    if (buffer.empty()) { // all are in use: come back when some are free again
      (void)co_await loop.sleep_for(vtr::time::milliseconds(1), stop);
      continue;
    }
    auto got = co_await card.receive(std::move(buffer), stop);
    if (!got.status)
      co_return; // stopped
    if (got.buffer.size() < 15)
      continue;
    std::byte* frame = got.buffer.bytes().data();
    if (vtr::load_be16(frame + 12) != 0x88b5)
      continue; // somebody else's
    std::printf("the lamp is %s\n", frame[14] == std::byte{0} ? "off" : "on");

    std::memcpy(frame, frame + 6, 6); // back to the sender, from us
    std::memcpy(frame + 6, card.mac().bytes.data(), 6);
    (void)card.try_transmit(std::move(got.buffer)); // a full card drops it, as any network may
  }
}
```

Two of these frames arrive here, and between them one of another kind:

<!-- output: examples/virtio_frames.out -->
```text
the lamp is on
the lamp is off
2 answers, the first to ...:07
```

- **`receive` swaps buffers.** You give it an empty one, and get another one back, with
  one frame in it from its first byte to its last. One `receive` at a time may wait.
- **`try_transmit` does not wait.** It takes the buffer, and the pool has it back once the
  card has sent it. A frame is at most 1514 bytes. The network's checksum at its end is
  not yours to write.
- **Anybody on the network can send such a frame,** and pretend to be anybody.

## When it goes wrong

`init` returns what is wrong with the device. For a disk:

<!-- example: examples/virtio_faults.cpp#why -->
```cpp
const char* why(virtio::blk_init_error e) {
  using enum virtio::blk_init_error;
  switch (e) {
  case reset_timeout:
    return "the device does not answer";
  case no_version_1:
    return "a device from before virtio 1.0";
  case bad_geometry:
    return "a disk of no size, or one that takes no whole block at a time";
  case no_memory:
    return "too little memory for the rings, or none that the device can reach";
  case vector_rejected:
    return "the device does not take the interrupt";
  default: // features_rejected, queue_unavailable, config_unstable
    return "the device breaks the virtio rules";
  }
}
```

The card's `init` has the same kinds and a few of its own, in `virtio::init_error`; its
`no_buffers` is a pool that gives nothing.

Later, a failed read, write or flush throws a `vtr::failure`. After a failed write or
flush, write again what you wrote since the last flush that succeeded. Reading the block
proves nothing, because it may come from a memory that a power cut empties. The driver
keeps no clock. A device that never answers is waited for until somebody ends it, and one
that has given up says so only when asked. So let someone ask:

<!-- example: examples/disk_guard.hpp#guard -->
```cpp
// Beside a program that waits for the disk. Once a second it asks the device whether it has given
// up. A disk that has work and finishes none of it for `limit` is switched off, so that nobody
// waits for it any longer.
template <class Disk>
vtr::task<void> guard(Disk& disk, vtr::exec::executor& loop, vtr::time::duration limit,
                      vtr::io::cancel_token stop) {
  auto well = loop.now(); // when the disk last finished something, or had nothing to do
  std::size_t finished = disk.table_stats().completed;
  while (!disk.check_device() && loop.now() - well < limit) {
    if (!co_await loop.sleep_for(vtr::time::seconds(1), stop))
      co_return; // the program is done
    if (disk.in_flight() == 0 || disk.table_stats().completed != finished)
      well = loop.now();
    finished = disk.table_stats().completed;
  }
  disk.shutdown();
}
```

`check_device` is true when the disk has given up, and then its requests have failed
already. After `shutdown`, whoever waits for the disk gets the failure `closed`. The
program runs beside its guard, and the first to finish asks the other to stop. `when_any`
returns, or throws, when both have ended:

<!-- example: examples/disk_guard.hpp#careful -->
```cpp
template <class Disk>
vtr::task<void> count(Disk& disk, vtr::lease buffer, unsigned& starts) {
  starts = co_await count_start(disk, std::move(buffer));
}

// As count_start, but throws after 30 seconds without a word from the disk.
template <class Disk>
vtr::task<void> careful_count(Disk& disk, vtr::exec::executor& loop, vtr::lease buffer,
                              unsigned& starts) {
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, count(disk, std::move(buffer), starts),
                               guard(disk, loop, vtr::time::seconds(30), stop.token()));
}
```

Six disks, and what the program makes of each:

<!-- output: examples/virtio_faults.out -->
```text
good:        start number 1
another's:   somebody else's disk, left alone
worn:        I/O failure, after 0 s
read-only:   read-only, after 0 s
silent:      closed, after 30 s
dead:        no disk: the device does not answer
```

The read of the worn disk failed, and the disk serves the next request. The silent one is
off, and stays off until you call `init` again. Choose the limit with care: a busy host
can keep a healthy disk waiting for seconds. A program with two disks needs one guard that
asks both, because the first guard to finish would stop the second.

One case ends in a panic, not in a failure. If the device does not even stop when it is
told to, it may still write into your buffers, and nobody can say when they are free.

A card has the same two questions, and `watch_cable` above asks them. A card that sends
nothing is no fault, so it has no time limit.

## Testing your program

The six disks are the simulated one, with a little done to each:

<!-- example: examples/virtio_faults.cpp#disks -->
```cpp
hardware good = marked();
switch_on("good:", good);

hardware other; // no "starts: " on it
switch_on("another's:", other);

hardware worn = marked();
worn.force_status = virtio::blk_req::ioerr; // it cannot read this block
switch_on("worn:", worn);

hardware locked = marked({.features = virtio::feature::version_1 | virtio::blk_feature::ro});
switch_on("read-only:", locked);

hardware silent = marked();
silent.hold = true; // it takes requests and never answers
switch_on("silent:", silent);

hardware dead = marked({.never_resets = true});
switch_on("dead:", dead);
```

`marked` makes a disk with `starts: ` on it. `device.disk` is all of its bytes, for you to
prepare and to look at afterwards. `violations` lists each rule of the virtio
specification that the driver broke, which stays empty unless you change the driver. A
disk of another size is `hardware disk({.capacity_sectors = 4096})`, in sectors of 512
bytes. With `hold` you choose the moment of an answer: `release()` gives all that wait,
and ends the holding.

These runs have a clock that is only a number, so 30 seconds take no time:

<!-- example: examples/virtio_faults.cpp#bench -->
```cpp
// Time on the bench. The loop calls `wait` when there is nothing to do until the next timer,
// and it is that late at once.
struct bench {
  vtr::time::instant time{};
  vtr::time::instant now() const noexcept { return time; }
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant until) noexcept { time = until; }
};
```

The card has a model too, `tests/sim_device.hpp`: `deliver(frame)` is a frame from the
network, and `sent` is all that the machine has sent. For whole conversations,
[`simulation`](../../libraries/io/simulation/USAGE.md) has a network with other machines
in it, and your program over a `net::stack` runs there without any driver.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

Both drivers have run on QEMU and on models only, not yet at a cloud provider. A device
from before virtio 1.0 is refused. So is, by the compiler, a machine whose devices do not
see what is in the processor's caches.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::io::raise_failure(read.status.error());` breaks 1: a program with one request at a
  time still has to turn "canceled" and "queue full" into something. Wanted:
  `auto block = co_await io::must(disk.read_blocks(0, 1, std::move(buffer)));`.
- `registers.set_msix(0, interrupt) &&` breaks 1: finding, waking and greeting a device
  are three calls in the right order, with an entry number said twice and the memory by
  its side. Wanted: `disk.start(device, m.bridge, map, dma, interrupt)`, with its memory
  in the object.
- `(device.device_id() == virtio::pci_device_blk_modern ||` breaks 1: each program lists
  the numbers of the devices that this library knows. Wanted: `virtio::is_disk(device)`.
- `return "the device breaks the virtio rules";` breaks 2: the errors of `init` have names
  and no text. Wanted: `describe(started.error())`.
- `disk.shutdown();` breaks 4: a request has no time limit, and a disk that has given up
  tells nobody, so each program needs a guard like this one. Wanted:
  `{.vector = 0, .time_limit = seconds(30)}`, and an interrupt for the device's trouble.
- `#include "../tests/sim_blk_device.hpp" // the simulated disk` breaks 5: the models are
  in the library's own tests, where a program outside this repository cannot include them.
  Wanted: `#include <vtr/virtio/testing/sim_blk_device.hpp>`.
- Held by the release check: `vtr/virtio/blk.hpp blk_config`,
  `vtr/virtio/net.hpp net_config`, `tests/blk_test.cpp`.
