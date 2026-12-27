# partition: what is on this disk, and where

A card from the shop does not begin with its file system. It begins with a table that says
where the file system is. A PC's disk has a longer one with names, and a second copy at
its end. This library reads both kinds, from anything that can read a block: a card, a
drive, a file or a disk of the simulator. You get the partitions as block ranges, and can
hand one to a file system as if it were a disk.

On Linux, for a look at a disk, `sfdisk -l /dev/sdb` does that already and knows many more
types. The kernel also gives you each partition as a device, and libfdisk reads tables
from C. This library is for a program that has no such system under it, or that reads disk
images. Reading a table by hand looks like ten lines, and then come the checksums, the
second copy, and the disk that was made to break your program. That is what you get here.

It only reads disks. It can also make a table in memory, for an
[image](#make-a-disk-image).

## A first program

This program lists what is on an image or a real disk. It only reads, through Linux's
[`uring`](../../../hal/linux/uring/README.md):

<!-- example: examples/partition_file.cpp -->
```cpp
// Lists the partitions of a disk image or of a real disk. It only reads:
//   partition_file card.img
//   partition_file /dev/sdb
#include "partition_list.hpp"

#include <cstdio>
#include <exception>
#include <vtr/core/output.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/uring/block.hpp>

int main(int argc, char** argv) try {
  if (argc != 2) {
    std::puts("usage: partition_file DISK");
    return 2;
  }
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::puts("no io_uring");
    return 1;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  vtr::io::legacy_block_device<vtr::uring::block_file> disk{
      vtr::uring::block_file::open(ring, argv[1], {.read_only = true})};
  vtr::exec::run(loop, listing::show(disk), ring);
  return vtr::end_of_output(); // 1 when a full disk did not take all of it
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s: %s\n", argv[1], e.what());
  return 1;
}
```

The disk is wrapped in `legacy_block_device`, and yours must be too: this library expects
a failed read as a result, and most disks throw it. Without the wrapper a program
compiles, and a bad first copy of the table is not made good by the second.

The heart of it is in `partition_list.hpp`, beside it, and works for any disk so wrapped:

<!-- example: examples/partition_list.hpp -->
```cpp
// Lists the partitions of a disk, as fdisk -l does. The disk may be a card, a drive or a file.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/partition/identify.hpp>
#include <vtr/partition/partition.hpp>

namespace listing {

namespace partition = vtr::partition;

// The name in a GPT, with a ? for what is not ASCII. A partition in an MBR has none.
inline std::string name_of(const partition::partition_info& part) {
  std::string name;
  for (const char16_t c : part.name) {
    if (c == 0)
      break;
    name += c >= u' ' && c < 0x7f ? static_cast<char>(c) : '?';
  }
  return name;
}

inline const char* type_of(const partition::partition_info& part) {
  namespace gpt = partition::type_guid;
  if (part.type == gpt::efi_system || part.mbr_type == 0xef)
    return "EFI";
  if (part.type == gpt::linux_data || part.mbr_type == 0x83)
    return "Linux";
  if (part.type == gpt::basic_data || part.mbr_type == 0x07)
    return "Windows";
  if (part.mbr_type == 0x0b || part.mbr_type == 0x0c)
    return "FAT32";
  return "other";
}

template <vtr::io::block_device Disk>
vtr::task<void> show(Disk& disk) {
  std::vector<std::byte> memory(disk.geometry().block_size); // for one block at a time
  vtr::lease buffer = vtr::lease::borrow(memory);
  const auto table = co_await partition::read_table(disk, buffer);
  if (!table) {
    std::puts(partition::describe(table.error()));
    co_return;
  }
  if (table->k == partition::kind::none) {
    const auto what = co_await partition::identify(disk, buffer);
    std::puts(what ? partition::describe(*what) : partition::describe(what.error()));
    co_return;
  }
  std::puts("type          first      blocks  name");
  for (const partition::partition_info& part : table->partitions()) {
    const std::string name = name_of(part);
    std::printf("%-7s  %10llu  %10llu  %s\n", type_of(part),
                static_cast<unsigned long long>(part.first),
                static_cast<unsigned long long>(part.count), name.empty() ? "-" : name.c_str());
  }
  if (table->dropped != 0)
    std::printf("and %zu more\n", table->dropped);
  const auto tell = [](const char* which, partition::copy_state copy) {
    if (copy != partition::copy_state::sound && copy != partition::copy_state::absent)
      std::printf("the %s copy of the table %s\n", which, partition::describe(copy));
  };
  tell("first", table->primary);
  tell("second", table->backup);
}

} // namespace listing
```

These are a Raspberry Pi's card, a file of zeros, a letter, and a file that is not there:

<!-- output: examples/partition_file.out -->
```text
$ partition_file card.img
type          first      blocks  name
FAT32          2048        2048  -
Linux          4096        6144  -
Linux         12288        4096  -
$ partition_file blank.img
nothing known is on this disk
$ partition_file letter.txt
this disk holds something that this program does not know
$ partition_file nowhere.img
nowhere.img: I/O failure
```

The third partition of the card is one inside another, which the old kind of table (MBR)
needs for a fifth and more. The library finds those too. Only the new kind (GPT) has
names.

When there is no table, `identify` says what the disk looks like. It knows FAT, exFAT and
NTFS on a disk without a table, a table without partitions, and what is left of a GPT.

**"Nothing known" does not mean "empty".** `identify` reads at most 68 blocks: the first
ones, the last ones and one in between. So never format a disk because of what it says.
Ask a person. `find_data`, in a header of its own, looks for any byte that is not blank,
and reads up to 39 MiB for it. Even that misses what lies only between the places it
reads. A program that wants a card made usable takes [drive](../drive/USAGE.md), which
has these checks in it.

An image of a disk with blocks of 4096 bytes needs `.block_size = 4096` beside
`.read_only`, since a file does not say so itself. With the wrong size, the numbers may be
wrong too.

`read_table` needs memory for one block, which you lend it. A `std::vector` will do,
unless the disk's `geometry().buffer_alignment` is more than 16. The table that it returns
holds 16 partitions and says in `dropped` how many more there were. For more, call
`read_table<128>`. Link `vtr::partition`, and for this program `vtr::uring` and
`vtr::executor`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Use one partition, and only that one

A device keeps its settings in a partition of their own. It finds that by its name:

<!-- example: examples/partition_open.cpp#find -->
```cpp
bool is_called(const partition::partition_info& part, std::u16string_view name) {
  const auto end = std::ranges::find(part.name, u'\0'); // a name of 36 letters has none
  return std::u16string_view(part.name.begin(), end) == name;
}

// Nothing when no partition of the table has that name, or more than one. Throws
// std::bad_expected_access when the table cannot be read, and std::runtime_error when there is
// none or a part of it is not seen: the partition may be there all the same.
vtr::task<std::optional<part_type>> find(disk_type& disk, std::u16string_view name) {
  std::vector<std::byte> memory(disk.geometry().block_size);
  vtr::lease buffer = vtr::lease::borrow(memory);
  const auto table = (co_await partition::read_table<32>(disk, buffer)).value();
  if (table.k == partition::kind::none)
    throw std::runtime_error("no table is found");
  if (table.k == partition::kind::gpt && table.primary != partition::copy_state::sound)
    throw std::runtime_error("the second copy of the table may be an old one");
  if (table.dropped != 0)
    throw std::runtime_error("more than 32 partitions");
  std::optional<part_type> found;
  for (const partition::partition_info& part : table.partitions())
    if (is_called(part, name)) {
      if (found)
        co_return std::nullopt;
      found.emplace(disk, part.first, part.count);
    }
  co_return found;
}
```

It is strict, because somebody will write there. A file system's `first` and `count` from
an old table are somebody else's data.

`disk_type` is the disk in memory of [block](../block/USAGE.md), and `part_type` a
`vtr::block::slice` of it: a disk that starts at 0 and ends where the partition does. The
whole disk must outlive it. Give it to a file system, or write to it yourself:

<!-- example: examples/partition_open.cpp#use -->
```cpp
vtr::task<void> use(disk_type& disk, std::u16string_view name) {
  auto part = co_await find(disk, name);
  if (!part) {
    std::puts("no such partition, or two");
    co_return;
  }
  std::printf("%llu blocks\n", static_cast<unsigned long long>(part->geometry().block_count));

  std::vector<std::byte> memory(part->geometry().block_size, std::byte{0x2a});
  for (const std::uint64_t block : {std::uint64_t{0}, part->geometry().block_count}) {
    vtr::lease bytes = vtr::lease::borrow(memory);
    bytes.commit(static_cast<std::uint32_t>(memory.size()));
    const auto written = co_await part->write_blocks(block, std::move(bytes));
    std::printf("block %llu: %s\n", static_cast<unsigned long long>(block),
                written.status ? "written" : vtr::errc_name(written.status.error()));
  }
  const auto safe = co_await part->flush(); // of the whole disk
  std::printf("safe from a power cut: %s\n", safe ? "yes" : "no");
}
```

It ran on a partition of 256 blocks, then with a name that is not there, on a disk that
failed once, and at last with block 0 erased:

<!-- output: examples/partition_open.out -->
```text
256 blocks
block 0: written
block 256: invalid argument
safe from a power cut: yes
no such partition, or two
changed: block 4096 yes, block 4352 no
cannot tell: the disk could not be read: check it and its connection
cannot tell: no table is found
```

Block 256 is the first one behind the partition. It was refused, and nothing changed
there. "No such partition, or two" is the answer for "photos": the table was read, and has
none. Two of one name are possible, since nothing in a table forbids that.

**The last two lines are another case.** The partition is still there, and only the way to
it is not. A program that takes them for "no such partition", and makes one, destroys it.

A partition in an MBR has no name. There, look at `mbr_type`: 0x0c is FAT32, 0x83 is
Linux, and 0x07 is NTFS or exFAT.

## Make a disk image

`build_gpt` writes a table into memory, both copies of it. `last` is the last block of the
partition, not the one behind it:

<!-- example: examples/partition_first.cpp#make -->
```cpp
using partition::guid;
std::vector<std::byte> image(8 << 20); // 16384 blocks of 512 bytes
const std::array parts{
    partition::gpt_spec{.type = partition::type_guid::efi_system,
                        .unique = guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D01"),
                        .first = 2048,
                        .last = 4095,
                        .name = "start"},
    partition::gpt_spec{.type = partition::type_guid::linux_data,
                        .unique = guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D02"),
                        .first = 4096,
                        .last = 14335,
                        .name = "system"},
    partition::gpt_spec{.type = partition::type_guid::basic_data,
                        .unique = guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D03"),
                        .first = 14336,
                        .last = 16350,
                        .name = "photos"}};
if (!partition::build_gpt(image, 512, guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D00"), parts))
  return 1; // too small for a table, or too many partitions
```

Listed, and once more after something wrote over the first copy:

<!-- output: examples/partition_first.out -->
```text
type          first      blocks  name
EFI            2048        2048  start
Linux          4096       10240  system
Windows       14336        2015  photos

type          first      blocks  name
EFI            2048        2048  start
Linux          4096       10240  system
Windows       14336        2015  photos
the first copy of the table is damaged
```

**`build_gpt` returns `false`, and writes nothing, for partitions that no reader would
take**: one that ends behind the disk, lies over another, or has zeros for its type, as a
mistyped number becomes. `layout_for(blocks, 512)` says which blocks may be used.

The numbers with the dashes tell one disk from another. Make new ones for each disk, with
`uuidgen` for example. `build_mbr` makes the old kind, in the first block, for up to four
partitions, and refuses the same mistakes. Tell it how many blocks the disk has, or it
cannot see that a partition ends behind it.

It writes to memory only. Writing the image to a disk replaces what is there, so let
somebody confirm the disk's name first.

## When it goes wrong

`read_table` returns an error in place of a table, and `describe` has a text for each. An
error means that no good second copy was found either. Do not take the text for the whole
reason: it is about the first copy, and one changed bit can look like a table of another
kind. This is what the list shows for a disk that was damaged or copied:

<!-- output: examples/partition_trouble.out -->
```text
-- a bit changed in the first copy
type          first      blocks  name
Linux            64         960  data
the first copy of the table is damaged
-- and one in the second
the partition table is damaged: its checksum does not match
-- copied to a larger disk
type          first      blocks  name
Linux            64         960  data
-- and then the first copy damaged
the partition table is damaged: its checksum does not match
-- copied to a smaller disk
the partition table does not fit this disk: it may be a copy of a larger one
-- block 0 erased
this disk was divided into partitions, and a part of the list of them is gone: a tool that repairs partition tables may bring it back
-- a blank disk
nothing known is on this disk
-- block 0 cannot be read
the disk could not be read: check it and its connection
-- the first copy cannot be read
type          first      blocks  name
Linux            64         960  data
the first copy of the table could not be read, and may be sound
```

- **One copy is not good**: you still get the partitions, and `primary` or `backup` says
  what is with it. `damaged` needs a tool that repairs partition tables, since nothing
  does here: on Linux `sgdisk -e`, or `sfdisk` with the command `write`. `unreadable`
  says nothing about the copy: read it once more. `foreign` is a second copy that is
  sound and not the first one's, but another disk's or another size's.
- **The second copy may be old.** A program that died while it changed the table leaves
  two different ones. While both can be read, you get the first one's partitions, and
  `copies_differ` is true. When `primary` is not `sound`, nothing can compare them: show
  the partitions, and do not write by them. `find` above refuses.
- **Copied to a larger disk**: the second copy is then in the middle. The list does not
  show that, because the first copy says where the second one is. Once the first one is
  damaged, you get an error, or the table that the larger disk had before.
- **Block 0 erased**: the table is still there, whole, and `read_table` does not find it. A
  disk with a GPT is known by a mark in block 0. `identify` looks behind it.
- **The disk cannot be read**: that says nothing about what is on it. Try again a few
  times, not for ever: memory that is too small for a block gives the same error. Never
  take this, or any error, for an empty disk.

A table that passes has been checked: of the partitions that you get, each lies inside the
disk, and none overlaps another of the table. That is not a promise about what is in them.

## What it costs

A GPT takes 67 reads of one block, one after the other: block 0, two copies of the table's
first block, and twice 32 blocks for its 128 places. With blocks of 4096 bytes it is less.
The memory is on the heap while `read_table` runs. With GCC, without optimization, and
with Clang, optimized:

<!-- output: examples/partition_cost.gcc.out -->
```text
                     bytes of   reads
                     frames
an MBR                 8720        1
a GPT                  9744       67
a table: 2224 bytes
```

<!-- output: examples/partition_cost.clang.out -->
```text
                     bytes of   reads
                     frames
an MBR                 6224        1
a GPT                  7504       67
a table: 2224 bytes
```

Most of that are copies of the table: 2,224 bytes for 16 partitions, and about eight times
as much for 128. On a small controller, where you know the disk, take a smaller number:
`read_table<4>`. It keeps the first four and drops the others, wanted or not.

## Testing your program

Every disk on this page but the files is `block`'s disk in memory,
`vtr::block::legacy::memory_device<>` from `<vtr/block/legacy.hpp>`, which needs no
wrapper. Make an image with `build_gpt`, damage it by hand
(`image[512 + 56] ^= std::byte{1};`), and let your program look at it. `disk.fail_next(1)`
makes the next request fail, a read or not.

For tables that you did not make, take a file and the tools of Linux: `truncate -s 64M
card.img`, then `sfdisk card.img` or `sgdisk`. Both write into a file without root.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Reading is ready for disks from strangers: random and damaged tables have been tried on
it, and it stays inside the disk. What a program writes around it is too much.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::lease buffer = vtr::lease::borrow(memory);` breaks 1: the caller makes room for
  one block. Wanted: `co_await partition::read_table(disk)`.
- `vtr::io::legacy_block_device<vtr::uring::block_file> disk{` breaks 1: the disks of
  today throw, and this library takes those of yesterday, which do not. Wanted:
  `partition::read_table(file)`.
- `bool is_called(const partition::partition_info& part, std::u16string_view name) {`
  breaks 4: names are UTF-16 with zeros behind. Wanted: `table.find(u8"settings")`.
- `found.emplace(disk, part.first, part.count);` breaks 4: a range has to be made a disk
  by hand. Wanted: `part.on(disk)`.
- `inline const char* type_of(const partition::partition_info& part) {` breaks 4: the
  library knows three of the GPT's types and none of the MBR's. Wanted:
  `part.type_name()`.
- "Writing tables to a device" breaks 4: a card cannot be partitioned from a program
  without its own loop. Wanted: `co_await partition::write_gpt(disk, parts)`.
- "repairing a damaged header" breaks 4: a damaged copy is reported and stays. Wanted:
  `co_await partition::repair(disk)`.
