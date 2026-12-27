# 0265: Drivers for firmware and hypervisors in one call

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-26)
- Date: 2026-12-26
- Phase: 12m (batches 13a to 13c, the items of `virtio`, `hyperv` and `uefi`)
- Governs: `hal/virtio/`, `hal/hyperv/`, `hal/uefi/`, `libraries/io/async-io/`, `libraries/platform/pci/`, `libraries/core/c-functions/`

## Context

The guides of these three libraries end with what their first programs do by hand (phase
12m, batches 13a to 13c): a disk of a virtual machine takes a struct of four members in
the right order, a Hyper-V machine takes thirteen, a bootable stick brings its own
`memcpy`, and after each request two lines ask whether it worked.

The owner asked for APIs improved "from the perspetive of a shippable highly concise and
understandable example" (2026-12-23), and for "a compositional layer that takes
fine-grained protocol work and exposes it with a refined mondern easy to consume API"
(2026-12-26). The rest of this record is Claude's reading. Decision 0246 has the shape of
a device that starts in one call, and decision 0261 says that each layer has its user.
This one applies both, and adds only what they leave open.

**All 13 items are built.** The programs were written first, and the calls follow from
them. The examples differ from them in small things: where they print to, for one.

## The target programs

Each stands for the file of the same name in the component's `examples/`. Includes are
left out here.

### One request at a time: `io::must`

The start counter, for any disk. Today it has three checks, each of them two lines.

```cpp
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

### A disk of a virtual machine

```cpp
// Counts this start on the first disk that says "starts: ". `line` is the message that a disk
// sends when it has an answer.
template <class Pc, class Disk, class Print>
vtr::task<void> count_on_ours(Pc& pc, Disk& disk, vtr::machine::msi_message line, Print print) {
  static std::array<std::byte, 4096> storage; // the disk writes here
  for (const vtr::pci::address place : pc.all(virtio::is_disk)) {
    try {
      disk.start(place, {.interrupt = line}); // and leaves the one before
      const unsigned starts = co_await count_start(disk, vtr::lease::borrow(storage));
      if (starts != 0) {
        print("start number %u\n", starts);
        co_return;
      }
    } catch (const vtr::failure& failed) {
      print("a disk that does not work: %s\n", failed.what()); // ours may be the next
    }
  }
  print("no disk of ours\n");
}
```

```cpp
// In the machine. The start-up code has the parts, as platforms/x86_64-uefi hands them out.
void count_start(pc_type& pc, vtr::exec::executor& time, hw::idle_source& idle,
                 vtr::exec::interrupt_source& interrupts, vtr::machine::msi_message line,
                 void (*print)(const char*, ...)) {
  virtio::disk disk(pc, time);
  vtr::exec::run(time, count_on_ours(pc, disk, line, print), idle, interrupts, disk);
}
```

```cpp
// On the desk: a machine with three disks, of which the second hangs.
int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};

  virtio::testing::sim_pc pc(world); // <vtr/virtio/testing/sim_pc.hpp>
  pc.add_disk({.text = "somebody else's"});
  pc.add_disk({.mute = true});
  pc.add_disk({.text = "starts: "});

  virtio::disk disk(pc, time);
  vtr::exec::run(time, count_on_ours(pc, disk, pc.line(0), &std::printf), world, pc, disk);
}
```

It prints, after 30 s of the made-up time, `a disk that does not work: timed out` and
`start number 1`. The network card starts likewise: `virtio::card card(pc, time, buffers)`
and `card.start(pc.first(virtio::is_card), {.interrupt = line})`.

### A Hyper-V machine that keeps a diary

```cpp
// Writes `now` into the disk's block 0, after the word "switched", and returns what was there.
// Nothing, and nothing written, for a disk without that word: it is somebody else's.
vtr::task<std::optional<std::int64_t>> note(hv::storvsc_disk& disk, std::int64_t now,
                                            vtr::lease page) {
  auto read = co_await io::must(disk.read_blocks(0, 1, std::move(page)));
  std::byte* block = read.buffer.bytes().data();
  if (std::memcmp(block, "switched", 8) != 0)
    co_return std::nullopt;

  const auto before = static_cast<std::int64_t>(vtr::load_le64(block + 8));
  vtr::store_le64(block + 8, static_cast<std::uint64_t>(now));
  co_await io::must(disk.write_blocks(0, std::move(read.buffer)));
  co_await io::must(disk.flush()); // now a power cut cannot undo it
  co_return before;
}

// Tells `say` when the machine was switched on, and when the time before.
vtr::task<void> keep_diary(hv::guest& vm, hv::storvsc& controller, say_times say) {
  const hv::host_time time = co_await hv::read_host_time(vm);
  const std::int64_t now = time.unix_ns_at(vm.loop().now()) / 1'000'000'000;

  co_await controller.start(vm.first(hv::scsi_class));
  hv::storvsc_disk disk(controller, {.lun = 1});
  co_await disk.open(vm);
  if (const auto before = co_await note(disk, now, vm.pages(1)))
    say(now, *before);
  else
    say_no_diary("the disk is somebody else's, left alone");
}
```

```cpp
// In the machine: the whole start-up.
void write_diary() try {
  hv::machine vm; // throws on another hypervisor, and says what is missing
  hv::storvsc controller(vm);
  vm.run(keep_diary(vm, controller, &say), controller);
} catch (const vtr::failure& failed) {
  say_no_diary(failed.what()); // "the disk controller did not answer in time"
}
```

```cpp
// On the desk: the same diary, on a host that is a program.
int main() {
  simulated_pc pc("switched");   // the host, its clock and one disk
  hv::testing::machine vm(pc.host);
  hv::storvsc controller(vm);
  vm.run(keep_diary(vm, controller, &say), controller);
}
```

### An adapter that comes back, and a machine that is told to go

```cpp
// Tells of each frame until `stop`. The adapter may be taken away meanwhile, and another added.
vtr::task<void> tell_frames(hv::kept_adapter& card, vtr::io::cancel_token stop) {
  static std::array<std::byte, 2048> buffer;
  try {
    while (!stop.requested()) {
      const auto got = co_await card.receive(vtr::lease::borrow(buffer), stop);
      if (got.status) // or it was longer than the buffer, or we are to stop
        std::printf("a frame of %zu bytes\n", std::size_t{got.buffer.size()});
    }
  } catch (const vtr::io_failure& lost) {
    std::printf("no network until the next start: %s\n", lost.what()); // the machine goes on
  }
}
vtr::task<void> tell_cable(hv::kept_adapter& card, vtr::exec::executor& loop,
                           vtr::io::cancel_token stop) {
  while (const auto in = co_await vtr::io::link_change(card, loop, stop))
    std::printf("the network is %s\n", *in ? "there" : card.why_gone());
}

vtr::task<hv::power_wish> live_until_told(hv::guest& vm, hv::kept_adapter& card,
                                          vtr::exec::open_scope& beside) {
  beside.start(tell_frames(card, beside.token()));
  beside.start(tell_cable(card, vm.loop(), beside.token()));
  const hv::power_wish wish = co_await hv::shutdown_requested(vm);
  beside.cancel();
  co_return wish;
}

// Until the host asks the machine to go off or to start again, and nothing else ends it.
vtr::task<hv::power_wish> live(hv::guest& vm, hv::kept_adapter& card) {
  co_return co_await vtr::exec::with_scope(
      [&](vtr::exec::open_scope& beside) { return live_until_told(vm, card, beside); });
}
```

```cpp
// The machine's whole life. We have told the host yes, so it goes whatever happens in between.
void machine_life() {
  auto wish = hv::power_wish::off;
  try {
    hv::machine vm; // throws on another hypervisor, and says what is missing
    hv::kept_adapter card(vm);
    wish = vm.run(live(vm, card), card);
    if (const char* trouble = vm.trouble()) // as we left the host's bus
      vtr::platform::print("%s\n", trouble);
  } catch (const vtr::failure& failed) {
    vtr::platform::print("%s\n", failed.what());
  }
  if (wish == hv::power_wish::restart)
    vtr::platform::reset();
  vtr::platform::finish(0); // the power goes off
}
```

Today this program is `hyperv_adapter.cpp`, whose own memory struct and restart loop are
60 lines, and which nobody can shut down in order.

### A stick with one file

```cpp
// A stick that greets, tells what computer it is in, and switches it off. The greeting is in
// greeting.txt on the stick.
namespace uefi = vtr::uefi;

// Where every failed check of vtr's ends.
extern "C" [[noreturn]] void vtr_panic_handler(const char* message, const char*,
                                               unsigned) noexcept {
  vtr::x86_64::print("stopped: %s\n", message);
  for (;;)
    vtr::x86_64::cpu::pause();
}

// The firmware starts a program here, with everything that it offers in one table.
extern "C" VTR_EFIAPI std::uint64_t efi_main(void* image, uefi::system_table* firmware) {
  uefi::firmware_console screen(firmware->con_out);
  if (const auto greeting = uefi::read_file(*firmware, image, u"greeting.txt"))
    screen.write(greeting->text());
  else
    screen.write(describe(greeting.error())); // "there is no file of this name on the stick"

  // From here on there is no firmware console, no file and no memory from the firmware.
  const auto taken = uefi::take_computer(*firmware, image);
  vtr::x86_64::console_init();
  if (!taken)
    vtr::x86_64::print("the firmware keeps the computer: %s\n", describe(taken.error()));
  else if (const auto memory = uefi::validate(taken->memory))
    vtr::x86_64::print("memory: %u MiB are free, in %u pieces\n",
                       static_cast<unsigned>(memory->conventional_bytes >> 20),
                       memory->conventional_regions);
  else
    vtr::x86_64::print("memory: %s\n", describe(memory.error()));
  firmware->runtime->reset_system(uefi::runtime_services::shutdown); // does not return
}
```

The clock and the screen stay in the example as they are today. In CMake:
`vtr_uefi_image(NAME stick SOURCES uefi_first.cpp DEPS uefi x86_64 c-functions FILES
greeting.txt)`.

## The owner's three questions

"Where is it allocating? How large is its coroutine object? Is error handling simple?"
The sizes are measured (Evidence).

| | allocates | size | errors |
|---|---|---|---|
| `io::must` | nothing | no frame: it is an awaiter in yours. `count_start` has 320 bytes with Clang and 688 with GCC, the same as without it | one `catch` |
| `virtio::disk` | at `start`: 2 pages for the rings. A request: nothing | the object under 4 KiB. `start` is no coroutine | `start` throws and says why. A request throws; after 30 s `timed_out` |
| `virtio::card` | at `start`: 8 pages, and up to 256 of your buffers wait in it | under 32 KiB, so `static`. `start` is no coroutine | `start` throws. A frame that was lost is a value |
| `hv::machine` | when it is made: 4 pages that the hypervisor uses. The bus takes a page at a time for what the host offers | 1,920 bytes. `run` and the drivers it calls take frames of 56 to 1,328 bytes with Clang, and give them back | the constructor and `run` throw. One `catch` around both |
| `controller.start(place)` | 32 pages for the two rings, back at the end | the controller has 9,776 bytes, and frames like those of `run` while it starts. The largest is `find_disks` with GCC, 2,384 | throws, with the device's name in the text |
| `hv::kept_adapter` | 464 pages (1,856 KiB) while there is an adapter, less by an option | 1,032 bytes, and two frames for as long as it runs, 1,176 and 720 with Clang. `receive` has none | `receive` throws only when the host keeps the memory for good. A lost adapter is a cable that is out |
| `hv::shutdown_requested` | 5 pages while it waits | one frame, 1,840 bytes with Clang | a value: off, restart, or empty when it was stopped |
| `uefi::read_file` | the file's size, from the firmware, which is yours then; nothing with an array of your own | no coroutine | a value with a `describe` |
| `uefi::take_computer` | one buffer of the firmware's for the memory map, which is yours then | no coroutine | the same |

**What each costs hello-web: nothing.** Each is a header or a source file of its own that
hello-web does not include or link, or an overload that it does not call. The image has
the same code to the byte. Its Hyper-V variant has the repaired drivers, and is smaller by
1,440 bytes of code (Evidence).

## Decision

### One request

- **1. `co_await io::must(request)`** gives the request's value, and throws when there is
  none. A request with a buffer gives `io::finished<T>`, which has `value` and `buffer`,
  as the completion has `status` and `buffer`. A flush gives nothing.
  - It is not a second way to throw. The requests throw their failures already
    (`raise_failures`, decision 0096) and leave two codes as values, `canceled` and
    `no_buffer_space`, or a few more for a datagram socket. `must` is that same step with
    no code left as a value, by `raise_failure`: `state_conflict` and `out_of_space`. The
    buffer goes back to its pool first. The finished drives of `libraries/storage` do not
    need it: they keep every cause as a value inside and throw once at their edge.
  - It is for one request whose failure ends the task. A loop that receives keeps the
    completion, since a refused frame does not end it.
  - It is awaited in the expression that makes the request. It holds a reference to it,
    since our awaiters cannot be moved, and so it cannot be kept in a variable:
    `operator co_await` takes it as a temporary only.
  - It lives in vtr/io/must.hpp, which no other header includes.

### virtio

- **2. `virtio::disk disk(pc, time)` and `disk.start(place, {.interrupt = line})`** have
  the shape of `e1000::card` (0246 item 7): `pc` is a `pci::host`, the place comes from
  `pc.first(virtio::is_disk)`, a start is whole or not at all, and it is no coroutine. The
  errors answer by 0246's table: "this machine has no virtio disk" is `not_connected`.
  `virtio::card` is the same for the network. `timed_disk`, `blk_device` and `net_device`
  stay for who brings registers, memory or vectors, and do the work.
  - The memory for the rings comes from the page heap at the start and goes back at the
    end, as in `e1000::card`. The item asked for it in the object, and 0246 turned that
    down.
  - The device gets the bus after its reset. `pci_transport::probe` gives it before, for
    the images that call it; the new objects do not.
  - `find_medium()` starts a disk again that was switched off, as `nvme::drive` does, so
    `fat::drive` on it recovers without a line. It stands in the place of `medium_stays`.
  - `pci::host` gets two getters for this, `bridge()` and `mapper()`: virtio's registers
    lie in up to five places of several BARs, which `open()` cannot give.
- **3. A disk that gives up while nobody uses it is noticed**, by the interrupt for a
  changed configuration, which virtio sends then. It goes to the same MSI-X entry as the
  answers (VIRTIO 1.2, 4.1.5.1.2 allows that), so a program names one line, as for every
  device.
  - To know which of the two it was, the disk's status would have to be read at each round
    of the loop, and each read leaves the guest. So it is read once a second at most, and
    only when something has woken the processor. A machine that sleeps is not woken for
    it.
  - The disk is then switched off and `running()` is false. The next request ends with
    `closed` at once, and `find_medium()` starts it anew.
- **4. The simulated devices are public**: vtr/virtio/testing/sim_blk_device.hpp, moved
  from `tests/`, and a `sim_pc` with disks and cards in its slots over
  `pci::testing::sim_pc`, as `nvme` has.

### Hyper-V

- **5. `hv::guest` is what a program sees of its machine**: `loop()`, `bus()`,
  `first(device_class)`, `pages(count)` and `run(program, devices...)`. It is a plain
  class and no template, so a program takes `hv::guest&`, compiles once, and runs on both
  that follow. `hv::machine` is the real one, for an image. `hv::testing::machine` is on
  the simulated host.
  - `hv::machine vm(line)` takes the interrupt line of the bus, 0 unless said otherwise.
    It has the core's interrupt sink while it lives, and its loop hears the other lines
    too.
  - The four pages that the hypervisor writes are from the page heap and not in the
    object: a page has to be aligned to 4 KiB, and an object like that does not belong on
    a stack.
- **6. `run` joins the bus, runs the program, stops the devices, and leaves the bus**, on
  every way out, and then gives the program's result or throws its failure. That is
  `write_diary`'s second half today, which a program that forgets it does not miss until
  the host keeps its memory. A device with work of its own, such as `kept_adapter`, has it
  done beside the program. The failure is kept while the devices stop: a boundary of 0096
  item 17.
  - **`run` throws only when the program did**, or never began. A program that ended well
    gives its result, whatever the host does as we leave. What went wrong then is there to
    be asked: `trouble()` is a text, or null. A machine that has said yes to a restart and
    gets a failure in place of the wish would switch itself off.
  - **There is one end, and it is prepared before the program begins.** The frames of the
    leave are taken first, so a machine without memory cannot be left on the bus. The
    devices stop one after another, each stop once; then the bus is left, once; and what
    a silent host kept of a device comes back with the answer to that.
  - **A silent host is waited for once.** Leaving may take 100 s, because a host may flush
    its disks first. When the program failed, or something has just waited for an answer
    in vain, the leave gets 1 s, so that the reason is not held back, and the other
    devices are not waited for either. A silence of an hour ago does not count. What the
    host still has of our memory stays out of use. Memory that is somebody else's after
    the leave is the exception (`guest::needs_memory_back`): then it has its whole time,
    for waiting is better than memory that two write to.
  - **A machine can run again after any end.** What the last run could not finish, a leave
    that the host answers late or a stop without memory, is finished first. If the host
    has still not answered, the program does not begin, and `run` says so.
  - **What got lost on the way is made up for.** A contact or an unload that the host did
    not answer is said again by the next leave, and an answer that comes late counts. A
    signal that the hypervisor refused is owed, and given again: a host that is not
    signaled may sleep on what lies in its ring.
  - **Memory comes back with its rings.** The host may write to memory that a packet
    named until it has let go of the packet's channel, and it says that by tearing the
    rings down. So such memory waits with the rings, on the bus (`vmbus::hold`), also when
    its device is long gone. Before, it was lost for good.
  - **The machine is made first and destroyed last.** One that goes before its
    `kept_adapter` panics and says so. For the other devices it is a rule of the headers:
    a count in each would be paid by programs that have no `hv::guest`.
- **7. A device takes its memory from its machine.** `controller.start(vm.first(...))` has
  the offer and the machine in one argument, a `device_place`, as `nvme::drive` takes a
  place. Rings are 16 pages each and the processor is the bus's, unless `storvsc_options`
  says otherwise. Memory that a silent host keeps is given to nobody else, so nothing has
  to be `static` for that reason.
  - `start(offer, rings, config)` stays, for memory of one's own.
- **8. A text names the device.** Each call of this layer turns `host_timeout` into a code
  of its own: "the disk controller did not answer in time", and likewise the network
  adapter, the host's clock, and the host on the bus. The text of `host_timeout` itself
  stays: a text for each device there would put all of them into every image
  (`errors.md`), hello-web's too.
- **9. `hv::kept_adapter card(vm)`** is a packet device that outlives its adapters. When
  one goes, `link_up()` is false and `receive` waits for the next, which is started after
  a pause of 1 s, then 2 s, up to 60 s. `mac()` may be another then. It knows its cable,
  so `io::link_change` tells of a lost adapter as of a pulled cable, and `why_gone()` has
  the first cause. When an adapter does not start, the next that the host offers is tried
  at once; the pause is for when all have been.
  - It has no limit on the adapters whose memory a host did not give back. Each new one
    gets memory for as long as there is some, and `withheld_pages()` says how much is out.
  - `receive` throws when the driver itself has to give up: an adapter that is still
    offered, whose memory the host keeps. The next `run` starts it again.
  - A card that `run` was not given is a mistake of the program, and a panic that says so.
    It would wait for ever otherwise.
- **10. `co_await hv::shutdown_requested(vm)`** returns when the host wants the machine
  off: `power_wish::off` or `restart`. It has said yes to the host by then, so the program
  ends its work and switches the machine off itself. A service that is switched off in the
  machine's settings is waited for, and so is one that went away. With a token it returns
  an optional.
  - The yes means "I will". It is a promise that the program keeps, also when its last
    work throws, and the call's first comment says so.
  - A wish is never lost. The machine remembers it before the yes is sent, so a wait that
    was given up in that instant is made up for: the next call returns at once.
  - A wish to hibernate is refused, and the wait goes on.
  - Its messages come from the host, which is not trusted. They are read by a function
    without I/O, as `answer_time_sync` is, with a fuzz target and seeds.

### UEFI

- **11. `uefi::take_computer(*firmware, image)`** gives a `std::expected`, with the memory
  map as `->memory`. It is `exit_boot_services` with `boot_firmware` in one call. That
  stays as it is for the two platforms, and for a test that plays the firmware. The error
  is one type that has the text: no program does something else for one of its five
  causes.
- **12. `uefi::read_file(*firmware, image, path)`** gives a whole file, whatever its size,
  of the medium that the program was started from. Its memory is the firmware's loader
  data, which stays the program's after `take_computer`, so nobody gives it back.
  - The size that the medium tells is not believed. The memory is taken once, for that
    size, and a file that ends before or after its size is an error of its own.
  - With an array of the caller's as a fourth argument nothing is allocated. A file that
    does not fit is refused with `too_large`, and is not cut.
  - `/` works like the firmware's `\`. The other errors: no such file, a directory, no
    memory, a medium without files (a start over the network), and a medium that fails.
- **13. A component `c-functions`** in `libraries/core/`: `memcpy`, `memmove`, `memset`,
  `memcmp`, `bcmp`, `memchr` and `strlen`, and `std::terminate` as a panic. It is a static
  library, so a program gets the ones that it needs, and one that has its own keeps them.
  It is portable, a word at a time and without assembly; the platforms' own are faster for
  large copies on x86-64, and stay. What a failed check does is the program's to say, so
  `vtr_panic_handler` stays in its file.
  - A compiler may make a call of `memcpy` out of the loop in `memcpy`. The component is
    compiled so that it cannot, and a test reads the object code of each preset for such a
    call.

### What is left out, each an open item of phase 12m

- **A Hyper-V machine as `net::machine`'s board**, with which `web::client` would run
  there in ten lines. It comes next: `kept_adapter` has the calls that `net::machine` asks
  of a card, and the board needs a component above both `hyperv` and `net-config`.
- **hello-web's adapter keeps its own recovery** beside `kept_adapter`, in
  `platforms/web-host/hyperv/`. It is the Linux lead's to turn over.
- **A virtio disk that grows while the machine runs.** Its interrupt is the same one. The
  size is read again at the next start only.
- **The other services of Hyper-V**: heartbeat, key-value pairs, backup.
- **Writing a file, and listing a directory, through the firmware.** Nobody asked for it.
- **The platforms' five copies of the C functions.** They are the Linux lead's.

## Alternatives

- **`must` as a coroutine**: it could be kept and passed on, and would cost a frame for
  each request.
- **`must` gives the buffer alone**, which would do for a disk. A datagram's sender would
  be lost.
- **An interrupt line of its own for a changed configuration.** Every program would name
  two lines for one disk, for something that happens once in years.
- **`hv::machine` as a template over the hypervisor**, as `basic_synic` is. Every program
  and device would be one too, for the sake of the test.
- **`run` without joining the bus.** The program would join and leave by hand, and each
  that throws in between leaves the host with its memory.
- **`shutdown_requested` answers when the program is done.** We do not know how long a
  host waits for an answer, and a program may take long to end in order.
- **`read_file` with the caller's array alone.** The first draft had it so. It makes the
  reader choose a limit that is there for our convenience.
- **The program's reason told before the leave begins**, through a function given to
  `run`. A second way to hear of a failure, beside the `catch`.

## Consequences

- An adapter that Hyper-V takes away and never lets go of holds 423 of its 464 pages until
  the machine has left the bus. The one real host that was asked let go after a second
  (see the evidence).
- A program on Hyper-V no longer sees the bus. Who wants to see it has `vm.bus()`.
- `virtio_image.cpp` and `hyperv_machine.cpp` keep the signatures that the demos of
  `platforms/x86_64-uefi` call. The stick needs three lines of that directory changed, in
  the test of the guide: one source less, `c-functions`, and the greeting.
- `vtr_uefi_image` gets `FILES`, and `mkesp.sh` further arguments, for a stick with a file
  on it. An image without them is the same to the byte.

## Evidence

- `io::must` as a sketch on the simulated virtio disk (2026-12-26, gcc-14 and clang-20 at
  `-O2`): it counts, a canceled read throws `state_conflict`, and the frame of
  `count_start` is 688 and 320 bytes, with and without it.
- Sizes on x86-64 as built (2026-12-26), in bytes: `hv::machine` 1,920; `kept_adapter`
  1,032; `storvsc` 9,776; `netvsc` 936; `vmbus` 448. The frames are those of
  `guides_hyperv_demo` (Clang) and of the tests' programs (GCC).
- The images against main (2026-12-26): hello_web's `.text`, `.data` and `.bss` +0 on
  kvm-x86_64 and qemu-aarch64, and `.rodata` -112, since `pci_transport`'s assertions now
  stand in a function with a shorter name. hello_web_hyperv: `.text` -1,440, `.rodata`
  -80, `.data` and `.bss` +0. `netvsc::stop` grew by 672 bytes, and the slots of an offer
  table are now made by one loop, which saves 1,942.
- What holds the promises of items 5 to 10: `hyperv_guest_test`,
  `hyperv_guest_memory_test`, `hyperv_kept_adapter_test`, `hyperv_shutdown_test` and
  `hyperv_vmbus_loss_test`, with a mutation for each in `guest_mutations.json` and the
  specs beside it. All of it on the simulated host; the bus also on QEMU's.
- A real Hyper-V, that of Windows 11 (2026-12-26, two images, one run each). `run` came
  back 0 ms after the end of a program that had written 47 MB and flushed nothing. An
  adapter that was taken away had its memory settled after 1026 ms, all 464 pages (the
  bus's own wait of `rescind_linger` is 1000 of them, so this says nothing of how long the
  host needs), and the next adapter brought the network back. The host changed 0 bytes of
  those pages in the 3 s after that, and 0 after a stop under heavy sending; a second
  `run` after it had the network again. Not tried: a stop or a restart that Hyper-V asks
  for (item 10), whether the host still sends out memory that it gave back, and a second
  start of the diary.
- The shutdown service, read on 2026-12-26, nothing copied: the guest's side in Linux
  (`drivers/hv/hv_util.c`, `include/linux/hyperv.h`) and the host's in OpenVMM
  (`hyperv_ic/src/shutdown.rs`, `hyperv_ic_protocol/src/shutdown.rs`). Microsoft's public
  specification, the TLFS, does not have it.
  - A request has a reason, a time limit in seconds, flags (1 forced, 2 restart, 4
    hibernate) and 2048 bytes of text. OpenVMM sends 0 as the limit.
  - Linux sends its yes first, and begins to switch off only then. OpenVMM waits for the
    answer without a limit of its own.
  - OpenVMM asks for a restart only from version 3.1 on, and for hibernation from 3.2 on.
    So we agree on 3.1 or 3.0, and a host does not think that we could hibernate.
