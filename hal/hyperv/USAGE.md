# hyperv: a virtual machine on Hyper-V, without Windows or Linux in it

Your program boots by itself in a virtual machine of Hyper-V, the hypervisor in Windows.
No operating system is under it, so nobody has drivers for the disk and the network. Those
of a PC would not help: Hyper-V has a bus of its own, the VMBus, and a clock and
interrupts of its own. This library speaks to all of them. It gives you a disk whose
blocks you read and write with `co_await`, a network adapter that a network stack can
stand on, the time of day from the host, and a clock and a sleep for your loop.

- **In a program on Windows or Linux you do not need it.** Those have these drivers, and a
  file or a socket is three lines.
- **For a web server you do not call it yourself.**
  [`web-host`](../../platforms/web-host/README.md) has an image for Hyper-V already, made
  with this library.
- **On QEMU or KVM** the disk and the network card are others: take
  [`virtio`](../virtio/USAGE.md).

What you get for doing without an operating system is a small program that has the machine
to itself: nothing else to boot, to update or to break into. What you pay is that every
driver has to be here, and this library is young.

### Where it works today

| Your virtual machine | Does it work? |
| --- | --- |
| Hyper-V, generation 2 | yes: tried on one PC, with one version of Windows |
| Hyper-V, generation 1 | not tried; our images need UEFI, which it has not |
| Hyper-V on a Windows Server | not tried |
| Azure | not tried |
| Hyper-V on Arm | no |
| QEMU with KVM, which can pretend to be Hyper-V | the clock, the sleep and the bus; it has no disk, network or time there |
| VirtualBox, VMware | no: they have other devices |

A host that is late, silent or wrong, and every other version of Hyper-V, have been seen
only on the simulated host that comes with this library.

## A first program

A machine that writes on its disk when it was switched on. The time comes from the host,
because a virtual machine has slept through everything since the last time. Here is a run
on your PC, on a simulated host that comes with this library.

<!-- example: examples/hyperv_first.cpp -->
```cpp
// A virtual machine that writes on its disk when it was switched on, switched on twice. The host
// here is a simulated one; in the virtual machine it is the real Hyper-V.
#include "boot_diary.hpp"
#include "simulated_pc.hpp"

#include <chrono>
#include <cstdio>
#include <format>

namespace {

std::string in_words(std::int64_t seconds) {
  return std::format("{:%F %T}", std::chrono::sys_seconds(std::chrono::seconds(seconds)));
}

void say(std::int64_t now, std::int64_t before) {
  std::printf("switched on at %s UTC", in_words(now).c_str());
  if (before != 0)
    std::printf(", and before that at %s", in_words(before).c_str());
  std::puts("");
}

vtr::task<void> program(vm_devices& vm) {
  try {
    const char* problem = co_await write_diary(vm, {.lun = 1}, &say);
    if (problem != nullptr)
      std::printf("no diary: %s\n", problem);
  } catch (const vtr::failure& failed) {
    std::printf("no diary: %s\n", failed.what());
  }
}

} // namespace

int main() {
  simulated_pc pc("switched"); // the word that makes the disk ours
  pc.run(program);
  pc.clock.follow(pc.clock.now() + vtr::time::seconds(9 * 3600)); // nine hours later
  pc.run(program);
}
```

It prints:

<!-- output: examples/hyperv_first.out -->
```text
switched on at 2026-12-11 14:40:01 UTC
switched on at 2026-12-11 23:40:01 UTC, and before that at 2026-12-11 14:40:01
```

The work is in `write_diary`. It greets the bus, asks for the time, starts the disk
controller, uses a disk, and gives everything back:

<!-- example: examples/boot_diary.hpp#diary -->
```cpp
namespace hv = vtr::hyperv;

// What the program works with. The start-up code has made these, and its loop polls them.
struct vm_devices {
  vtr::exec::executor& loop;
  hv::vmbus& bus;                     // the way to the host's devices
  hv::vmbus_interrupts& channels;     // tells their drivers that something has come
  hv::storvsc& controller;            // the disk controller
  std::uint32_t vp;                   // the number of this processor
  std::optional<hv::host_time>& told; // the time, once the host has told it; lasts until power off
};

// Memory that the host works in. It is static, because a host that stops answering keeps it.
template <std::size_t Pages>
vtr::lease lend(hv::page (&memory)[Pages]) {
  return vtr::lease::borrow(std::as_writable_bytes(std::span(memory)));
}
inline hv::page time_memory[4], disk_memory[32], block_memory[1];

// Seconds since 1970, as the host believes them. Nothing when it offers no time. It is asked once,
// because it stays silent for 5 s after it has told the time. The loop's clock counts from there.
inline vtr::task<std::optional<std::int64_t>> ask_time(vm_devices& vm) {
  if (!vm.told) {
    const auto service = vm.bus.find_offer(hv::time_sync_class);
    if (!service)
      co_return std::nullopt;
    const auto latest = vm.loop.now() + vtr::time::seconds(10);
    vm.told = co_await hv::read_host_time(vm.loop, vm.bus, vm.channels, *service, lend(time_memory),
                                          vm.vp, latest);
    if (!vm.told)
      co_return std::nullopt;
  }
  co_return vm.told->unix_ns_at(vm.loop.now()) / 1'000'000'000;
}

// Writes `now` into the disk's block 0, after the word "switched", and returns what was there.
// Nothing, and nothing written, for a disk without that word: it is somebody else's.
inline vtr::task<std::optional<std::int64_t>> note(hv::storvsc_disk& disk, std::int64_t now) {
  auto read = co_await disk.read_blocks(0, 1, lend(block_memory));
  if (!read.status)
    vtr::io::raise_failure(read.status.error());
  std::byte* block = read.buffer.bytes().data();
  if (std::memcmp(block, "switched", 8) != 0)
    co_return std::nullopt;

  const auto before = static_cast<std::int64_t>(vtr::load_le64(block + 8));
  vtr::store_le64(block + 8, static_cast<std::uint64_t>(now));
  const auto written = co_await disk.write_blocks(0, std::move(read.buffer));
  if (!written.status)
    vtr::io::raise_failure(written.status.error());
  if (const auto safe = co_await disk.flush(); !safe) // now a power cut cannot undo it
    vtr::io::raise_failure(safe.error());
  co_return before;
}

using say_times = void (*)(std::int64_t now, std::int64_t before); // before: 0 for never

inline vtr::task<const char*> use_devices(vm_devices& vm, hv::scsi_address where, say_times say) {
  const auto now = co_await ask_time(vm);
  if (!now)
    co_return "the host offers no time";
  const auto offer = vm.bus.find_offer(hv::scsi_class);
  if (!offer)
    co_return "the host offers no disks";

  // Half of the memory carries what we say to the controller, and half what it answers.
  (void)co_await vm.controller.start(*offer, lend(disk_memory),
                                     {.vp = vm.vp, .out_ring_bytes = sizeof(disk_memory) / 2});
  hv::storvsc_disk disk(vm.controller, where);
  (void)co_await disk.open(lend(block_memory));
  const auto before = co_await note(disk, *now);
  if (!before)
    co_return "the disk is somebody else's, left alone";
  say(*now, *before);
  co_return nullptr;
}

// Tells `say` when the machine was switched on, and when the time before. Returns what kept it
// from that, or a null pointer. Throws a vtr::failure when the host does not let go of our memory.
inline vtr::task<const char*> write_diary(vm_devices& vm, hv::scsi_address where, say_times say) {
  const char* problem = nullptr;
  try {
    (void)co_await vm.bus.connect({.vp = vm.vp}); // now the bus knows what the host offers
    problem = co_await use_devices(vm, where, say);
  } catch (const vtr::failure& failed) {
    problem = failed.what();
  }
  try {
    (void)co_await vm.controller.stop();
  } catch (const vtr::failure&) {
    // The host still has the controller's memory. Leaving the bus asks for all of it.
  }
  (void)co_await vm.bus.disconnect();
  co_return problem;
}
```

What begins with `hv::` or `vtr::` is the library's or its neighbors'. `vm_devices`,
`lend`, `ask_time` and `note` are this program's own, for you to copy.

- **The bus lists what the host offers.** `find_offer` looks for a kind of device there,
  and finds nothing when your virtual machine has none. A device needs its offer to start.
- **The memory is lent.** Every device talks through memory that it shares with the host,
  in whole pages of 4 KiB. You choose how much. Here 128 KiB carry the disk's requests and
  answers, half and half.
- **A buffer knows how full it is.** A
  [`vtr::lease`](../../libraries/core/buffer/USAGE.md) starts empty, and a read fills it.
  Above, the write sends back what the read has filled. To write a block of your own, take
  the bytes to fill from `buffer.append(disk.geometry().block_size)`. An empty buffer is
  an invalid argument.
- **`disk.geometry()` tells the size:** `block_count`, and `block_size`, mostly 512 bytes
  and sometimes 4096.
- **The `bool` that `(void)` drops** is false only when a cancel token ended the call. We
  gave none.
- **A disk that is not ours stays as it is.** The program looks for its own word before it
  writes. A virtual machine often starts from a disk of the same controller.
- **`flush` makes it last.** Without it, a written block may be in the host's memory only.

To do something else meanwhile, start a second task with `spawn`, as
[`executor`'s guide](../../libraries/io/executor/USAGE.md#leave-something-running-and-stop-it-in-the-end)
shows.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Run it on Hyper-V

The program stays as it is. In the place of the simulated PC comes the real hypervisor,
and your start-up code makes this:

<!-- example: examples/hyperv_machine.cpp#machine -->
```cpp
// Pages that the hypervisor reads and writes for as long as the machine runs.
hv::page call_page, clock_page, message_page, event_page;
// What the host told of the time. Its clock runs on from one hyperv_machine to the next.
std::optional<hv::host_time> told;

// One processor's side of Hyper-V, from the bottom up. Throws a vtr::failure that names what is
// missing, on another hypervisor for example.
struct hyperv_machine {
  hv::features offered = hv::require_hyperv();
  hv::hypercall_page calls{offered, call_page};
  hv::reference_clock clock{offered, clock_page};
  std::uint32_t vp = hv::vp_index(offered);
  hv::synic interrupts{offered, message_page, event_page};
  hv::idle_source idle{offered, clock, interrupts}; // sleeps until an interrupt or a deadline
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  hv::vmbus_interrupts channels{interrupts};
  std::array<hv::offer_slot, 32> offers; // room for what the host offers,
  std::array<hv::gpadl_slot, 8> shares;  // and for the pieces of memory that we lend it
  hv::vmbus bus{loop, calls, interrupts, offers, shares};
  hv::storvsc controller{loop, bus, channels};
  vtr::exec::interrupt_source arrivals{loop}; // knows of an interrupt that came before the sleep

  // The bus interrupts on `line`, one of the 64 that hal/x86_64 has for devices.
  explicit hyperv_machine(unsigned line) {
    vtr::x86_64::set_interrupt_sink(&arrivals);
    interrupts.enable_source(hv::vmbus_source,
                             static_cast<std::uint8_t>(vtr::x86_64::msi_vector_base + line));
  }
  ~hyperv_machine() { vtr::x86_64::set_interrupt_sink(nullptr); }

  // All that the loop asks for news: the bus, then the channels, then each driver.
  void run(vtr::task<void> program) {
    vtr::exec::run(loop, std::move(program), idle, arrivals, bus, channels, controller);
  }
};

vtr::task<void> diary_program(vm_devices& vm, hv::scsi_address where, say_times say,
                              const char*& problem) {
  problem = co_await write_diary(vm, where, say);
}

// Keeps the diary on the disk at `where`. Returns what went wrong, or a null pointer.
const char* keep_diary(hv::scsi_address where, say_times say) {
  try {
    hyperv_machine m(0);
    vm_devices vm{m.loop, m.bus, m.channels, m.controller, m.vp, told};
    const char* problem = nullptr;
    m.run(diary_program(vm, where, say, problem));
    return problem;
  } catch (const vtr::failure& failed) {
    return failed.what();
  }
}
```

Your start-up code is one that boots from UEFI, such as
[`x86_64-uefi`](../../platforms/x86_64-uefi/README.md). `keep_diary({.lun = 1}, say)` is
then the whole program. The members of `hyperv_machine` are in the order in which they
need each other, so keep it.

Three things are easy to miss:

- **`told` outlives the machine.** The host tells the time once in 5 seconds, whoever asks.
  A second `hyperv_machine` in the same boot would have to wait for it.
- **The clock and the sleep belong together.** A loop on another clock would set its alarm
  for the wrong time.
- **Everything that you use has its place in `run`.** A device that is not there never
  hears its answers, and after a while you read "VMBus: the host did not answer in time".

In Hyper-V, make a virtual machine of generation 2, switch Secure Boot off, and give it
the image as its first disk.
[These steps](../../platforms/x86_64-uefi/README.md) make the disk of an image, and give
the machine the serial port on which its text comes out. The diary is a second disk of the
same controller, at location 1, which is `.lun = 1` above. It starts with `switched`, and
the rest is zeros. On Linux `printf switched > diary.img` and `truncate -s 1M diary.img`
make one, and `qemu-img convert -O vhdx diary.img diary.vhdx` makes a VHDX file of it. We
have not yet tried such a file on Hyper-V.

What a test of this repository boots is this same code on QEMU, which can pretend to be
Hyper-V but has neither the time nor the disks. The program says what it misses:

<!-- expected: ../../platforms/x86_64-uefi/hyperv.cmake#guides_hyperv_qemu -->
```text
no diary: the host offers no time
```

A real Hyper-V has run it too. The diary was then on the disk that the machine starts
from, and after a reset it told the time before. The network has run there in other
programs: [its support page](../../platforms/support/hyperv-x86_64.md) has the logs.

### What it allocates

- **To read, write, flush, receive or send, nothing.** `co_await disk.read_blocks(...)`
  waits in the frame of the coroutine that calls it, and has none of its own.
- **To start or stop something, coroutine frames.** `connect`, `start`, `stop`, `open` and
  the like are coroutines of the library. In the image above, made with Clang 20, each
  takes 230 to 1,310 bytes, and gives them back when it is done. `read_host_time` has the
  largest. `find_disks`, which lists a controller's disks, has 2,384 with GCC 14.
- **The rest is yours.** Rings, buffers and the bus's tables are the arrays that you pass
  in.

The frames come from the heap. You can keep those of your own coroutines elsewhere, as
[`coro`'s guide](../../libraries/core/coro/USAGE.md#keep-the-frames-in-memory-of-your-own)
shows, but not yet those of this library.

## Get on the network

The network adapter starts as the disk controller does, with more memory: the frames that
arrive wait there for you. And it can go away. Somebody unplugs it in the settings of the
virtual machine while your program runs, and perhaps adds another. So start it in a loop:

<!-- example: examples/hyperv_adapter.cpp#adapter -->
```cpp
namespace hv = vtr::hyperv;

constexpr std::size_t pages(std::size_t bytes) { return (bytes + 4095) / 4096; }

// The memory of an adapter. Make it static, because a host that stops answering keeps it.
struct adapter_memory {
  static constexpr std::size_t ring_bytes = 32 * 4096; // one to the host, and one from it
  static constexpr std::size_t receive_bytes = 128 * 4096;
  static constexpr auto slots = hv::netvsc_slots::most(ring_bytes, receive_bytes);

  std::array<hv::page, pages(2 * ring_bytes)> rings;
  std::array<hv::page, pages(receive_bytes)> receive;
  std::array<hv::page, pages(slots.work_bytes())> work;
  std::array<hv::page, pages(slots.record_bytes())> records;

  hv::netvsc_memory lend() {
    const auto all = [](auto& part) {
      return vtr::lease::borrow(std::as_writable_bytes(std::span(part)));
    };
    return {all(rings), all(receive), all(work), all(records)};
  }
};

// Your program goes here. This one tells of each frame, until `stop` or the adapter's end, which
// throws.
vtr::task<void> use(hv::netvsc& card, vtr::io::cancel_token stop) {
  const auto& mac = card.mac().bytes;
  std::printf("adapter ...:%02x:%02x, link %s\n", static_cast<unsigned>(mac[4]),
              static_cast<unsigned>(mac[5]), card.link_up() ? "up" : "down");
  static std::array<std::byte, 2048> buffer;
  while (!stop.requested()) {
    const auto got = co_await card.receive(vtr::lease::borrow(buffer), stop);
    if (got.status) // or it was longer than the buffer, or we are to stop
      std::printf("a frame of %d bytes\n", static_cast<int>(got.buffer.size()));
  }
}

// Uses the host's network adapter for as long as there is one, and then waits for the next, until
// `stop`. Ends, or throws a vtr::failure, when the host keeps the memory of an adapter that is
// gone. Nobody may use that memory then, until bus.disconnect() has got it back.
vtr::task<void> keep(hv::netvsc& card, hv::vmbus& bus, std::uint32_t vp, adapter_memory& memory,
                     vtr::exec::executor& loop, vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    const auto offer =
        co_await bus.wait_offer(hv::network_class, 0, vtr::time::instant::max(), stop);
    if (!offer)
      co_return; // stopped
    try {
      const hv::netvsc_config settings{
          .vp = vp, .out_ring_bytes = memory.ring_bytes, .slots = memory.slots};
      if (co_await card.start(*offer, memory.lend(), settings, stop))
        co_await use(card, stop);
    } catch (const vtr::failure& failed) {
      std::printf("the adapter ended: %s\n", failed.what());
    }
    (void)co_await card.stop();
    (void)co_await loop.sleep_for(vtr::time::seconds(1), stop); // one that fails at once, too
    if (bus.withheld_pages() != 0)
      co_return; // the host has not said that it is done with them
  }
}
```

In this run one frame comes, the adapter is taken away, and seven seconds later there is a
new one:

<!-- output: examples/hyperv_adapter.out -->
```text
adapter ...:02:03, link up
a frame of 60 bytes
the adapter ended: VMBus: the channel is closed
adapter ...:02:04, link up
a frame of 1514 bytes
```

- **`receive` swaps buffers.** You give it an empty one and get it back with one Ethernet
  frame in it. Those that come meanwhile wait, some 250 of them with this much memory.
  After that they are lost.
- **`try_transmit(frame)` does not wait.** It takes the buffer, and gives it back to its
  pool once the host has sent it. When there is no room it says `no_buffer_space`.
- **The next adapter may have another address.** Ask `mac()` again after each start.

For addresses and sockets, put a `vtr::net::stack` on it, as
[`virtio`'s guide](../virtio/USAGE.md#get-on-the-network) does with its card. The stack
has to learn of a new address too.
[`hyperv_adapter.hpp`](../../platforms/web-host/hyperv/include/vtr/web_host/hyperv_adapter.hpp)
does all that for this repository's web servers. It also goes on, with other memory, when
the host has kept some.

## When it goes wrong

A failed request throws a `vtr::failure`, whose `what()` says what happened. These are
seven hosts, and what the diary makes of them:

<!-- example: examples/hyperv_faults.cpp#hosts -->
```cpp
simulated_pc good("switched"), other("somebody"), bare("switched"), mute("switched"),
    empty("switched"), worn("switched"), stuck("switched");
bare.host.absent = true;        // a hypervisor without the bus
mute.time.silent = true;        // a time service that says nothing
empty.controller.detach(1);     // no disk at unit 1
worn.disk.refuses_flush = true; // a disk that cannot keep what it is told
stuck.controller.mute = {7};    // a controller that does not answer our first question
```

<!-- output: examples/hyperv_faults.out -->
```text
good:           written, after 0 s
another's disk: the disk is somebody else's, left alone, after 0 s
no bus:         VMBus: the host has none, after 0 s
no time:        VMBus: the host did not answer in time, after 10 s
no disk:        StorVSC: no disk at this address, after 0 s
worn disk:      I/O failure, after 0 s
stuck:          VMBus: the host did not answer in time, after 10 s
```

What else `read_blocks`, `write_blocks` and `flush` can answer is in `.status`: no room
for one more request just now, or that you canceled. `raise_failure` throws those as well.

- **Every question has a time limit.** Mostly it is 10 seconds. Whatever a disk is asked
  has 180, and up to 45 more, because a busy host can take that long; `stop` then gives it
  30 more. `disconnect` waits 100. The settings of `connect` and `start` change these:
  `.request_timeout = vtr::time::seconds(20)`.
- **"The channel is closed", or "not connected" from a disk:** the device is gone. Each
  request fails from then on. Call `stop`, wait for an offer with `wait_offer`, `start`
  again, and `open` the disks again.
- **After a failed write or flush, write again** everything since the last flush that
  succeeded. Reading proves nothing: the new block may come from a memory that a power cut
  empties. A block may also be new in part.
- **One request that runs out of time ends the controller with all its disks.** The host
  could still carry out the late write, on top of a newer one. `stop` it, `start` it, and
  open the disks again.
- **The host can keep your memory.** Then `stop` throws, or, when the device was taken
  away, returns without it. The host may still write there, so do not lend it again, and
  do not free it: that is why it is static above. `bus.withheld_pages()` counts it, and
  `bus.disconnect()` gets it back. If that throws too, restart the machine.

On another hypervisor `require_hyperv` throws first, and the same program says:

<!-- expected: ../../platforms/x86_64-uefi/hyperv.cmake#guides_hyperv_absent_qemu -->
```text
not running on Hyper-V
```

A program that has another way instead asks `hv::discover()`, which gives an empty
`std::optional` there.

## Testing your program

The simulated host is part of the library, in `vtr/hyperv/testing/`. This is the PC of the
first program:

<!-- example: examples/simulated_pc.hpp#pc -->
```cpp
struct simulated_pc {
  hv::testing::hypervisor hypervisor;
  hv::testing::virtual_loop clock; // stands still, until a program waits
  hv::testing::vmbus_host host{hypervisor, clock};
  hv::testing::time_service time{host, clock};
  hv::testing::storvsp controller{host};
  hv::testing::scsi_disk disk; // 256 blocks of 512 bytes, all zeros

  // The virtual machine has its disk at unit 1, and block 0 starts with `mark`.
  explicit simulated_pc(std::string_view mark) {
    host.add(time.device);
    host.add(controller.device);
    controller.attach(disk, 1);
    std::ranges::copy(std::as_bytes(std::span(mark)), disk.stable.begin());
  }

  // Switches the virtual machine on, and off again when `program` has ended. What the start-up
  // code of an image makes is made here.
  template <class Program>
  void run(Program program) {
    static hv::page messages, events;
    const hv::features everything{.privileges = ~0ull, .direct_timers = true};
    hv::basic_synic<hv::testing::access> interrupts(everything, messages, events, {&hypervisor});
    interrupts.enable_source(hv::vmbus_source, 0x40);
    vtr::exec::executor loop{vtr::time::clock_ref(clock)};
    hv::vmbus_interrupts channels(interrupts);
    std::array<hv::offer_slot, 8> offers;
    std::array<hv::gpadl_slot, 4> shares;
    hv::vmbus bus(loop, host, interrupts, offers, shares);
    hv::storvsc disks(loop, bus, channels);
    std::optional<hv::host_time> told;
    vm_devices vm{loop, bus, channels, disks, 0, told};
    vtr::exec::run(loop, program(vm), clock, bus, channels, disks);
  }
};
```

- **Time is simulated too.** Its clock jumps to the next event, so the test with the 10
  seconds above takes no time. `clock.after(vtr::time::seconds(20), [&] { ... })` makes
  something happen while the program runs.
- **It breaks on request.** Hold an answer back (`controller.hold`), take a device away
  and give it back (`host.rescind(controller.device)`, `host.add(controller.device)`),
  refuse a flush, cut the power (`disk.lose_power()`).
- **It watches you.** What a guest must not do, such as changing a frame that is still
  being sent, is a line in `host.violations`. Check that it is empty at the end.
- **There is a network too:** `netvsp`, in the
  [adapter's example](examples/hyperv_adapter.cpp).

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `inline hv::page time_memory[4], disk_memory[32], block_memory[1];` breaks 1: you choose
  sizes that you cannot know. Wanted: `controller.start(*offer, pages)`, which takes what
  it needs.
- `vtr::exec::run(loop, std::move(program), idle, arrivals, bus, channels, controller);`
  breaks 1: seven things that every program makes in the same way. Wanted:
  `hv::machine m(line);` and `m.run(program, controller);`.
- `{.vp = vm.vp, .out_ring_bytes = sizeof(disk_memory) / 2}` breaks 1: the bus knows the
  processor already, and half and half is what everybody takes. Wanted: no options.
- `vtr::io::raise_failure(read.status.error());` breaks 1: a line for the one case that a
  small program never has. Wanted: `co_await io::must(...)`.
- `mute.time.silent = true;` breaks 2: this failure and the last one of the list have the
  same text, "VMBus: the host did not answer in time". Wanted: the name of the device.
- `vtr::task<void> keep(hv::netvsc& card, hv::vmbus& bus, std::uint32_t vp, adapter_memory& memory,`
  breaks 4: every program with a network writes this loop. Wanted: `hv::kept_adapter`,
  made from the one of the web servers.
- "Of the integration services: all but the time (shutdown" breaks 4, and is from the
  [README](README.md#not-supported): the program does not hear that somebody wants to shut
  the machine down, and the host can only cut the power. Wanted:
  `co_await hv::shutdown_requested(...)`.
