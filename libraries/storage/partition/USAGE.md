# partition: a place of its own on a card, and what is on a disk

A door keeps its settings on a memory card. The card is new, or it was the door's
yesterday, or it is full of somebody's photos. The door has to find its own place again,
make it once, and never write over the photos. The power may go at any moment of that.
This library does it in two calls, and names the place `settings`.

It also tells what is on any disk or disk image, and makes the table of an image.

On Linux, `sfdisk` and `sgdisk` do both from a shell, and the kernel gives each partition
as a device. If your program runs there and an installer has prepared the disk, take
those. This library is for a program that has no such system under it, or that has to
prepare the card by itself, or that works on disk images.

## A first program

A door counts how often it was opened. It starts three times with one card in memory. Then
its first start is tried again, with a power cut at each write:

<!-- example: examples/partition_first.cpp -->
```cpp
// The door opens on three days, with a card that was blank on the first one. Then that first day
// is tried again, with a power cut at each of its writes to the card.
#include "door.hpp"

#include <cstddef>
#include <cstdio>
#include <vector>
#include <vtr/block/at_every_cut.hpp>
#include <vtr/exec/run.hpp>

vtr::task<std::uint32_t> start(vtr::io::block_device auto& card,
                               vtr::random::entropy_source auto& chance) {
  co_await door::make_partitions(card, chance);
  co_return co_await door::count_opening(card);
}

vtr::task<bool> opens_once(vtr::io::block_device auto& card,
                           vtr::random::entropy_source auto& chance) {
  const std::uint32_t opened = co_await start(card, chance);
  co_return opened == 1;
}

int main() {
  vtr::random::seeded_source chance(1);              // a real door: vtr::random::system_source
  vtr::block::simulated_disk card({.blocks = 8192}); // 4 MiB of zeros
  for (int day = 1; day <= 3; ++day)
    std::printf("openings so far: %u\n", vtr::exec::run(start(card, chance), card));

  const std::vector<std::byte> blank(4 << 20);
  const auto tried = vtr::block::at_every_cut(
      blank, [&](auto& disk) { return door::make_partitions(disk, chance); },
      [&](auto& disk) { return opens_once(disk, chance); }, {.tries = 3});
  std::printf("%d power cuts, and the next start was wrong after %d of them\n",
              static_cast<int>(tried.cuts), static_cast<int>(tried.wrong));
  return tried.ok() ? 0 : 1;
}
```

What the door does with its card is in `door.hpp`, beside it:

<!-- example: examples/door.hpp -->
```cpp
// A door that counts how often it was opened, in a partition of its own on a card.
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/kept/value.hpp>
#include <vtr/partition/disk.hpp>

namespace door {

namespace partition = vtr::partition;

struct settings {
  std::uint32_t opened = 0;
};

// What a card of the door holds: 1 MiB for the settings, and the rest for a log.
inline constexpr partition::new_partition parts[] = {{.name = "settings", .bytes = 1 << 20},
                                                     {.name = "log"}};

// The settings at the beginning of their partition, safe from a power cut (vtr::kept).
auto kept_in(vtr::io::block_device auto& part) {
  return vtr::kept::value<settings>(part, {.at = 0, .name = "door"});
}

// Writes what a new partition has to hold at first. The log needs nothing.
vtr::task<void> prepare(vtr::io::block_device auto& part, std::string_view name) {
  if (name == "settings")
    co_await kept_in(part).claim(); // this place is ours
}

// Makes the two partitions on a blank card. On one that has them it does nothing.
vtr::task<void> make_partitions(vtr::io::block_device auto& card,
                                vtr::random::entropy_source auto& chance) {
  co_await partition::make_table(
      card, parts, chance, [](auto& part, std::string_view name) { return prepare(part, name); });
}

// The door opens. How often it did so far, with this time.
vtr::task<std::uint32_t> count_opening(vtr::io::block_device auto& card) {
  auto part = co_await partition::open(card, "settings"); // a disk that ends where it does
  auto kept = kept_in(part);
  settings now = co_await kept.load_or(settings{});
  ++now.opened;
  co_await kept.save(now);
  co_return now.opened;
}

} // namespace door
```

<!-- output: examples/partition_first.out -->
```text
openings so far: 1
openings so far: 2
openings so far: 3
141 power cuts, and the next start was wrong after 0 of them
```

The first three lines are the three days, and the last one is the test. `make_table` makes
the partitions on a blank card. Where partitions with just these names, sizes and types
are there already, it changes nothing, so the door calls it at each start. Every other
card is refused, also one with these partitions and one more. `open` gives the partition
with that name as a disk of its own: it begins at 0, ends where the partition does, and
nothing written to it can land outside. The card must outlive it.

**The function at the end of `make_table` writes what a new partition holds at first.** It
runs before anybody can find the partition. So a first start leaves no card with a
partition and nothing in it, wherever the power goes: the next one does all of it again.
Here it [claims the place](../kept/USAGE.md#keep-it-on-a-card-or-in-a-disk-image) for the
settings, since `kept` writes only to a place that is its own. Without such a function
each partition begins with 1 MiB of zeros. Write it as a coroutine with `co_await` in it,
as here: a `return kept_in(part).claim();` would hand out a task of something that is
gone.

**Behind its first MiB a partition holds whatever the card held before**, also after
`erase_whole_disk`. The log of a door that looks for its own end would find the records
from before the erase, and go on behind them. Write zeros over all of it in `prepare`, or
write the number of the partition into each record: `table.find("log")->unique` is another
one after each erase.

`chance` gives the random numbers that tell one card from another. A real door takes
`vtr::random::system_source` from `<vtr/random/system.hpp>`, as the next program does; the
seeded one makes the same card each time, for a test.
The card in memory and the power cuts come from [block](../block/USAGE.md), where the last
lines are explained.

A partition has a name of up to 36 letters. Its size is in bytes, and only the last one
may be without: it gets the rest. The partitions begin at whole MiB, so a card needs about
2 MiB more than all sizes together. Link `vtr::partition`, and here `vtr::kept`,
`vtr::block`, `vtr::executor` and `vtr::random`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Start a device with a real card

A card in use has more to tell than "blank" or "mine". This is the start of the same door
with its card in a file, through Linux's [`uring`](../../../hal/linux/uring/README.md):

<!-- example: examples/partition_door.cpp#start -->
```cpp
vtr::task<void> start(vtr::io::block_device auto& card, vtr::random::entropy_source auto& chance) {
  try {
    co_await door::make_partitions(card, chance);
  } catch (const vtr::state_conflict& e) {
    // An older door made this card with other sizes: they stay, with what is in them.
    if (!e.is(partition::disk_error::other_sizes))
      throw;
  }
  try {
    const auto done = co_await partition::repair(card);
    if (done != partition::repaired::nothing)
      std::puts(partition::describe(done));
  } catch (const vtr::failure& e) {
    std::printf("not repaired: %s\n", e.what()); // the door may open all the same
  }
  const std::uint32_t opened = co_await door::count_opening(card);
  std::printf("openings so far: %u\n", opened);
}
```

A table is on the card twice, and `make_table` is content when one copy is sound. Then
`repair` writes the damaged one anew, and does nothing on a healthy card. Call it before
`open`, which refuses a card whose first copy is damaged: such a card is one accident away
from losing everything.

For cards that are not blank, and for a damage that `repair` refuses, the door has two
options for a person:

<!-- example: examples/partition_door.cpp#erase -->
```cpp
// For a person who has said that all on this card may go.
vtr::task<void> erase(vtr::io::block_device auto& card, vtr::random::entropy_source auto& chance) {
  co_await partition::erase_whole_disk(
      card, door::parts, chance,
      [](auto& part, std::string_view name) { return door::prepare(part, name); });
  std::puts("this card is the door's");
}
```

<!-- example: examples/partition_door.cpp#read -->
```cpp
// The way to the settings when open() throws and repair() does too.
vtr::task<void> read(vtr::io::block_device auto& card) {
  const auto table = co_await partition::read_table(card);
  const auto info = table.find("settings");
  if (!info) {
    std::puts("there are no settings on this card");
    co_return;
  }
  auto part = info->on(card);
  const auto now = co_await door::kept_in(part).load_or(door::settings{});
  std::printf("openings so far: %u\n", now.opened);
}
```

A script damages the card between the calls:

<!-- output: examples/partition_door.out -->
```text
-- a blank card
$ partition_door card.img
openings so far: 1
$ partition_door card.img
openings so far: 2
-- a few bytes of the table are lost
$ partition_door card.img
the first copy of the partition table was damaged, and is written anew
openings so far: 3
$ partition_door card.img
openings so far: 4
-- a program lies on the first copy of the table
$ partition_door card.img
not repaired: something else lies where the damaged copy of the partition table was, perhaps a boot loader: nothing was written. The other copy is sound, and read_table() finds the partitions
the first copy of the partition table is damaged and the second one is sound: repair() writes the first anew, or says why not. What is in the partitions is still there, and read_table() finds them
$ partition_door card.img --read
openings so far: 4
-- a card with photos
$ partition_door photos.img
this disk is not blank: something is on it, or was, and a table is made only on a new one
$ partition_door photos.img --erase
this card is the door's
$ partition_door photos.img
openings so far: 1
$ partition_door nowhere.img
nowhere.img: I/O failure
```

- **Most cards from the shop are not blank.** They have a FAT or exFAT volume, and
  `make_table` refuses them. So each device needs its `--erase`: a button held for five
  seconds, or a question on a screen. Never call `erase_whole_disk` because something
  threw. It takes the photos too, and also your own settings when only their table is
  damaged.
- **"Something else lies where the damaged copy was"**: `repair` mends a copy only when
  little of it is wrong, up to 8 bytes in a block. Otherwise a start program may lie there
  that some boards want, and it leaves that alone. The settings are still there. `--read`
  gets them through the second copy, which `read_table` takes by itself. Save them
  somewhere, then let a person erase the card. Don't write through the second copy: it may
  be an older one.
- **The next version of the door wants other sizes.** `make_table` then throws
  `disk_error::other_sizes` and leaves the card alone. The start above goes on with the
  old partitions, which `open` finds by their names as before. A table cannot be changed
  here. For new sizes, copy the settings to some other place, erase, and write them back;
  until they are, that other place has the only ones.
- **After a power cut or an `io_failure`, call the same function again.** `make_table` and
  `repair` go on where they were. When `erase_whole_disk` did not return, the person has
  to press the button once more: `make_table` may say that the card is not blank, or find
  the old partitions, with the old settings in them. If the door is to forget its owner,
  let it say "done" only after `erase_whole_disk` has returned.
- **The card is taken out while a partition is open.** Its next request throws. Drop what
  `open` gave, and start again from the top with the new card. Any call of this library
  that looks for the new card makes the old partition work again, and it would then write
  to the card that is in now.
- **The start of the table is wrong and not only damaged**: block 0, where every reader
  begins, can be read and has something else in it. Then all of this says `no partition
  table`, `--read` too, although the settings are there. Tools for a PC such as `gdisk`
  can bring such a table back.

A partition of this library has a type of its own, unless you name another one in
`new_partition`. By their documents Windows gives it no letter and Linux mounts nothing.
An Android phone may call the card unsupported and **offer to erase it**. We have not
tried any of the three. If people can take the card out, write on the device what is on
it.

## See what is on a disk

This program lists the partitions of an image or a real disk. It only reads:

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
#include <vtr/exec/run.hpp>
#include <vtr/uring/block.hpp>

// An exception must not leave the task that a loop runs, so it is reported here.
vtr::task<int> list(vtr::io::block_device auto& disk, const char* name) {
  try {
    co_await listing::show(disk);
    co_return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "%s: %s\n", name, e.what());
  }
  co_return 1;
}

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
  auto disk = vtr::uring::block_file::open(ring, argv[1], {.read_only = true});
  const int status = vtr::exec::run(loop, list(disk, argv[1]), ring);
  return status != 0 ? status : vtr::end_of_output(); // 1 when a full disk did not take all of it
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s: %s\n", argv[1], e.what());
  return 1;
}
```

The part that looks at the disk is in `partition_list.hpp`, beside it. It takes any disk:

<!-- example: examples/partition_list.hpp -->
```cpp
// Lists the partitions of a disk, as fdisk -l does. The disk may be a card, a drive or a file.
#pragma once

#include <cstdio>
#include <vtr/coro/task.hpp>
#include <vtr/partition/disk.hpp>

namespace listing {

namespace partition = vtr::partition;

vtr::task<void> show(vtr::io::block_device auto& disk) {
  const auto table = co_await partition::read_table(disk);
  if (table.k == partition::kind::none) {
    const auto what = co_await partition::identify(disk);
    std::puts(partition::describe(what));
    co_return;
  }
  std::puts("type                         first      blocks  name");
  for (const partition::partition_info& part : table.partitions()) {
    const auto name = part.name_text(); // empty in the old kind of table, which has no names
    std::printf("%-22s  %10llu  %10llu  %s\n", part.type_name(),
                static_cast<unsigned long long>(part.first),
                static_cast<unsigned long long>(part.count), name.empty() ? "-" : name.c_str());
  }
  if (table.dropped != 0)
    std::printf("and %zu more\n", table.dropped);
  const auto tell = [](const char* which, partition::copy_state copy) {
    if (copy != partition::copy_state::sound && copy != partition::copy_state::absent)
      std::printf("the %s copy of the table %s\n", which, partition::describe(copy));
  };
  tell("first", table.primary);
  tell("second", table.backup);
}

} // namespace listing
```

These are a Raspberry Pi's card, a file of zeros, a letter, and a file that is not there:

<!-- output: examples/partition_file.out -->
```text
$ partition_file card.img
type                         first      blocks  name
FAT                           2048        2048  -
Linux data                    4096        6144  -
Linux data                   12288        4096  -
$ partition_file blank.img
nothing known is on this disk
$ partition_file letter.txt
this disk holds something that this program does not know
$ partition_file nowhere.img
nowhere.img: I/O failure
```

The card has a table of the old kind (MBR), without names. The one with names is the GPT,
the only kind that `make_table` and `open` know. In a table you have read,
`table.find("photos")` looks for a name, and `part.on(disk)` makes a disk of a partition.
Names come from strangers: `name_text` replaces the control characters in one, so that
nobody steers your terminal by it.

When there is no table, `identify` says what the disk looks like. It knows FAT, exFAT and
NTFS on a disk without a table, a table without partitions, and what is left of a GPT.

**"Nothing known" does not mean "empty".** `identify` reads at most 68 blocks. So never
format a disk because of what it says. `make_table` looks at up to 39 MiB before it
writes, and a program that wants a card made usable for files takes
[drive](../drive/USAGE.md).

An image of a disk with blocks of 4096 bytes needs `.block_size = 4096` beside
`.read_only`, since a file does not say so itself.

## Make a disk image

`make_table` works on an image too: open the file with `uring`, or make a
`vtr::block::simulated_disk`, whose `visible()` are its bytes. When you want to say
yourself where each partition lies, `build_gpt` writes a table into memory. `last` is the
last block of the partition, not the one behind it:

<!-- example: examples/partition_image.cpp#make -->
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

<!-- output: examples/partition_image.out -->
```text
type                         first      blocks  name
EFI system                    2048        2048  start
Linux data                    4096       10240  system
Windows or shared data       14336        2015  photos

type                         first      blocks  name
EFI system                    2048        2048  start
Linux data                    4096       10240  system
Windows or shared data       14336        2015  photos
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
somebody confirm the disk's name first. [block](../block/USAGE.md) shows a program that
writes an image and is tried against power cuts.

## When it goes wrong

Every failure is thrown as a `vtr::failure`, and `what()` is a text that you can show. To
act on one, ask for it: `e.is(vtr::partition::disk_error::no_partition)`. This is what a
list and `open` say of a disk that was damaged or copied:

<!-- output: examples/partition_trouble.out -->
```text
-- a bit changed in the first copy
type                         first      blocks  name
Linux data                      64         960  data
the first copy of the table is damaged
open: the first copy of the partition table is damaged and the second one is sound: repair() writes the first anew, or says why not. What is in the partitions is still there, and read_table() finds them
-- and one in the second
no list: the partition table is damaged: its checksum does not match
open: the partition table is damaged: its checksum does not match
-- copied to a larger disk
type                         first      blocks  name
Linux data                      64         960  data
open: yes
-- and then the first copy damaged
no list: the partition table is damaged: its checksum does not match
open: the partition table is damaged: its checksum does not match
-- copied to a smaller disk
no list: the partition table does not fit this disk: it may be a copy of a larger one
open: the partition table does not fit this disk: it may be a copy of a larger one
-- block 0 erased
this disk was divided into partitions, and a part of the list of them is gone: a tool that repairs partition tables may bring it back
open: this disk has no partition table
-- a blank disk
nothing known is on this disk
open: this disk has no partition table
-- block 0 cannot be read
no list: I/O failure
open: I/O failure
-- the first copy cannot be read
type                         first      blocks  name
Linux data                      64         960  data
the first copy of the table could not be read, and may be sound
open: the first copy of the partition table cannot be read, and the second one is sound: repair() writes the first anew, or says why not. What is in the partitions is still there, and read_table() finds them
```

- **Copied to a larger disk**: the second copy is then in the middle. The list does not
  show that, because the first copy says where the second one is. Once the first one is
  damaged, you get an error, or the table that the larger disk had before.
- **Block 0 erased**: the partitions are still there, whole, and only the way to them is
  not. A program that takes this for "no partition", and makes one, destroys them.
  `make_table` refuses such a disk.
- **The disk cannot be read**: that says nothing about what is on it. Try again a few
  times, not for ever.
- **The second copy may be old.** A tool that died while it changed the table leaves two
  different ones. While both can be read, you get the first one's partitions, and
  `copies_differ` is true. When `primary` is not `sound`, nothing can compare them.

A table that passes has been checked: of the partitions that you get, each lies inside the
disk, and none overlaps another of the table. That is not a promise about what is in them.

## What it costs

The memory of the coroutines on the heap while a call runs, and the requests to a disk of
8 MiB with blocks of 512 bytes. With GCC, without optimization, and with Clang, optimized:

<!-- output: examples/partition_cost.gcc.out -->
```text
                     bytes of   reads  writes
                       frames
make_table, blank       20176     186      42
make_table, there       20240      68       0
repair, not needed      28432      67       0
open                    28512      67       0
read_table              28352      67       0
read_table<4>            6336      67       0
```

<!-- output: examples/partition_cost.clang.out -->
```text
                     bytes of   reads  writes
                       frames
make_table, blank       20720     186      42
make_table, there       19216      68       0
repair, not needed      22640      67       0
open                    26736      67       0
read_table              22640      67       0
read_table<4>            4720      67       0
```

Most of that are copies of the table, which has room for 32 partitions. The calls also
take pages for the time that they run, 132 KiB at most. On a small controller, where you
know the disk, `read_table<4>(disk)` keeps the first four partitions and drops the others,
wanted or not; then `table.find("settings")` and `part.on(disk)` do what `open` does,
without its refusal of a damaged first copy. Look at `table.primary` before you write.

`make_table` on a blank card writes 1 MiB of zeros for each partition. On a card that is
large and slow, the look at it and the zeros are the time that the first start takes.

## Testing your program

`vtr::block::simulated_disk` is a disk in memory for a test, and `at_every_cut` tries each
power cut, as the first program does. `disk.fail_reads(block, 1)` makes one block
unreadable until you call `disk.fail_reads(0, 0)`. For tables that you did not make, take
a file and the tools of Linux: `truncate -s 64M card.img`, then `sfdisk card.img` or
`sgdisk`. Both write into a file without root.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The door's calls and the list are what we want them to be. They ran on disks in memory and
on image files, never yet on a real card.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `.unique = guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D01"),` breaks 1: whoever says
  where the partitions lie has to make up their numbers too. Wanted: `build_gpt(image,
  512, chance, parts)`.
- "Changing a table that is there" breaks 4: a door whose next version needs a third
  partition has to erase its card. Wanted: `partition::add(card, {.name = "photos"})`,
  where there is room.
