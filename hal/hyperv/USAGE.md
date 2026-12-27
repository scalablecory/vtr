# hyperv: a virtual machine on Hyper-V, without Windows or Linux in it

Your program boots by itself in a virtual machine of Hyper-V, the hypervisor in Windows.
No operating system is under it, so nobody has drivers for the disk and the network. Those
of a PC would not help: Hyper-V has a bus of its own, the VMBus, and a clock and
interrupts of its own. This library speaks to all of them. It gives you a disk whose
blocks you read and write with `co_await`, a network card that is still there when
somebody has changed the adapter, the time of day from the host, and the host's word when
the machine is to go off.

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
| Hyper-V, generation 2 | the disk, the network adapter and the time: tried on one PC, with one version of Windows |
| Hyper-V, generation 1 | not tried; our images need UEFI, which it has not |
| Hyper-V on a Windows Server | not tried |
| Azure | not tried |
| Hyper-V on Arm | no |
| QEMU with KVM, which can pretend to be Hyper-V | the clock, the sleep and the bus; it has no disk, network or time there |
| VirtualBox, VMware | no: they have other devices |

These have been seen only on the simulated host that comes with this library: a host that
is late, silent or wrong, every other version of Hyper-V, `kept_adapter` and
`shutdown_requested`.

## A first program

A machine that writes on its disk when it was switched on. The time comes from the host,
because a virtual machine has slept through everything since the last time. Here it is
switched on twice on your PC, on a simulated host that comes with this library.

<!-- example: examples/hyperv_first.cpp -->
```cpp
// A virtual machine that writes on its disk when it was switched on, switched on twice. The host
// here is a simulated one; in the virtual machine it is the real Hyper-V.
#include "boot_diary.hpp"
#include "simulated_pc.hpp"

#include <chrono>
#include <cstdio>
#include <format>
#include <string>

namespace {

std::string in_words(std::int64_t seconds) {
  return std::format("{:%F %T}", std::chrono::sys_seconds(std::chrono::seconds(seconds)));
}

void say(std::int64_t now, std::int64_t before) {
  std::printf("switched on at %s UTC, ", in_words(now).c_str());
  if (before == 0)
    std::puts("and never before");
  else
    std::printf("and before that at %s\n", in_words(before).c_str());
}

void switch_on(simulated_pc& pc) {
  hv::testing::machine vm(pc.host);
  hv::storvsc controller(vm);
  if (!vm.run(write_diary(vm, controller, {.lun = 1}, &say), controller))
    std::puts("the disk is somebody else's, left alone");
}

} // namespace

int main() {
  simulated_pc pc("switched"); // the word that makes the disk ours
  switch_on(pc);
  pc.clock.follow(pc.clock.now() + vtr::time::seconds(9 * 3600)); // nine hours later
  switch_on(pc);
}
```

It prints:

<!-- output: examples/hyperv_first.out -->
```text
switched on at 2026-12-11 14:40:01 UTC, and never before
switched on at 2026-12-11 23:40:01 UTC, and before that at 2026-12-11 14:40:01
```

The work is in `write_diary`, which asks for the time, starts the disk controller and uses
a disk:

<!-- example: examples/boot_diary.hpp#diary -->
```cpp
namespace hv = vtr::hyperv;

// Writes `now` into the disk's block 0, after the word "switched", and returns what was there.
// Nothing, and nothing written, for a disk without that word: it is somebody else's.
inline vtr::task<std::optional<std::int64_t>> note(hv::storvsc_disk& disk, std::int64_t now,
                                                   vtr::lease page) {
  auto read = co_await vtr::io::must(disk.read_blocks(0, 1, std::move(page)));
  std::byte* block = read.buffer.bytes().data();
  if (std::memcmp(block, "switched", 8) != 0)
    co_return std::nullopt;

  const auto before = static_cast<std::int64_t>(vtr::load_le64(block + 8));
  vtr::store_le64(block + 8, static_cast<std::uint64_t>(now));
  co_await vtr::io::must(disk.write_blocks(0, std::move(read.buffer)));
  co_await vtr::io::must(disk.flush()); // now a power cut cannot undo it
  co_return before;
}

using say_times = void (*)(std::int64_t now, std::int64_t before); // before: 0 for never

// Tells `say` when the machine was switched on, and when the time before: seconds since 1970, as
// the host believes them. Returns false for a disk that is somebody else's.
inline vtr::task<bool> write_diary(hv::guest& vm, hv::storvsc& controller, hv::scsi_address where,
                                   say_times say) {
  const hv::host_time time = co_await hv::read_host_time(vm);
  const std::int64_t now = time.unix_ns_at(vm.loop().now()) / 1'000'000'000;

  co_await controller.start(vm.first(hv::scsi_class));
  hv::storvsc_disk disk(controller, where);
  co_await disk.open(vm);
  const auto before = co_await note(disk, now, vm.pages(1));
  if (before)
    say(now, *before);
  co_return before.has_value();
}
```

What begins with `hv::` or `vtr::` is the library's or its neighbors'. `note` and
`write_diary` are this program's own, for you to copy.

- **`vm` is the machine.** It has the loop that your coroutines run on, the devices that
  the host offers, and memory to share with them. A program takes it as `hv::guest&`, and
  so runs on the simulated host and on the real one.
- **`vm.run(program, controller)` does what belongs around a program.** It greets the
  host, runs yours, stops the devices and says goodbye, also when the program throws. Then
  you get what the program returned.
- **Make the machine before its devices,** as here, so that it is destroyed after them.
- **Name each device in `run`.** One that you leave out never hears its answers: after a
  while you read "the disk controller did not answer in time".
- **`vm.first(hv::scsi_class)` is the first disk controller.** When the machine has none,
  `start` throws and says so.
- **`io::must` gives what was read, or throws.** Without it you get a status to look at.
  For a single request there is nothing else to do with it.
- **A buffer knows how full it is.** A
  [`vtr::lease`](../../libraries/core/buffer/USAGE.md) such as `vm.pages(1)` starts empty,
  and a read fills it. Above, the write sends back what the read has filled. To write a
  block of your own, take the bytes to fill from
  `buffer.append(disk.geometry().block_size)`. An empty buffer is an invalid argument.
- **`disk.geometry()` tells the size:** `block_count`, and `block_size`, mostly 512 bytes
  and sometimes 4096.
- **A disk that is not ours stays as it is.** The program looks for its own word before it
  writes. A virtual machine often starts from a disk of the same controller.
- **`flush` makes it last.** Without it, a written block may be in the host's memory only.

To do something else meanwhile, start a second task beside the first, as `live_until_told`
[below](#get-on-the-network) does.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Run it on Hyper-V

The program stays as it is. In the place of the simulated machine comes the real one:

<!-- example: examples/hyperv_machine.cpp#machine -->
```cpp
// Keeps the diary on the disk at `where`. Returns what went wrong, or a null pointer.
const char* keep_diary(hv::scsi_address where, say_times say) {
  try {
    hv::machine vm; // throws on another hypervisor, and says what is missing
    hv::storvsc controller(vm);
    if (vm.run(write_diary(vm, controller, where, say), controller))
      return nullptr;
    return "the disk is somebody else's, left alone";
  } catch (const vtr::failure& failed) {
    return failed.what(); // "the disk controller did not answer in time"
  }
}
```

Your start-up code is one that boots from UEFI, such as
[`x86_64-uefi`](../../platforms/x86_64-uefi/README.md). `keep_diary({.lun = 1}, say)` is
then the whole program.

`hv::machine` sets the processor up for Hyper-V: its clock, its interrupts and its sleep.
The bus interrupts on line 0, unless you say `hv::machine vm(3)`. Make one at a time, on
one processor. With several processors, or another clock, make the parts yourself:
[`machine.hpp`](include/vtr/hyperv/machine.hpp) lists them in their order.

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

A real Hyper-V, that of Windows 11, has run it once (2026-12-26), with the diary on the
disk that the machine starts from: "switched on at 1798357282", in seconds since 1970. An
earlier form of it was started twice there, and told the time before. The network adapter
has run there in other programs:
[its support page](../../platforms/support/hyperv-x86_64.md) has the logs.

### What it allocates

- **To read, write, flush, receive or send, nothing.** `co_await disk.read_blocks(...)`
  waits in the frame of the coroutine that calls it, and has none of its own.
- **A device takes its memory from the machine,** in pages of 4 KiB from the page heap,
  and gives it back when it stops:

  | | pages | the object |
  | --- | --- | --- |
  | `hv::machine` | 4, and one at a time for what the host offers | 1.9 KB |
  | `hv::storvsc` | 32, or twice `ring_pages` in its options | 9.8 KB |
  | `hv::kept_adapter` | 464 while there is an adapter, fewer by its options | 1.0 KB |
  | `hv::shutdown_requested` | 5 while it waits | |

- **To start or stop something, coroutine frames.** `run`, `start`, `open` and the like
  are coroutines of the library. In the image above, made with Clang 20, each takes 56 to
  1,328 bytes, and gives them back when it is done. `read_host_time` has the largest. With
  GCC 14 `find_disks`, which lists a controller's disks, has 2,384.
- **No memory is said at once,** as `vtr::out_of_space`. The frames for the end of a run
  are taken before your program begins, so a machine that runs out of memory still stops
  its devices.

The frames come from the heap. You can keep those of your own coroutines elsewhere, as
[`coro`'s guide](../../libraries/core/coro/USAGE.md#keep-the-frames-in-memory-of-your-own)
shows, but not yet those of this library.

## Get on the network

A network adapter can go away. Somebody unplugs it in the settings of the virtual machine
while your program runs, and perhaps adds another. `hv::kept_adapter` is a network card
that stays: without an adapter its cable is out, and it starts the next one by itself.
This machine tells what comes over the network, until the host wants it to go:

<!-- example: examples/adapter_life.hpp#adapter -->
```cpp
namespace hv = vtr::hyperv;

using print_line = void (*)(const char* format, ...);

// Tells of each frame until `stop`. The adapter may be taken away meanwhile, and another added.
inline vtr::task<void> tell_frames(hv::kept_adapter& card, print_line print,
                                   vtr::io::cancel_token stop) {
  static std::array<std::byte, 2048> buffer;
  try {
    while (!stop.requested()) {
      const auto got = co_await card.receive(vtr::lease::borrow(buffer), stop);
      if (got.status) // or it was longer than the buffer, or we are to stop
        print("a frame of %u bytes\n", static_cast<unsigned>(got.buffer.size()));
    }
  } catch (const vtr::io_failure& lost) {
    print("no network until the next start: %s\n", lost.what()); // the machine goes on without
  }
}

inline vtr::task<void> tell_cable(hv::kept_adapter& card, vtr::exec::executor& loop,
                                  print_line print, vtr::io::cancel_token stop) {
  try {
    while (const auto in = co_await vtr::io::link_change(card, loop, stop)) {
      const auto& mac = card.mac().bytes;
      if (*in)
        print("the network is there, as ...:%02x:%02x\n", static_cast<unsigned>(mac[4]),
              static_cast<unsigned>(mac[5]));
      else
        print("no network: %s\n", card.why_gone());
    }
  } catch (const vtr::io_failure&) {
    // There is none until the next start, as tell_frames says.
  }
}

inline vtr::task<hv::power_wish> live_until_told(hv::guest& vm, hv::kept_adapter& card,
                                                 print_line print, vtr::exec::open_scope& beside) {
  beside.start(tell_frames(card, print, beside.token()));
  beside.start(tell_cable(card, vm.loop(), print, beside.token()));
  const hv::power_wish wish = co_await hv::shutdown_requested(vm);
  beside.cancel();
  co_return wish;
}

// Until the host asks the machine to go off or to start again, and nothing else ends it. Whoever
// calls this has promised to do it then: the host has our yes.
inline vtr::task<hv::power_wish> live(hv::guest& vm, hv::kept_adapter& card, print_line print) {
  co_return co_await vtr::exec::with_scope(
      [&](vtr::exec::open_scope& beside) { return live_until_told(vm, card, print, beside); });
}
```

In an image this is the machine's whole life:

<!-- example: examples/hyperv_life.cpp#life -->
```cpp
// The machine's whole life. `restart` and `switch_off` are the board's and do not return: on
// platforms/x86_64-uefi, vtr::platform::reset() and vtr::platform::finish(0).
void machine_life(print_line print, void (*restart)(), void (*switch_off)()) {
  auto wish = hv::power_wish::off;
  try {
    hv::machine vm; // throws on another hypervisor, and says what is missing
    hv::kept_adapter card(vm);
    wish = vm.run(live(vm, card, print), card);
    if (const char* trouble = vm.trouble()) // as we left the host's bus
      print("%s\n", trouble);
  } catch (const vtr::failure& failed) {
    print("%s\n", failed.what()); // no machine, no bus or no memory: there is nothing to wait for
  }
  if (wish == hv::power_wish::restart)
    restart();
  switch_off();
}
```

And on your PC, with somebody who clicks in the settings meanwhile:

<!-- example: examples/hyperv_adapter.cpp#desk -->
```cpp
sim::hypervisor hypervisor;
sim::virtual_loop clock;
sim::vmbus_host host(hypervisor, clock);
sim::netvsp first(host), second(host);
second.mac[5] = 4;
sim::shutdown_service power(host);
host.add(first.device);
host.add(power.device);

const auto at = [&](int seconds, auto what) { clock.after(vtr::time::seconds(seconds), what); };
at(1, [&] { first.arrive(sim::frame_bytes(60)); });
at(2, [&] { host.rescind(first.device); }); // somebody removes the adapter
at(9, [&] { host.add(second.device); });    // and adds another
at(10, [&] { second.arrive(sim::frame_bytes(1514)); });
at(20, [&] { power.ask(sim::shutdown_service::restart); });

sim::machine vm(host);
hv::kept_adapter card(vm);
const hv::power_wish wish = vm.run(live(vm, card, &print), card);
std::puts(wish == hv::power_wish::restart ? "starting again" : "switching off");
```

It prints:

<!-- output: examples/hyperv_adapter.out -->
```text
the network is there, as ...:02:03
a frame of 60 bytes
no network: the network adapter was taken away
the network is there, as ...:02:04
a frame of 1514 bytes
starting again
```

- **`receive` swaps buffers.** You give it an empty one and get it back with one Ethernet
  frame in it. It goes on waiting while there is no adapter. Frames that come while nobody
  receives wait too, some 670 of them. After that they are lost.
- **`try_transmit(frame)` does not wait.** It takes the buffer, and gives it back to its
  pool once the host has sent it. When there is no room it says `no_buffer_space`. Without
  an adapter the frame is lost, as with a cable that is out, and `frames_lost()` counts
  it.
- **The next adapter may have another address.** Ask `mac()` again when the cable is in.
- **An adapter that fails is started again** after a second, then after 2, 4 and so on, up
  to a minute. `why_gone()` says what happened to the last one.
- **`receive` throws only when there is no hope left:** the host still offers the adapter,
  and does not give its memory back. The machine above says so and goes on without a
  network. The next `run` tries again.

For addresses and sockets, put a `vtr::net::stack` on it, as
[`virtio`'s guide](../virtio/USAGE.md#get-on-the-network) does with its card. The stack
has to learn of a new address too.

### When the machine is to go off

`shutdown_requested` returns when somebody chooses "Shut Down" in Hyper-V Manager, or runs
`Stop-VM`. It gives `restart` when a management program asks for that.

- **By then the host has our yes, and you keep that promise.** End your work, and then
  switch the machine off or start it again. The host does not do it for you.
- **Return the wish from your program**, as `live` does. Then `run` returns it even when
  the last work throws, and `vm.trouble()` says what failed.
- **"Turn Off", "Reset" and `Restart-VM` ask nobody.** They cut the power. What has to
  last through that is written and flushed before.

## When it goes wrong

What fails throws a `vtr::failure`, whose `what()` says what happened and names the
device. One `catch` around the machine is enough:

<!-- example: examples/hyperv_faults.cpp#catch -->
```cpp
try {
  hv::testing::machine vm(pc.host);
  hv::storvsc controller(vm);
  const bool ours = vm.run(write_diary(vm, controller, {.lun = 1}, &say), controller);
  std::fputs(ours ? "written" : "the disk is somebody else's", stdout);
} catch (const vtr::failure& failed) {
  std::fputs(failed.what(), stdout);
}
```

These are eight hosts, and what the diary makes of them:

<!-- example: examples/hyperv_faults.cpp#hosts -->
```cpp
simulated_pc good("switched"), other("somebody"), bare("switched"), mute("switched"),
    empty("switched"), worn("switched"), stuck("switched"), dead("switched");
bare.host.absent = true;        // a hypervisor without the bus
mute.time.silent = true;        // a time service that says nothing
empty.controller.detach(1);     // no disk at unit 1
worn.disk.refuses_flush = true; // a disk that cannot keep what it is told
stuck.controller.mute = {7};    // a controller that does not answer our first question
dead.controller.mute = {7};     // the same, and a host that does not let the machine go either
dead.host.mute = {hv::channel_message_type::unload};
```

<!-- output: examples/hyperv_faults.out -->
```text
good:           written, after 0 s
another's disk: the disk is somebody else's, after 0 s
no bus:         VMBus: the host has none, after 0 s
no time:        the host's clock did not answer in time, after 10 s
no disk:        StorVSC: no disk at this address, after 0 s
worn disk:      I/O failure, after 0 s
stuck:          the disk controller did not answer in time, after 10 s
dead:           the disk controller did not answer in time, after 11 s
```

- **Every question has a time limit.** Mostly it is 10 seconds. Whatever a disk is asked
  has 180, and up to 45 more, because a busy host can take that long. A change for a disk
  controller: `controller.start(place, {.request_timeout = vtr::time::seconds(20)})`.
- **Saying goodbye can take 100 seconds,** because a host may write its disks out first.
  When your program failed, or the host has just been silent, it gets one second, so that
  you read the reason soon. That is the eighth host above.
- **`run` throws only what your program threw,** or what kept it from beginning. What went
  wrong after a program that ended well is in `vm.trouble()`, a text or null.
- **"Not connected" from a disk:** its controller is gone. Each request fails from then
  on. `co_await controller.stop()`, start it again with `vm.first(hv::scsi_class)`, and
  open the disks again.
- **After a failed write or flush, write again** everything since the last flush that
  succeeded. Reading proves nothing: the new block may come from a memory that a power cut
  empties. A block may also be new in part.
- **One request that runs out of time ends the controller with all its disks.** The host
  could still carry out the late write, on top of a newer one. Stop it, start it, and open
  the disks again.
- **The host can keep your memory,** and may still write there. The machine then lends it
  to nobody else, and gets it back when the host says goodbye, now or in a later `run`.
  Until then you have that much less. If `trouble()` still speaks of it after that, only a
  restart of the machine helps. So keep `vm` for the next try; one that is destroyed
  before loses the memory.

On another hypervisor `hv::machine` throws first, and the same program says:

<!-- expected: ../../platforms/x86_64-uefi/hyperv.cmake#guides_hyperv_absent_qemu -->
```text
no diary: not running on Hyper-V
```

A program that has another way instead asks `hv::discover()`, which gives an empty
`std::optional` there.

## Testing your program

The simulated host is part of the library, in `vtr/hyperv/testing/`. This is the PC of the
first program:

<!-- example: examples/simulated_pc.hpp#pc -->
```cpp
struct simulated_pc {
  vtr::hyperv::testing::hypervisor hypervisor;
  vtr::hyperv::testing::virtual_loop clock; // stands still, until a program waits
  vtr::hyperv::testing::vmbus_host host{hypervisor, clock};
  vtr::hyperv::testing::time_service time{host, clock};
  vtr::hyperv::testing::storvsp controller{host};
  vtr::hyperv::testing::scsi_disk disk; // 256 blocks of 512 bytes, all zeros

  // The virtual machine has its disk at unit 1, and block 0 starts with `mark`.
  explicit simulated_pc(std::string_view mark) {
    host.add(time.device);
    host.add(controller.device);
    controller.attach(disk, 1);
    std::ranges::copy(std::as_bytes(std::span(mark)), disk.stable.begin());
  }
};
```

`hv::testing::machine vm(pc.host)` is then a machine on it, and takes the same program.

- **Time is simulated too.** Its clock jumps to the next event, so the test with the 10
  seconds above takes no time. `clock.after(vtr::time::seconds(20), [&] { ... })` makes
  something happen while the program runs.
- **It breaks on request.** Hold an answer back (`controller.hold`), take a device away
  and give it back (`host.rescind(controller.device)`, `host.add(controller.device)`),
  refuse a flush, cut the power (`disk.lose_power()`), or leave the machine without memory
  (`vm.no_memory`).
- **It watches you.** What a guest must not do, such as giving memory back that the host
  still has, is a line in `host.violations`. Check that it is empty at the end, and that
  `vm.pages_out()` is 0.
- **There is a network and a shutdown service too:** `netvsp` and `shutdown_service`, in
  the [adapter's example](examples/hyperv_adapter.cpp).

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `if (vm.run(write_diary(vm, controller, where, say), controller))` breaks 2: the
  controller is named twice, and when you forget the second time, the program waits for
  ten seconds and blames the host. Wanted:
  `vm.run(write_diary(vm, controller, where, say))`, or a text that says what is missing,
  as `kept_adapter` has it.
- `static std::array<std::byte, 2048> buffer;` breaks 1: you choose a size that you cannot
  know. Wanted: `co_await card.receive(stop)`, with a buffer of the machine's.
- "Addresses, names and sockets in one object" breaks 4, and is from the
  [README](README.md#not-supported): the card moves frames, and a program that wants a
  connection puts the network together by hand. Wanted: a board for this machine, so that
  it is `net::machine net(board);`.
