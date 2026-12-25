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

void partition(drive& chip) {
  namespace pt = vtr::partition;
  const auto usable = pt::layout_for(chip.media().size() / 512, 512);
  const std::array<pt::gpt_spec, 2> parts{
      {{pt::type_guid::efi_system, pt::guid::parse("01234567-89AB-CDEF-0123-456789ABCDEF"), 2048,
        67583, 0, "boot"},
       {pt::type_guid::linux_data, pt::guid::parse("FEDCBA98-7654-3210-FEDC-BA9876543210"), 67584,
        usable.last_usable, 0, "root"}}};
  pt::build_gpt(chip.media(), 512, pt::guid::parse("00000000-0000-0000-0000-0000000000AB"), parts);
}

} // namespace

int main() {
  drive chip({.blocks = 524288});
  partition(chip);

  bench<> on{.chip = chip};
  if (!on.start()) {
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

On a PC the firmware has given the drive its address, and the driver finds it on the PCI
bus. A drive is then four things together: its registers, the way it sees your memory,
the memory for the rings, and the driver.

<!-- example: examples/nvme_pc.cpp#drive -->
```cpp
namespace hw = vtr::x86_64; // the processor's side of an image
namespace nvme = vtr::nvme;
using pci_device = vtr::pci::device<hw::pci_config_access>;

// One drive of the machine, and all that its driver works with.
struct pc_drive {
  using registers_type = nvme::pci_registers<hw::pci_config_access>;
  using driver = nvme::device<registers_type, hw::identity_dma>;

  registers_type registers;
  hw::identity_dma dma; // the drive sees memory as the processor does
  alignas(4096) std::array<std::byte, driver::memory_needed> memory{};
  alignas(4) std::array<std::byte, 4096> block{}; // the drive writes here
  driver disk; // the last member, so that it stops the drive before the others go

  bool start(pci_device& device, const vtr::pci::host_bridge& bridge) {
    return registers.probe(device, bridge, hw::uncached_mmio{}) &&
           disk.init(registers, dma, memory).has_value();
  }
};
```

`probe` finds the registers, and `init` waits until the drive is ready. The program takes
one drive after the other. `guarded`, from [further down](#when-it-goes-wrong), ends the
wait for a drive that has fallen silent:

<!-- example: examples/nvme_pc.cpp#drives -->
```cpp
struct no_sleep { // the loop asks the drive again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> look(pc_drive& drive, vtr::exec::executor& loop, void (*print)(const char*, ...)) {
  if (const auto size = drive.disk.geometry().block_size; size > drive.block.size()) {
    print("a drive with blocks of %u bytes: too large for this program\n", size);
    co_return;
  }
  try {
    co_await guarded(drive.disk, loop, report(drive.disk, vtr::lease::borrow(drive.block), print));
  } catch (const vtr::failure& failed) {
    print("the drive fails: %s\n", failed.what());
  }
}
} // namespace

// Returns how many drives there are. `bridge` tells where the processor sees their registers.
int report_drives(hw::pci_config_access config, const vtr::pci::host_bridge& bridge,
                  void (*print)(const char*, ...)) {
  static pc_drive drive; // 45 KB: too large for most stacks
  static hw::tsc_clock clock;
  static vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  int found = 0;
  vtr::pci::enumerate(config, [&](pci_device& device) {
    if (!pc_drive::registers_type::is_nvme(device))
      return;
    ++found;
    if (!drive.start(device, bridge)) {
      print("a drive that does not start\n");
      return;
    }
    no_sleep idle;
    vtr::exec::run(loop, look(drive, loop, print), idle, drive.disk);
    drive.disk.shutdown(); // before `drive` takes the next one
  });
  return found;
}
```

These are the parts for x86-64, from `vtr::x86_64`; `config` and `bridge` come from your
image's start-up code. This repository's
[`x86_64-uefi`](../../platforms/x86_64-uefi/README.md) is complete start-up code, and
[calls this function](../../platforms/x86_64-uefi/demo/guides_nvme_demo.cpp) with
`pci_config()`, `pci_bridge()` and `&print`. A test boots it on two drives of QEMU, both
empty:

<!-- expected: ../../platforms/x86_64-uefi/CMakeLists.txt#guides_nvme_qemu -->
```text
67 MB, in blocks of 512 bytes
1073 MB, in blocks of 4096 bytes
2 drives
```

- **The loop never sleeps.** The driver uses no interrupt, so somebody has to ask it: the
  `drive.disk` at the end of `run` is that. A program with other work does the work in
  other tasks, and one that may sleep a little asks once a millisecond, say, and each
  answer comes up to that much later.
- **`identity_dma` says that the drive reaches memory directly** and sees what the
  processor sees. Take it only for such a machine: the firmware must not have left an
  IOMMU on in between. The driver does not compile with a type that says that devices do
  not see the processor's caches. But it can only believe the type: with
  `aarch64::identity_dma` it compiles for a Raspberry Pi 5 too, and goes wrong there.
- **Stop a drive before you give its `registers` to another.** `probe` panics while a
  driver runs on them. To use two drives at once, make two `pc_drive`s and name both at
  the end of `run`. `config` has to live as long as they do.
- `enumerate` goes from the first bus through all that is behind it. A large server can
  have more than one first bus, and drives there are not found.
- A drive can be divided into namespaces, which look like several drives. The driver takes
  the first; `init(registers, dma, memory, {.nsid = 2})` takes the one with number 2. A
  very old drive (NVMe 1.0) cannot say which it has: give it `{.nsid = 1}`.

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

`init` returns what is wrong. To a person, that comes down to a few things:

<!-- example: examples/nvme_faults.cpp#why -->
```cpp
const char* why(nvme::init_error e) {
  using enum nvme::init_error;
  switch (e) {
  case absent:
    return "nobody answers at its registers";
  case disable_timeout:
  case ready_timeout:
  case admin_timeout:
    return "it does not answer in time";
  case controller_fatal:
  case admin_failed:
    return "it reports a failure of its own";
  case no_namespace:
    return "there is no storage on it, or not under this number";
  case no_memory:
    return "the memory is too small, not on a multiple of 4096, or out of the drive's reach";
  default:
    return "this driver does not know how to work with it";
  }
}
```

A drive has `ready_polls` looks at its registers to get ready, 4 million, which is some
seconds: a look takes about a microsecond. After a power cut a drive may need longer. It
says how long at most, in `caps().timeout_500ms` of the driver, and that times 500'000 is
a good value for `{.ready_polls = ...}` in a second `init`. The whole program stands still
while `init` waits, and so it does in `shutdown`, up to some seconds, for a drive that
does not react.

After that, a failed read, write or flush throws a `vtr::failure`:

| kind | |
| --- | --- |
| `io_failure` | the drive reports an error, has given up or is gone |
| `state_conflict` | the drive is write-protected, or somebody has stopped the driver |
| `invalid_argument` | not whole blocks, too many at once, past the end of the drive, or memory not at a multiple of 4 |

A drive that reports an error for one request serves the next one.

The driver keeps no clock. A request that the drive never answers is waited for until
somebody stops the driver, so let somebody ask:

<!-- example: examples/disk_guard.hpp#guard -->
```cpp
// Beside a program that waits for the drive. Once a second it asks whether the drive has given up.
// One that has work and finishes nothing at all for `limit` is switched off, so that nobody waits
// for it any longer.
template <class Disk>
vtr::task<void> guard(Disk& disk, vtr::exec::executor& loop, vtr::time::duration limit,
                      vtr::io::cancel_token stop) {
  auto well = loop.now(); // when the drive last finished something, or had nothing to do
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

// Runs `work`, which uses the drive. Throws what `work` throws, and that is `closed` or an I/O
// failure when the drive has been silent for 30 seconds or has given up.
template <class Disk>
vtr::task<void> guarded(Disk& disk, vtr::exec::executor& loop, vtr::task<void> work) {
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, std::move(work),
                               guard(disk, loop, vtr::time::seconds(30), stop.token()));
}
```

`check_device` is true once, when it finds that the drive has given up or is gone, and
then its requests have failed already; afterwards `disk.running()` says it. After
`shutdown`, whoever waits gets the failure `closed`. A single lost answer among many good
ones goes unnoticed here, and whoever waits for it waits on.

This program saves a block so, on seven drives:

<!-- example: examples/nvme_faults.cpp#life -->
```cpp
// It writes without a look at what is there, because these drives are the bench's own.
vtr::task<void> life(bench<>& on, std::span<std::byte> block) {
  try {
    co_await guarded(on.disk, on.loop, save(on.disk, 7, block));
    std::puts("saved");
  } catch (const vtr::failure& failed) {
    std::printf("%s, after %d s\n", failed.what(),
                static_cast<int>(on.clock.now().ns / 1'000'000'000));
  }
}
```


<!-- output: examples/nvme_faults.out -->
```text
good:        saved
worn:        I/O failure, after 0 s
locked:      read-only, after 0 s
silent:      closed, after 30 s
broken:      I/O failure, after 0 s
dead:        does not start: it does not answer in time
gone:        does not start: nobody answers at its registers
```

After `shutdown` the buffers are yours again, also when the drive does not react to it:
the driver takes away its right to touch memory. A new `init` starts it again, and the
program that got the failure may call it at once. Choose the
limit with care: some drives stop for seconds to clean up. A block that `save` was
writing at that moment may be the old one, the new one, or on a drive without protection
against it, unreadable.

## Testing your program

The drives above are the model, with a little done to each:

<!-- example: examples/nvme_faults.cpp#drives -->
```cpp
drive good;
try_on("good:", good);

drive worn;
worn.force_status = 0x281; // "unrecovered read error"
try_on("worn:", worn);

drive locked({.write_protected = true});
try_on("locked:", locked);

drive silent;
silent.stall = true; // it takes requests and never answers
try_on("silent:", silent);

drive broken;
broken.stall = true;
try_on("broken:", broken, [](drive& chip) { chip.set_fatal(); }); // after it has started

drive dead({.never_ready = true});
try_on("dead:", dead);

drive gone({.absent = true});
try_on("gone:", gone);
```

`chip.media()` is all of its bytes, for you to prepare and to look at afterwards.
`violations` lists each rule of the specification that the driver broke, and stays empty
unless you change the driver. A `drive` has 2048 blocks of 512 bytes, all zero, and
`drive({.block_size = 4096, .blocks = 1000})` is one with other blocks. With `hold` you
choose the moment of the answers: `release()` gives all that wait, and with `reverse` the
newest first. The bench's clock is only a number, so 30 seconds take no time.

For a run with QEMU, give it `-drive if=none,id=d0,format=raw,file=disk.img` and `-device
nvme,drive=d0,serial=1`.

## Where it stands

Grade: **informed demo**, by [five points](../../plan/phase-12l-usage.md#the-rubric).

It reads and writes QEMU's drive and passes the same tests as our other disks. It knows no
interrupts, no way to tell a drive which blocks are free (trim), and one queue. Before you
trust it with data, try it on your drive, with nothing on it that you would miss.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `return registers.probe(device, bridge, hw::uncached_mmio{}) &&` breaks 1: finding,
  waking and greeting a drive are two calls, with the memory by their side. Wanted:
  `drive.start(device, bridge, map, dma)`, with its memory in the object.
- `vtr::lease blocks = vtr::lease::borrow(bytes); // room for bytes, none in it yet`
  breaks 1: a program that has bytes and a place for them needs a `save` of its own.
  Wanted: `co_await disk.write_blocks(place, bytes, block_write::fua)`.
- `return "it does not answer in time";` breaks 2: the errors of `init` have names and no
  text. Wanted: `describe(started.error())`.
- `disk.shutdown();` breaks 4: a request has no time limit, and `init` counts reads of a
  register, not seconds, though the drive says how long it may take. Wanted: a clock in
  `init`, and `{.time_limit = seconds(30)}`.
- `struct no_sleep { // the loop asks the drive again and again` breaks 4: a program that
  waits for its drive keeps the processor awake. Wanted: `{.vector = 0}`, as `virtio` has
  it.
- `using driver = nvme::legacy::device<drive, nvme::testing::host_dma>;` breaks 4: files
  need another type of driver than blocks do. Wanted: `fat::volume` on `nvme::device`.
- `co_await vtr::when_all(load_pieces(disk, job), load_pieces(disk, job), load_pieces(disk, job),`
  breaks 1: eight at a time is eight times the same line. Wanted:
  `co_await block::load(disk, first, into)`.
- `#include "../tests/sim_controller.hpp" // the model: only a bench needs it` breaks 5:
  the model is in the library's own tests, where a program outside this repository cannot
  include it. Wanted: `#include <vtr/nvme/testing/sim_controller.hpp>`.
- Held by the release check: `vtr/nvme/nvme.hpp config`.
