# nvme: a PC's drive, without an operating system

The fast little card in a PC or a server that holds all its files is an NVMe drive. Start
a program there without an operating system and nobody reads it for you. The drive waits
on the PCI bus for somebody to set up two rings of memory, one for orders and one for
answers. This driver does that, and then `co_await` reads and writes the drive's blocks.

The drive is then your program's alone: no system between you and it, no copy on the way,
nothing allocated for a read, and up to 32 requests at once, or more if you say so. And
you can try it all at your PC, on a model of a drive that fails, falls silent or
disappears when you say so.

That is for a machine that is all yours. Under Linux or Windows a file is the better way:
their driver sleeps while the drive works, and has met thousands of drives. A UEFI program
that has not left its firmware can ask that for the disk.

Where it works today:

| your machine | |
| --- | --- |
| QEMU with `-device nvme`, as a PC or a 64-bit Arm machine | yes: tests read and write there |
| a real PC | not tried |
| a PC whose firmware puts its drives behind Intel's VMD or RST | no: look for a setting that turns it off |
| a Raspberry Pi 5 with a drive | no: its PCI devices do not see memory as the processor does |
| a cloud's machine with NVMe disks | not tried |

**It has not met a real drive yet.** What a drive does that fails, hangs or lies has been
seen only on this library's own model of one.

## A first program

What is on this drive? This program says how large it is and what partitions it has. It
only reads, so it is also the right first thing to run on a real one. Here the drive is
the model, and `partition` has prepared it as a small PC's.

<!-- example: examples/nvme_first.cpp -->
```cpp
// Says what is on an NVMe drive. This one is a register model with 256 MiB, prepared by main as a
// PC's drive is: a small partition for the firmware, and one with Linux on it.
#include "disk_report.hpp"
#include "nvme_bench.hpp"

#include <array>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/nvme/nvme.hpp>
#include <vtr/partition/build.hpp>

namespace {

vtr::task<void> look(bench<>& on) {
  alignas(4) static std::array<std::byte, 4096> storage; // the drive writes here
  try {
    co_await report(on.disk, vtr::lease::borrow(storage), std::printf);
  } catch (const vtr::failure& failed) {
    std::printf("the drive fails: %s\n", failed.what());
  }
}

bool partition(drive& chip) {
  namespace pt = vtr::partition;
  const auto usable = pt::layout_for(chip.media().size() / 512, 512);
  const std::array<pt::gpt_spec, 2> parts{
      {{pt::type_guid::efi_system, pt::guid::parse("01234567-89AB-CDEF-0123-456789ABCDEF"), 2048,
        67583, 0, "boot"},
       {pt::type_guid::linux_data, pt::guid::parse("FEDCBA98-7654-3210-FEDC-BA9876543210"), 67584,
        usable.last_usable, 0, "root"}}};
  const auto disk = pt::guid::parse("00000000-0000-0000-0000-0000000000AB");
  return pt::build_gpt(chip.media(), 512, disk, parts);
}

} // namespace

int main() {
  drive chip({.blocks = 524288});
  bench<> on{.chip = chip};
  if (!partition(chip) || !on.start()) {
    std::puts("the drive does not start");
    return 1;
  }
  on.run(look(on));
}
```

<!-- output: examples/nvme_first.out -->
```text
268 MB, in blocks of 512 bytes
  33 MB: what the firmware starts
  233 MB: Linux files
```

What the real machine runs too is in a file of its own:

<!-- example: examples/disk_report.hpp -->
```cpp
// Says how large a disk is and what partitions it has. It reads, and writes nothing.
#pragma once

#include <cstddef>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/partition/partition.hpp>

inline const char* kind_of(const vtr::partition::partition_info& part) {
  namespace type = vtr::partition::type_guid;
  if (part.type == type::efi_system || part.mbr_type == 0xef)
    return "what the firmware starts";
  if (part.type == type::linux_data || part.mbr_type == 0x83)
    return "Linux files";
  if (part.type == type::basic_data || part.mbr_type == 0x07)
    return "Windows files";
  return "something else";
}

// `block` has room for one block of the disk. `print` takes what printf takes. Throws a
// vtr::failure when the disk fails.
template <class Disk, class Print>
vtr::task<void> report(Disk& disk, vtr::lease block, Print print) {
  const vtr::io::block_geometry shape = disk.geometry();
  const auto megabytes = [&shape](std::uint64_t blocks) {
    return static_cast<unsigned long long>(blocks * shape.block_size / 1'000'000);
  };
  print("%llu MB, in blocks of %u bytes\n", megabytes(shape.block_count), shape.block_size);

  const auto table = co_await vtr::partition::read_table(disk, block);
  if (!table) {
    print("  its partition table is damaged\n");
    co_return;
  }
  for (const auto& part : table->partitions())
    print("  %llu MB: %s\n", megabytes(part.count), kind_of(part));
  if (table->dropped != 0) // it keeps the first 16
    print("  and %u more\n", static_cast<unsigned>(table->dropped));
  if (table->count == 0)
    print("  no partitions\n");
}
```

- **`start` sets the drive up.** It gives the driver the registers, the way that the drive
  sees memory, and 36 KB of memory for the rings. All of them stay where they are for as
  long as the driver runs.
- **The memory is lent, not copied.** `vtr::lease::borrow` hands your 4096 bytes to the
  drive, which writes into them while you wait. They have to start at a multiple of 4.
- **Blocks have the drive's size,** mostly 512 or 4096 bytes. `disk.geometry()` says
  which, and how many there are.
- **A drive that fails throws** a `vtr::failure`, and the program says so.
- **The driver allocates nothing, and has no coroutines of its own.** A read waits in the
  frame of the task that awaits it. Your tasks have their frames on the heap. Here the
  largest has 10,064 bytes with Clang 20 and 4,976 with GCC 14, because it holds the
  partition table. The task that [keeps a score](#keep-something) has 536 and 368.

The bench, [`nvme_bench.hpp`](examples/nvme_bench.hpp), is the model, a clock and a loop
that asks the driver for answers. Link `vtr::nvme` and `vtr::executor`, and here
`vtr::partition`.

[In your own program](../../libraries/USAGE.md#in-your-own-program): how CMake gets this
library.

## Keep something

A game wants to know its best score after the machine was off. Somebody has given it a
block of the drive, and written the game's mark there. The game looks for the mark before
it writes:

<!-- example: examples/nvme_keep.cpp#keep -->
```cpp
// The block that belongs to the game, and what is in it. The mark is how the game knows its own.
constexpr std::uint64_t place = 40;
struct record {
  std::array<char, 8> mark{'m', 'y', ' ', 'g', 'a', 'm', 'e', '1'};
  std::uint32_t best = 0;
};

// Ends a game: says the best score so far, and keeps this one if it is better. A block without the
// mark is somebody else's, also when it looks empty: nothing is written. `block` has the size of
// one block of the disk.
template <class Disk>
vtr::task<void> end_game(Disk& disk, std::span<std::byte> block, std::uint32_t points) {
  const auto got = co_await disk.read_blocks(place, 1, vtr::lease::borrow(block));
  if (!got.status)
    vtr::io::raise_failure(got.status.error());

  record kept;
  std::memcpy(&kept, block.data(), sizeof kept);
  if (kept.mark != record{}.mark) {
    std::puts("this drive is not prepared for the game, and stays as it is");
    co_return;
  }
  std::printf("the best was %u, now %u\n", kept.best, points);
  if (points <= kept.best)
    co_return;

  kept.best = points;
  std::memcpy(block.data(), &kept, sizeof kept);
  co_await save(disk, place, block);
  std::puts("a new best, and it is safe");
}
```

Played on somebody else's drive first, then twice on its own, with the power off in
between:

<!-- output: examples/nvme_keep.out -->
```text
this drive is not prepared for the game, and stays as it is
the best was 0, now 4200
a new best, and it is safe
the best was 4200, now 1700
```

`save` is a file of its own, for any disk of this repository:

<!-- example: examples/save_block.hpp#save -->
```cpp
// Writes whole blocks of yours to the disk, from block `at` on: what was there is gone. When this
// returns, they outlive a power cut. `bytes` starts at a multiple of 4. Throws a vtr::failure when
// it did not work.
template <class Disk>
vtr::task<void> save(Disk& disk, std::uint64_t at, std::span<std::byte> bytes) {
  vtr::lease blocks = vtr::lease::borrow(bytes); // room for bytes, none in it yet
  blocks.commit(blocks.tailroom());              // now all of them: this is to be written
  const auto done =
      co_await disk.write_blocks(at, std::move(blocks), {}, vtr::io::block_write::fua);
  if (!done.status)
    vtr::io::raise_failure(done.status.error());
}
```

- **A write needs a lease with something in it.** A borrowed buffer is empty, however much
  it has room for. `commit` says how many of its bytes count.
- **A finished write may still be in the drive's own memory, which a power cut empties.**
  `fua`, "force unit access", waits until the block is on the drive. For many blocks,
  write them all without it, and when all have finished `co_await disk.flush()` once.
  When a flush fails, write them again.
- **What is broken throws, what you can wait out is in `.status`:** a drive with no room
  for one more request, or a wait that you have canceled. The `{}` is where a program
  puts its way to cancel. `flush` answers the same way, so look at what it returns.
- **There is no undo, so the game writes only where its mark is.** A block of zeros can be
  a part of somebody's file, so the game does not take that for free either. Write the
  mark once from another program, for which a person names the drive and the block. Give
  the game a partition of its own, and never the drive that the machine starts from.
- `save` itself does not look. Whoever calls it knows whose block it is.

## Use the real drive

On a PC the firmware has given the drive its address, and `nvme::drive` finds it on the
PCI bus. It is the driver, its memory and its interrupt in one object, which starts with
one call. This goes through all drives of a machine:

<!-- example: examples/look_at_drives.hpp#look -->
```cpp
// `pc` is the machine's PCI bus, and `line` the message that a drive sends when it has done
// something. Returns how many drives there are.
template <class Pc, class Drive, class Print>
vtr::task<int> look(Pc& pc, Drive& drive, vtr::machine::msi_message line, Print print) {
  alignas(4) static std::array<std::byte, 4096> block; // the drive writes here
  int found = 0;
  for (const vtr::pci::address place : pc.all(vtr::nvme::is_drive)) {
    print("drive %d: ", ++found);
    try {
      co_await drive.start(place, {.interrupt = line}); // which leaves the one before
      if (const auto size = drive.geometry().block_size; size > block.size())
        print("blocks of %u bytes, too large for this program\n", size);
      else
        co_await report(drive, vtr::lease::borrow(block), print);
    } catch (const vtr::failure& failed) {
      print("%s\n", failed.what());
    }
  }
  co_return found;
}
```

If your PC has one drive, `co_await drive.start(pc.first(nvme::is_drive), {.interrupt =
line})` is all. The program sleeps until the drive calls. What is left is to say on which
machine:

<!-- example: examples/nvme_pc.cpp#pc -->
```cpp
namespace hw = vtr::x86_64; // the processor's side of an image
using pc_type = vtr::pci::host<hw::pci_config_access, hw::uncached_mmio, hw::identity_dma>;

// Returns how many drives there are.
int report_drives(pc_type& pc, vtr::exec::executor& time, hw::idle_source& idle,
                  vtr::exec::interrupt_source& interrupts, vtr::machine::msi_message line,
                  void (*print)(const char*, ...)) {
  vtr::nvme::drive drive(pc, time);
  return vtr::exec::run(time, look(pc, drive, line, print), idle, interrupts, drive);
}
```

These are the parts for x86-64, from `vtr::x86_64`; the clock, the sleep and the interrupt
line come from your image's start-up code. This repository's
[`x86_64-uefi`](../../platforms/x86_64-uefi/README.md) is complete start-up code: its
`pci_devices()` gives `pc`, and
[this program](../../platforms/x86_64-uefi/demo/guides_nvme_demo.cpp) shows the rest. A
test boots it on two drives of QEMU, both empty:

<!-- expected: ../../platforms/x86_64-uefi/CMakeLists.txt#guides_nvme_qemu -->
```text
67 MB, in blocks of 512 bytes
1073 MB, in blocks of 4096 bytes
2 drives
```

- **Name the drive among the sources of `run`**, as `drive` is here: that is where its
  answers are taken. Two drives are two objects, and both are named; they may share a
  line.
- **Without `.interrupt` it works too**, and the processor then wakes every 10 µs while a
  request is out. A line that never fires loses nothing, but each answer may come a second
  late: the drive is looked at once a second in any case.
- **A start takes 45 KB** from the page heap, and `shutdown()` gives them back. After a
  start that throws, the drive holds no memory and writes nowhere.
- **`identity_dma` says that the drive reaches memory directly** and sees what the
  processor sees. Take it only for such a machine: the firmware must not have left an
  IOMMU on in between. The driver does not compile with a type that says that devices do
  not see the processor's caches. But it can only believe the type: with
  `aarch64::identity_dma` it compiles for a Raspberry Pi 5 too, and goes wrong there.
- `pc.all` goes from the first bus through all that is behind it. A large server can have
  more than one first bus, and drives there are not found.
- A drive can be divided into namespaces, which look like several drives. The driver takes
  the first; `drive.start(place, {.nsid = 2})` takes the one with number 2. A very old
  drive (NVMe 1.0) cannot say which it has: give it `{.nsid = 1}`.
- `nvme::device`, which the bench above uses, is the driver without all this: you give it
  the registers and the memory, and ask it for its answers. Take it where there is no PCI
  or no page heap.

## Read a file

A program wants files, not blocks. The partition that a PC starts from is FAT, and
[`fat`](../../libraries/storage/fat/USAGE.md) reads and writes that. It takes the driver
as `nvme::legacy::device`, which returns its failures where `nvme::device` throws them:

<!-- example: examples/nvme_file.cpp#file -->
```cpp
namespace fat = vtr::fat;
using driver = nvme::legacy::device<drive, nvme::testing::host_dma>;
using part_type = vtr::block::slice<driver>;

// Prints a file of at most 4096 bytes. `sectors` has room for eight blocks, on an address that is
// a multiple of 4. Whatever fails, a missing file or the drive, throws std::bad_expected_access;
// the code behind it is in its error().
vtr::task<void> print_file(driver& disk, std::string_view path, std::span<std::byte> sectors) {
  vtr::lease block = vtr::lease::borrow(sectors);
  const auto table = (co_await vtr::partition::read_table(disk, block)).value();
  for (const auto& found : table.partitions()) {
    part_type part(disk, found.first, found.count);
    fat::volume<part_type> volume;
    const auto mounted = co_await volume.mount(part, sectors, {.read_only = true});
    if (!mounted && mounted.error() == fat::error::not_fat)
      continue; // another file system
    mounted.value();

    fat::file file = (co_await volume.open(path)).value();
    alignas(4) std::array<std::byte, 4096> text;
    const auto [size, bytes] = co_await volume.read(file, 0, vtr::lease::borrow(text));
    std::fwrite(bytes.bytes().data(), 1, size.value(), stdout);
    co_return;
  }
  std::puts("no FAT partition");
}
```

<!-- output: examples/nvme_file.out -->
```text
language=en
screen=1920x1080
```

`vtr::block::slice` is one partition of the drive, with its blocks numbered from 0. This
opens it `read_only`, so nothing is written. To write files, read
[how to keep them safe](../../libraries/storage/fat/USAGE.md) first. The partition with
Linux or Windows on it is another matter: `mount` says `not_fat` there, and nothing here
reads those file systems.

## Load much at once

A drive works on many requests at the same time, and a program that sends one, waits and
sends the next leaves most of it idle. This loads a picture, or a kernel, with eight
requests under way:

<!-- example: examples/nvme_load.cpp#load -->
```cpp
struct load_job {
  std::uint64_t block;       // the next one to read
  std::span<std::byte> into; // what is still to be filled: whole blocks
};

// Takes piece after piece of the job until none is left.
template <class Disk>
vtr::task<void> load_pieces(Disk& disk, load_job& job) {
  const auto shape = disk.geometry();
  const std::size_t largest = std::size_t{shape.max_transfer_blocks} * shape.block_size;
  while (!job.into.empty()) {
    const auto piece = job.into.first(std::min(largest, job.into.size()));
    const auto count = static_cast<std::uint32_t>(piece.size() / shape.block_size);
    const std::uint64_t block = job.block;
    job.into = job.into.subspan(piece.size());
    job.block += count;

    // The drive writes straight into the piece.
    const auto got = co_await disk.read_blocks(block, count, vtr::lease::borrow(piece));
    if (!got.status)
      vtr::io::raise_failure(got.status.error());
  }
}

// Fills `into`, which is whole blocks, with those from `first` on. Throws a vtr::failure when it
// did not work. Nobody else uses the drive meanwhile.
template <class Disk>
vtr::task<void> load(Disk& disk, std::uint64_t first, std::span<std::byte> into) {
  if (into.size() % disk.geometry().block_size != 0)
    vtr::io::raise_failure(vtr::io::error::invalid_argument);
  load_job job{first, into};
  co_await vtr::when_all(load_pieces(disk, job), load_pieces(disk, job), load_pieces(disk, job),
                         load_pieces(disk, job), load_pieces(disk, job), load_pieces(disk, job),
                         load_pieces(disk, job), load_pieces(disk, job));
}
```

<!-- output: examples/nvme_load.out -->
```text
16 MiB in 128 requests, up to 8 at a time: all there
```

`into` is whole blocks and starts at a multiple of 4, and the drive writes straight into
it. When `load` throws, some pieces are there and some are not. It wants eight places in
the drive's queue: when others fill the queue meanwhile, it throws too.

- One request takes up to `max_transfer_blocks`: 128 KB, or less if the drive wants less.
  `{.max_transfer_bytes = 256 << 10}` in `init` allows twice that, and no more is
  possible.
- 32 requests can be under way, or fewer if the drive wants fewer. One more is refused
  with `no_buffer_space` in `.status`. `nvme::device<registers, dma, 128>` makes room for
  more, and wants more memory.
- How much faster eight are than one depends on the drive, and we have not measured it on
  a real one.

## When it goes wrong

Every failure is a `vtr::failure` with words for the person who runs the program in
`what()`, from the start as from a request:

| kind | |
| --- | --- |
| `io_failure` | nobody is there, the drive reports an error, has fallen silent or is gone |
| `state_conflict` | the drive is write-protected, or it is switched off |
| `invalid_argument` | not whole blocks, too many at once, past the end of the drive, or memory not at a multiple of 4; from `start`: a drive that this driver cannot use |
| `out_of_space` | from `start`: no memory for the rings |

This program saves a block on eight drives, of which one is well:

<!-- example: examples/nvme_faults.cpp#life -->
```cpp
// It writes without a look at what is there, because these drives are the bench's own.
template <class Drive>
vtr::task<void> life(Drive& drive, vtr::pci::address place, vtr::machine::msi_message line,
                     vtr::exec::executor& time, std::span<std::byte> block) {
  auto began = time.now();
  try {
    co_await drive.start(place, {.interrupt = line, .time_limit = seconds(30)});
    began = time.now();
    co_await save(drive, 7, block);
    std::puts("saved");
  } catch (const vtr::failure& failed) {
    std::printf("%s\n%14s after %d s\n", failed.what(), "",
                static_cast<int>((time.now() - began).ns / 1'000'000'000));
  }
}
```

<!-- output: examples/nvme_faults.out -->
```text
good:          saved
worn:          I/O failure
               after 0 s
locked:        read-only
               after 0 s
silent:        the drive stopped answering and was switched off: it can be started again
               after 30 s
pulled out:    I/O failure
               after 5 s
dead:          the drive is there and does not get ready in the time that it asked for
               after 1 s
foreign:       the drive's blocks carry extra bytes, which this driver cannot use: format it without
               after 0 s
empty slot:    there is no device in this place: is it plugged in?
               after 0 s
back again:    saved at try 2
```

- **A drive that reports an error** for one request serves the next one.
- **A drive that does not answer** for `time_limit`, 30 seconds if you say nothing, is
  switched off. That ends all requests that are out, not only the late one, so choose the
  limit with care: some drives stop for seconds to clean up. Your buffers are yours again,
  because the driver takes away the drive's right to touch memory.
- **One that was pulled out**, or has given up, is noticed within a second.
- **A start waits** as long as the drive says that it needs, two minutes at most, and
  other tasks run meanwhile. `shutdown()` is the exception: the whole program stands
  still, up to some seconds for a drive that does not react.

The drive does not start again by itself, because a block that `save` was writing at that
moment may be the old one, the new one, or on a drive without protection against it,
unreadable. Only your program knows what to do then. This one writes the block again:

<!-- example: examples/nvme_faults.cpp#again -->
```cpp
// Writes the block until it is on the medium, on a drive that may be switched off meanwhile.
template <class Drive>
vtr::task<void> persist(Drive& drive, std::span<std::byte> block) {
  for (int tries = 0; tries < 3; ++tries) {
    if (!co_await drive.find_medium()) // starts it again, if it is off
      break;
    try {
      co_await save(drive, 7, block);
      std::printf("saved at try %d\n", tries + 1);
      co_return;
    } catch (const vtr::io_failure&) {
      // find_medium() waits as long as the drive needs, before the next try.
    }
  }
  std::puts("not saved");
}
```

What was written before and never flushed may be lost too. The next `flush()` says so: it
fails once.

## Testing your program

`sim_pc` is a PC with simulated drives, and stands where the machine's `pc` does. So the
function from [above](#use-the-real-drive) runs at your desk as it is:

<!-- example: examples/nvme_drives.cpp#bench -->
```cpp
vtr::sim::world world;
vtr::sim::virtual_clock clock{world};
vtr::exec::executor time{vtr::time::clock_ref(clock)};

vtr::nvme::testing::sim_pc pc(world);
pc.add({.blocks = 1'000'000});
pc.add({.never_ready = true});
pc.add({.metadata_bytes = 8});
pc.add({.blocks = 1'000'000, .mute_after = 6}); // it answers its start, and then no more

vtr::nvme::drive drive(pc, time);
vtr::exec::run(time, look(pc, drive, pc.line(0), &std::printf), world, pc, drive);
```

<!-- output: examples/nvme_drives.out -->
```text
drive 1: 512 MB, in blocks of 512 bytes
  no partitions
drive 2: the drive is there and does not get ready in the time that it asked for
drive 3: the drive's blocks carry extra bytes, which this driver cannot use: format it without
drive 4: 512 MB, in blocks of 512 bytes
the drive stopped answering and was switched off: it can be started again
```

The drives of the last section are the same model, with a little done to each:

<!-- example: examples/nvme_faults.cpp#drives -->
```cpp
try_on("good:", pc.add());

const auto worn = pc.add();
pc.drive(worn).force_status = 0x281; // "unrecovered read error"
try_on("worn:", worn);

const auto locked = pc.add();
pc.drive(locked).chosen().write_protected = true;
try_on("locked:", locked);

const auto silent = pc.add({.mute_after = 6}); // it answers its start, and then no more
try_on("silent:", silent);

const auto pulled = pc.add({.mute_after = 6});
world.after(seconds(5), [&] { pc.pull(pulled); });
try_on("pulled out:", pulled);

try_on("dead:", pc.add({.never_ready = true}));
try_on("foreign:", pc.add({.metadata_bytes = 8}));
try_on("empty slot:", 15);
```

`pc.drive(n)` is the model of drive `n`. Its `media()` is all of its bytes, for you to
prepare and to look at afterwards, and `violations` lists each rule of the specification
that the driver broke, and stays empty unless you change the driver. A drive has 2048
blocks of 512 bytes, all zero, if you do not say otherwise. `pc.pull(n)`, `pc.plug(n)` and
`pc.reset(n)` do what they say, and `pc.break_line(0)` is a line that never fires. The
clock is simulated, so 30 seconds take no time.

`nvme::testing::sim_controller`, on which the first program runs, is one drive without its
PC. There you choose the moment of the answers with `hold`: `release()` gives all that
wait, and with `reverse` the newest first.

For a run with QEMU, give it `-drive if=none,id=d0,format=raw,file=disk.img` and `-device
nvme,drive=d0,serial=1`.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

It reads and writes QEMU's drive and passes the same tests as our other disks. It knows no
way to tell a drive which blocks are free (trim), and one queue. Before you trust it with
data, try it on your drive, with nothing on it that you would miss.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::lease blocks = vtr::lease::borrow(bytes); // room for bytes, none in it yet`
  breaks 1: a program that has bytes and a place for them needs a `save` of its own.
  Wanted: `co_await disk.write_blocks(place, bytes, block_write::fua)`.
- `using driver = nvme::legacy::device<drive, nvme::testing::host_dma>;` breaks 4: files
  need another type of driver than blocks do. Wanted: `fat::volume` on `nvme::device`.
- `co_await vtr::when_all(load_pieces(disk, job), load_pieces(disk, job), load_pieces(disk, job),`
  breaks 1: eight at a time is eight times the same line. Wanted:
  `co_await block::load(disk, first, into)`.