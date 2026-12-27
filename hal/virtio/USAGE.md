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
number is still there after the power was off. Here is a run on your PC, in a simulated
machine that comes with this library.

<!-- example: examples/virtio_first.cpp -->
```cpp
// A virtual machine that counts its starts on its disk, on the desk: the machine is simulated. It
// has three disks. The first is somebody else's, the second never answers, the third is ours.
#include "count_on_ours.hpp"

#include <cstdio>
#include <vtr/exec/run.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/virtio/testing/sim_pc.hpp>

int main() {
  vtr::sim::world world; // its time goes by at once when nobody has anything to do
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};

  virtio::testing::sim_pc pc(world);
  pc.add_disk({.text = "somebody else's"});
  pc.add_disk({.mute = true});
  pc.add_disk({.text = "starts: "});

  virtio::disk disk(pc, time);
  for (int start = 0; start < 2; ++start) {
    const unsigned number =
        vtr::exec::run(time, count_on_ours(pc, disk, pc.line(0), &std::printf), world, pc, disk);
    std::printf("start number %u, after %d s\n", number,
                static_cast<int>(time.now().ns / 1'000'000'000));
  }
}
```

The part that the real machine runs too looks at every disk until one has the mark:

<!-- example: examples/count_on_ours.hpp#count -->
```cpp
namespace virtio = vtr::virtio;

// Counts this start on the first disk that says "starts: ", and returns the number. 0 when no
// disk does. `line` is the message that a disk sends when it has an answer.
template <class Pc, class Disk, class Print>
vtr::task<unsigned> count_on_ours(Pc& pc, Disk& disk, vtr::machine::msi_message line, Print print) {
  static std::array<std::byte, 4096> storage; // the disk writes here
  for (const vtr::pci::address place : pc.all(virtio::is_disk)) {
    try {
      disk.start(place, {.interrupt = line}); // and leaves the one before
      const unsigned starts = co_await count_start(disk, vtr::lease::borrow(storage));
      if (starts != 0)
        co_return starts;
    } catch (const vtr::failure& failed) {
      print("a disk that does not work: %s\n", failed.what()); // ours may be the next
    }
  }
  co_return 0;
}
```

And this counts, on whatever disk it is given:

<!-- example: examples/start_counter.hpp -->
```cpp
// Counts a machine's starts on its disk. The disk's first block says "starts: " and then the
// number, four bytes with the lowest first.
#pragma once

#include <cstring>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/must.hpp>

namespace io = vtr::io;

// Adds one and returns the new number. Returns 0, and writes nothing, for a disk that does not
// say "starts: ": it is somebody else's. Throws a vtr::failure when the disk fails.
template <class Disk>
vtr::task<unsigned> count_start(Disk& disk, vtr::lease buffer) {
  auto read = co_await io::must(disk.read_blocks(0, 1, std::move(buffer))); // block 0, one block
  std::byte* block = read.buffer.bytes().data();
  if (std::memcmp(block, "starts: ", 8) != 0)
    co_return 0;

  const unsigned starts = vtr::load_le32(block + 8) + 1;
  vtr::store_le32(block + 8, starts);
  co_await io::must(disk.write_blocks(0, std::move(read.buffer)));
  co_await io::must(disk.flush()); // now a power cut cannot undo it
  co_return starts;
}
```

<!-- output: examples/virtio_first.out -->
```text
a disk that does not work: the disk stopped answering and was switched off: it can be started again
start number 1, after 30 s
a disk that does not work: the disk stopped answering and was switched off: it can be started again
start number 2, after 60 s
```

- **`start` does all of it:** it finds the disk's registers, resets it, takes the memory
  that the two share, and tells it how to interrupt. It throws when the disk cannot be
  used, and has then kept nothing. A disk that is started at another place leaves the one
  before.
- **`io::must` gives the value or throws.** A disk that fails throws in any case. What
  `must` adds is the two answers that a program with one request at a time does not
  expect: a full queue, and a request that you canceled yourself.
- **A buffer is lent, not copied.** `vtr::lease` hands your 4096 bytes to the disk, and
  each answer brings them back in `.buffer`. The disk writes into them while you wait. A
  `lease` can also come from a pool of buffers.
- **Call `buffer.clear()` before you read into the same buffer again.** A read adds its
  blocks after the bytes that are there already. Without `clear` you look at the old
  block, and `write_blocks`, which writes all that is in the buffer, writes both.
- **`flush` is when it counts.** A finished `write_blocks` may still be in the host's
  memory. After `flush`, every write that had finished before is on the disk, as far as
  the host tells the truth.
- **The mark `starts: ` is there for safety.** Block 0 of somebody else's disk holds their
  partition table. The program writes only where it finds its own mark.
- **Blocks have the disk's size,** mostly 512 bytes, sometimes 4096, and up to 64 KiB.
  `disk.geometry()` has `block_size`, `block_count`, and `max_transfer_blocks`, which is
  how many one call may take. A read needs a buffer with room for all of its blocks, or it
  throws.

You link `vtr::virtio` and `vtr::executor`, and `vtr::simulation` for the simulated
machine.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Use the real disk

In the machine, the driver needs what your image's start-up code has set up: the way to
the PCI devices, a loop, interrupts. Put it in one place:

<!-- example: examples/machine.hpp#machine -->
```cpp
namespace hw = vtr::x86_64; // the processor's side of an image
using pc_type = vtr::pci::host<hw::pci_config_access, hw::uncached_mmio, hw::identity_dma>;

struct vm_machine {
  pc_type& pc;                             // the way to the PCI devices
  vtr::exec::executor& loop;               // runs the tasks
  vtr::exec::interrupt_source& interrupts; // brings the devices' interrupts to them
  hw::idle_source& idle;                   // sleeps until an interrupt
  hw::tsc_clock& clock;
};
```

These are the parts for x86-64, from `vtr::x86_64`. For Arm there is `vtr::aarch64`, where
some have other names. This repository's
[`x86_64-uefi`](../../platforms/x86_64-uefi/README.md) and
[`aarch64-uefi`](../../platforms/aarch64-uefi/README.md) are complete start-up code, and
give you all of them.

Then the program is the one from your PC:

<!-- example: examples/virtio_disk.cpp#disk -->
```cpp
// The number of this start, or 0 when no disk of the machine counts them. The processor sleeps
// while a disk works.
unsigned count_start_of(vm_machine& m, vtr::machine::msi_message line,
                        void (*print)(const char*, ...)) {
  virtio::disk disk(m.pc, m.loop);
  return vtr::exec::run(m.loop, count_on_ours(m.pc, disk, line, print), m.idle, m.interrupts, disk);
}
```

`msi_message` is what your interrupt controller wants to be told, and `message_for(0)` of
`vtr::x86_64::apic_lines` makes one. `run` sleeps while the disk works, and the interrupt
wakes it. The interrupt only wakes the processor. It is the `disk` at the end of the call
that then picks up the answer. Every device that you use belongs there, after
`m.interrupts`.

Without `.interrupt` the disk still works: the processor then looks at it every 10
microseconds while it has requests.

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

### What it costs

| | the object | memory from the page heap, from `start` to `shutdown` | allocations for each request or frame |
| --- | --- | --- | --- |
| `virtio::disk` | under 4 KiB | 2 pages | none |
| `virtio::card` | under 32 KiB | 8 pages, and up to 256 of your buffers | none |

`co_await disk.read_blocks(...)` is no coroutine and has no frame. Only your own
coroutines have one. A large `card` is the reason why the next program makes it `static`.

## Get on the network

The card starts in the same way as the disk. It also needs buffers, because frames arrive
whether or not somebody waits for them. What comes out of it is Ethernet frames. For
addresses and sockets, put a `vtr::net::stack` on it, and let the
[`dhcp`](../../libraries/net/dhcp/USAGE.md) client get the machine an address:

<!-- example: examples/virtio_network.cpp#network -->
```cpp
namespace virtio = vtr::virtio;
namespace net = vtr::net;
using card_type = virtio::card<pc_type, vtr::exec::executor>;

// Your program goes here. This one waits for the address, 30 seconds at most, and tells it.
vtr::task<void> work(net::stack& stack, vtr::exec::executor& loop,
                     void (*tell)(vtr::io::ipv4_address)) {
  const auto latest = loop.now() + vtr::time::seconds(30);
  while (stack.interface().address.is_any() && loop.now() < latest)
    (void)co_await loop.sleep_for(vtr::time::milliseconds(50));
  tell(stack.interface().address);
}

// Tells the DHCP client when the cable goes in or out. Throws when the card itself is gone.
vtr::task<void> watch_cable(card_type& card, auto& address, vtr::exec::executor& loop,
                            vtr::io::cancel_token stop) {
  while (const auto in = co_await vtr::io::link_change(card, loop, stop))
    address.link_changed(*in);
}

// The program beside the DHCP client, which gives the address back when the program ends.
vtr::task<void> with_address(net::stack& stack, card_type& card, vtr::buffer_pool& buffers,
                             vtr::exec::executor& loop, vtr::random::key secret,
                             void (*tell)(vtr::io::ipv4_address)) {
  auto socket = net::legacy::udp_bind(stack, vtr::dhcp::client_port);
  if (!socket)
    co_return; // somebody else has the client's port
  net::dhcp_host_adapter host(stack);
  vtr::dhcp::client address(*socket, loop, host, card.mac(), buffers, {.seed = secret});
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, work(stack, loop, tell), address.run(stop.token()),
                               watch_cable(card, address, loop, stop.token()));
}

vtr::task<void> machine_life(net::stack& stack, card_type& card, vtr::buffer_pool& buffers,
                             vtr::exec::executor& loop, vtr::random::key secret,
                             void (*tell)(vtr::io::ipv4_address)) {
  net::attach_device(stack, card); // what the stack sends goes to the card,
  vtr::io::cancel_source unplug;   // and receive_loop brings what the card receives
  co_await vtr::exec::when_any(unplug, with_address(stack, card, buffers, loop, secret, tell),
                               net::receive_loop(stack, card, buffers, unplug.token()));
}

// Runs until the program ends, once in the machine's life. `line` is the message that the card
// sends when a frame has come. The two secrets come from the machine's entropy. Throws when there
// is no card, or when it fails.
void run_on_network(vm_machine& m, vtr::machine::msi_message line, vtr::random::key stack_secret,
                    vtr::random::key dhcp_secret, void (*tell)(vtr::io::ipv4_address)) {
  static vtr::paged_buffer_pool<> buffers{2048}; // one frame each; up to 256 wait in the card
  static card_type card(m.pc, m.loop, buffers);  // 32 KB, too large for most stacks
  card.start(m.pc.first(virtio::is_card), {.interrupt = line});

  net::protocol_stack<net::stack_protocols{.tcp = false}> stack(
      {.secret = stack_secret, .mac = card.mac()}, {.connections = 0, .listeners = 0},
      vtr::time::clock_ref(m.clock), buffers, {});
  vtr::exec::run(m.loop, machine_life(stack, card, buffers, m.loop, dhcp_secret, tell), m.idle,
                 m.interrupts, card, stack);
  card.shutdown(); // it is static, and would go on writing into the buffers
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
- **One `card` is for one card.** For a second card make a second object, with an
  interrupt of its own and its place in `run`.
- **TCP is a word away.** `net::stack_protocols{.tcp = false}` leaves it out here, which
  makes the image smaller. With it, the stack wants connections, listeners and pools for
  their data.
- **All of this is one object in
  [`net-config`](../../libraries/net/net-config/USAGE.md):** its `net::machine` has the
  address, the names and the sockets. It wants a description of your board, and
  `virtio::card` can be the card in it.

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

`start`, a read, a write and a flush all throw a `vtr::failure`, whose `what()` is for the
person who runs the program. So one `catch` is enough:

<!-- example: examples/virtio_faults.cpp#life -->
```cpp
vtr::task<void> life(vm& pc, std::size_t slot, vm_disk& disk, vtr::exec::executor& loop) {
  static std::array<std::byte, 4096> storage;
  const auto from = loop.now();
  try {
    disk.start(pc.place(slot), {.interrupt = pc.line(0)});
    const unsigned starts = co_await count_start(disk, vtr::lease::borrow(storage));
    if (starts != 0)
      std::printf("start number %u\n", starts);
    else
      std::puts("somebody else's disk, left alone");
  } catch (const vtr::failure& failed) {
    std::printf("%s (after %d s)\n", failed.what(),
                static_cast<int>((loop.now() - from).ns / 1'000'000'000));
  }
}
```

Six disks, and what the program makes of each:

<!-- output: examples/virtio_faults.out -->
```text
good:        start number 1
another's:   somebody else's disk, left alone
worn:        I/O failure (after 0 s)
read-only:   read-only (after 0 s)
silent:      the disk stopped answering and was switched off: it can be started again (after 30 s)
dead:        the disk does not answer (after 0 s)
```

The read of the worn disk failed, and the disk serves the next request. The silent one is
off until somebody starts it again: `co_await disk.find_medium()` does it at the same
place, and gives an error as a value, so it can stand in a loop. After a failed write or
flush, write again what you wrote since the last flush that succeeded. Reading the block
proves nothing, because it may come from a memory that a power cut empties. For a disk
that was lost with such writes, the first `flush` after the new start fails once, to say
so.

- **The limit is for a disk that is lost,** not for one that is slow: one request that is
  late ends all that are out. A busy host can keep a healthy disk waiting for seconds, so
  choose it with care: `{.time_limit = vtr::time::seconds(60)}` in `start`.
- **A disk may also say that it has given up.** Its requests end with `I/O failure` within
  a second. If it has none, the disk is off within a second too, and `disk.running()` is
  false.
- **One case ends in a panic, not in a failure.** If the device does not even stop when it
  is told to, it may still write into your buffers, and nobody can say when they are free.

A card can give up too: the `receive` that waits throws, and `card.ready()` is false. A
card that brings nothing is no fault, so it has no time limit.

## Testing your program

The six disks are in one simulated machine:

<!-- example: examples/virtio_faults.cpp#disks -->
```cpp
vtr::sim::world world;
vm pc(world);
pc.add_disk({.text = "starts: "});
pc.add_disk({.text = "somebody else's"});
const std::size_t worn = pc.add_disk({.text = "starts: "});
pc.disk(worn).force_status = virtio::blk_req::ioerr; // it cannot read this block
pc.add_disk({.text = "starts: ",
             .device = {.features = virtio::feature::version_1 | virtio::blk_feature::ro}});
pc.add_disk({.text = "starts: ", .mute = true});
pc.add_disk({.device = {.never_resets = true}});
```

- **`sim_pc` stands where the machine's `pc` stands,** so your program does not know the
  difference. It is one of the sources of `run`. Its clock is the world's, where 30
  seconds take no time.
- **`pc.disk(n)` is the model of one disk.** `.disk` in it is all of its bytes, for you to
  prepare and to look at afterwards. `violations` lists each rule of the virtio
  specification that the driver broke, which stays empty unless you change the driver.
- **Faults can come while it runs:** `pc.mute(n)`, `pc.give_up(n)`, `pc.pull(n)` and
  `pc.plug(n)`, and `pc.break_line(l)` for an interrupt that never arrives.
- **A card has a cable:** `pc.add_card()`, `pc.cable(n, false)`, `pc.deliver(n, frame)`
  for a frame from the network, and `pc.card(n).sent` for all that the machine has sent.

For whole conversations, [`simulation`](../../libraries/io/simulation/USAGE.md) has a
network with other machines in it, and your program over a `net::stack` runs there without
any driver.

## A device that you drive yourself

Below `disk` and `card` are the drivers that they are made of: `timed_disk`, `blk_device`
and `net_device`. Take them when the device is not on PCI, when its memory must come from
a place that you choose, or when several cores share one card, each with a queue of its
own. You bring four things then: the registers, as a `virtio::transport`, how the device
sees memory, the memory for the rings, and the time. The [README](README.md) has them all.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

Both drivers have run on QEMU and on models only, not yet at a cloud provider. A device
from before virtio 1.0 is refused. So is, by the compiler, a machine whose devices do not
see what is in the processor's caches.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `net::protocol_stack<net::stack_protocols{.tcp = false}> stack(` breaks 1: a machine
  that wants an address writes the stack, the DHCP client and the cable by hand, in four
  coroutines. Wanted: a board for a virtual machine, so that it is
  `net::machine net(board);`.
- `static card_type card(m.pc, m.loop, buffers); // 32 KB, too large for most stacks`
  breaks 1: nearly all of it is the lists of buffers that are in the card. Wanted: they
  lie beside the rings.
- Held by the release check: `vtr/virtio/blk.hpp blk_config`,
  `vtr/virtio/net.hpp net_config`, `tests/blk_test.cpp`.
