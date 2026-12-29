# drive: a few files on a card, FAT or exFAT

Your machine has a slot, and somebody puts a card in. It is a small one with FAT, or a
large one with exFAT, with a partition table or without, and the last time it was pulled
out in the middle of a write. You want to add a line to a file and keep some settings. A
drive finds the volume, puts it in order, and does that: one call for each, and what you
wrote is on the card when the call returns.

There are two of them with the same calls: `fat::drive`, from [fat](../fat/USAGE.md), and
`exfat::drive`, from [exfat](../exfat/USAGE.md). Those guides show each in a program of
its own. This page has what is common to both, and what differs.

Under Linux or Windows let the system mount the card, and use plain files: that is less
code. Without a system, FatFs is a well-known C library that has met many cards, and it
reads both kinds. These drives have met only simulated ones. What they add is the repair
after a cut, settings that are never half written, and an answer to whose card it is.

## A first program

A jukebox counts its coins, and remembers how loud it was:

<!-- example: examples/drive_first.cpp -->
```cpp
// A jukebox counts its coins and remembers its volume, on a small card with FAT and on a large one
// with exFAT. The program is the same. The cards are pieces of memory here.
#include <array>
#include <cstdio>
#include <string_view>
#include <vtr/block/simulated_disk.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exfat/drive.hpp>
#include <vtr/fat/drive.hpp>

using card_type = vtr::block::simulated_disk;

// Names that no other program gives a file.
constexpr const char* coins = "/jukebox-coins.txt";
constexpr const char* settings = "/jukebox-settings.txt";

vtr::task<void> evening(auto& drive, const char* card) {
  try {
    co_await drive.append(coins, "20:15 one coin\n"); // a line at the end
    co_await drive.append(coins, "20:40 two coins\n");
    co_await drive.keep(settings, "volume 7\n"); // the whole file, new
    co_await drive.keep(settings, "volume 4\n");

    std::array<char, 1000> memory;
    const auto text = co_await drive.load(settings, memory); // nothing when there is no such file
    const std::string_view now = text.value_or("no settings\n");
    std::printf("%s: %.*s", card, static_cast<int>(now.size()), now.data());
  } catch (const vtr::failure& e) {
    std::printf("%s: %s\n", card, e.what());
  }
}

int main() {
  card_type small_card({.blocks = 2048}), large_card({.blocks = 2048});

  vtr::fat::drive fat(small_card, {.ours = coins});
  vtr::exfat::drive exfat(large_card, {.ours = coins});
  vtr::exec::run(fat.erase_and_format(), small_card); // as a card comes from the shop
  vtr::exec::run(exfat.erase_and_format(), large_card);

  vtr::exec::run(evening(fat, "FAT"), small_card);
  vtr::exec::run(evening(exfat, "exFAT"), large_card);

  vtr::fat::drive wrong(large_card, {.ours = coins});
  vtr::exec::run(evening(wrong, "exFAT, with a drive for FAT"), large_card);
}
```

<!-- output: examples/drive_first.out -->
```text
FAT: volume 4
exFAT: volume 4
exFAT, with a drive for FAT: this disk holds an exFAT volume, and the program wants another kind
```

`evening` does not know which drive it has. A drive takes its own kind of volume only, and
throws for anything else.

- **`append`** adds to the end of a file, and makes the file when there is none.
- **`keep`** replaces a whole file. After a power cut the old contents are there or the new
  ones, never a mixture. The card needs room for both.
- **`load`** reads a whole file into your memory. It gives nothing when there is no such
  file, and throws when the file is longer than the memory.
- **`.ours`** is the name of a file by which the drive knows your card. A card that was
  pulled out during a write needs a repair. When that file is on it, the drive makes the
  repair without a question. On any other card the write may have been somebody's film, so
  the drive throws, and a person has to say `repair()`. Take a name that no other program
  gives a file, and write that file first.
- **`erase_and_format`** erases a blank card, or a card or disk whose one partition for
  files is FAT, exFAT or NTFS, with everything on it. **A disk out of a Windows computer
  in a USB adapter is such a one, and so is a Raspberry Pi's card**, which then no longer
  starts the Pi. It stands here because the two cards are new; in your program put it
  behind a button. Everything else it refuses, and says so. Afterwards the
  `.ours` file is there, and empty. [Before you erase](#before-you-erase) has how to ask
  first.

Each call here looks for the card, uses it and lets go of it, so the card may be another
one the next time. For a program that writes often, `drive.open()` and `drive.close()`
around the calls leave that out.

These are coroutines: a call takes its frames from the default pool and gives them back.
With Clang the largest single one is 5.1 KB, while the partition table is read, and 5.7 KB
when a FAT volume is repaired. While it is open, a drive holds memory too ([FAT or
exFAT](#fat-or-exfat)).

Link `vtr::fat`, `vtr::exfat`, `vtr::block` and `vtr::executor`, and on Linux
`vtr_allocators_hosted_pages` for the memory.

A card may be of either kind, and you do not hand them out yourself? `vtr::any_drive` has
these calls too, and looks what is there: [any-drive](../any-drive/USAGE.md). There is
also the way to wait until somebody puts a card in.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## A file a day, and room for the next one

A weather station fills a card in a year. It removes its oldest days, and shows a day on
its display:

<!-- example: examples/drive_days.cpp#days -->
```cpp
constexpr const char* directory = "/weather";

// Files from other people can lie there too: ours have such names.
bool is_a_day(const vtr::drive::entry& file) {
  return !file.is_directory && file.name.size() == 14 && file.name.ends_with(".csv") &&
         file.name[4] == '-' && file.name[7] == '-';
}

// Removes the oldest days until `bytes` are free, but not the last one.
vtr::task<void> make_room(auto& drive, std::uint64_t bytes) {
  vtr::drive::listing files = co_await drive.list(directory); // empty when it is not there
  std::ranges::sort(files, {}, &vtr::drive::entry::name);
  auto days = std::ranges::count_if(files, is_a_day);
  for (const vtr::drive::entry& file : files) {
    if (!is_a_day(file))
      continue;
    if (days-- <= 1 || co_await drive.free_bytes() >= bytes)
      co_return;
    co_await drive.remove(std::string(directory) + "/" + std::string(file.name));
    std::printf("removed %.*s\n", static_cast<int>(file.name.size()), file.name.data());
  }
}

vtr::task<void> write_down(auto& drive, const std::string& day, const std::string& line) {
  co_await make_room(drive, 100'000);
  co_await drive.make_directory(directory); // does nothing when it is there
  co_await drive.append(std::string(directory) + "/" + day + ".csv", line);
}

// Shows a file of any length, in pieces of the memory's size.
vtr::task<void> show(auto& drive, const std::string& path) {
  std::array<char, 512> memory;
  std::uint64_t at = 0;
  while (const auto piece = co_await drive.read(path, at, memory)) { // nothing: no such file
    if (piece->empty())
      break; // its end
    std::printf("%.*s", static_cast<int>(piece->size()), piece->data());
    at += piece->size();
  }
}
```

The files get their dates from a clock. It is any object with a `unix_ms()`, and
`minutes_east` says where the place is that the dates are for:

<!-- example: examples/drive_days.cpp#clock -->
```cpp
vtr::fat::drive drive(card, clock, {.ours = "/weather-station.txt", .minutes_east = 60});
```

On a card with room for five days:

<!-- output: examples/drive_days.out -->
```text
removed 2026-12-26.csv
2026-12-31.csv 60014 bytes, changed on 2026-12-31
2026-12-27.csv 60014 bytes, changed on 2026-12-27
2026-12-28.csv 60014 bytes, changed on 2026-12-28
2026-12-29.csv 60014 bytes, changed on 2026-12-29
2026-12-30.csv 60014 bytes, changed on 2026-12-30
-2.5 C at six
```

- **`list`** gives what is in a directory, in the order of the card, and nothing for a
  directory that is not there. A stranger's card can have a hundred thousand names in one:
  `drive.list(path, {.at_most = 50})` stops there, and `is_whole()` of the answer is
  false.
- **`read`** gives a part of a file, as many bytes as the memory takes; at the end of the
  file it gives none, and for a missing file nothing at all. For a small file `load` is
  shorter.
- **`remove`** removes a file or an empty directory, and says whether there was one.
- **`free_bytes`** counts the free clusters once and then remembers the number, as long as
  the drive is open. Around many calls put `open()` and `close()`: a closed drive counts
  each time.
- **`make_directory`** makes those above it too.
- While the clock says a year before 1980, as one that nobody has set, a file keeps the
  date that it has, and a new one gets the first of January 1980.

### FAT or exFAT

The calls are the same. Around them:

| | FAT | exFAT |
|---|---|---|
| memory of an open drive, at blocks of 512 bytes | 8 KB | 16 KB |
| flushes of a `keep` on an open drive | 12 | 7 |
| flushes of an `append` on an open drive | 2 | 2 |
| after a cut in the middle of an `append` | lines from before can be missing | bytes that are not yours can stand behind the last line |
| until the repair after such a cut | `load` gives what is left | `load` of that file can throw, as damaged |

**The last two rows are the ones to plan for.** They need a card that leaves a block half
old and half new when the power goes. A program that reads its log when it starts calls
`open()` first: that repairs a card with your `.ours` file on it. If each line counts,
give each a checksum, and copy the log now and then. A file from `keep` is not affected.

`drive.last_repair()` gives the report of a repair, once, from the drive that made it.
Over FAT, `tails` above 0 says that lines may be missing, but 0 does not prove that none
are. Over exFAT, `notes` counts the files that may have other bytes at their end.

A repair takes two bits of memory for each cluster while it runs: 488 KB for a card of
32 GB with FAT. For large cards [exfat](../exfat/USAGE.md#what-it-costs) has the numbers.

Over both, a PC may show `jukebox-settings.txt.1A2B3C4D.new` in place of
`jukebox-settings.txt` after a cut. All of the settings are in it. `load` finds them there,
and the next `keep` gives the file its name back.

## Take the right disk of several

A machine with three disks keeps its diary on one of them. `holds` says whether a file is
there:

<!-- example: examples/drive_choose.cpp -->
```cpp
// Several disks, and one of them is the program's: it takes the one that has its file. The
// others are left as they are.
#include <array>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vtr/block/simulated_disk.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

using disk_type = vtr::block::simulated_disk;
using drive_type = vtr::fat::drive<disk_type>;

constexpr const char* diary = "/cellar-diary.txt"; // a name that no other program gives

// Writes to the disk if it has the diary. A disk that fails is said, and the next one is tried.
vtr::task<void> look_at(drive_type& drive, const char* name) {
  try {
    if (!co_await drive.holds(diary)) {
      std::printf("%s: no diary\n", name);
      co_return;
    }
    co_await drive.append(diary, "the second day\n");
    std::array<char, 1000> memory; // a longer diary throws
    const std::string_view all = (co_await drive.load(diary, memory)).value_or("");
    std::printf("%s: the diary is here\n%.*s", name, static_cast<int>(all.size()), all.data());
  } catch (const vtr::failure& e) {
    std::printf("%s: %s\n", name, e.what());
  }
}

vtr::task<void> prepare(disk_type& disk, const char* file) {
  drive_type drive(disk, {.ours = file});
  co_await drive.erase_and_format();
  co_await drive.append(file, "the first day\n");
}

// A disk made of memory, and the drive on it.
struct bay {
  const char* name;
  disk_type disk{{.blocks = 2048}};
  drive_type drive{disk, {.ours = diary}};
};

int main() {
  bay fresh{.name = "a new disk"}, friends{.name = "a friend's"}, own{.name = "ours"};
  vtr::exec::run(prepare(friends.disk, "/holiday.txt"), friends.disk);
  vtr::exec::run(prepare(own.disk, diary), own.disk);

  for (bay* one : {&fresh, &friends, &own})
    vtr::exec::run(look_at(one->drive, one->name), one->disk);
}
```

<!-- output: examples/drive_choose.out -->
```text
a new disk: no diary
a friend's: no diary
ours: the diary is here
the first day
the second day
```

`holds` only reads. It is false for a disk without the file, whatever else is on it. It is
false for your own disk too when its volume or partition table is damaged. **So false does
not mean that a disk is free.** `drive.open({.read_only = true})` throws, and says why. When
a disk fails or no card is in the slot, `holds` throws, and the program goes on to the next.

## Before you erase

`erase_and_format` takes a blank card, or a card or disk whose one partition for files is
FAT, exFAT or NTFS, with everything on it: a Windows disk in a USB adapter too, and a
Raspberry Pi's card, where the start-up partition is that one. So the button says that the
disk will be erased, and nothing else in the program calls it, least of all a failure. For
a disk that it refuses, show the person what is there and ask:

<!-- example: examples/drive_erase.cpp#button -->
```cpp
// Whoever pressed the button has read that the disk will be erased.
vtr::task<bool> make_usable(drive_type& drive) {
  try {
    co_await drive.erase_and_format();
    std::puts("ready");
    co_return true;
  } catch (const vtr::failure& e) {
    std::printf("not erased: %s\n", e.what());
    co_return false;
  }
}

// For a disk that was refused. `ask` shows its text to the person, and waits for yes or no.
vtr::task<void> ask_and_erase(drive_type& drive, auto ask) {
  try {
    const vtr::drive::partition_there there = co_await drive.partition_to_erase();
    std::array<char, 200> text;
    std::snprintf(text.data(), text.size(), "partition %u, %llu KiB: %s. Erase it?",
                  unsigned{there.part.number}, static_cast<unsigned long long>(there.bytes / 1024),
                  vtr::partition::describe(there.holds));
    const bool yes = co_await ask(text.data());
    if (!yes)
      co_return;
    co_await drive.erase_partition(there); // throws when it is another one by now
    std::puts("ready");
  } catch (const vtr::failure& e) {
    std::printf("not erased: %s\n", e.what());
  }
}
```

A new disk, and one that a Linux computer used, which the person first keeps and then
gives away:

<!-- output: examples/drive_erase.out -->
```text
-- a new disk
ready
-- a Linux disk
not erased: this disk is divided into partitions, and none of them holds files that this program can use
partition 1, 1024 KiB: this disk holds something that this program does not know. Erase it? no
partition 1, 1024 KiB: this disk holds something that this program does not know. Erase it? yes
ready
```

- **Do you want to ask every time?** Begin with `partition_to_erase`, and leave
  `erase_and_format` out. It is for a disk with partitions: it throws for a blank one.
- **`erase_partition`** takes the partition that was shown, whatever is in it, and writes
  nothing outside of it. When another disk is there by now, or something else is in the
  partition, it throws.
- **`erase_whole_disk`** takes **all partitions with everything in them**, and asks
  nothing. Give it a button of its own. When the power fails at its beginning, somebody
  has to press that button again.
- **A blank disk takes a while**: up to 39 MiB are read before the first write, half a
  second on a fast card and 15 s over a slow SPI.
  `erase_and_format(how, {.stop = token, .out_found = &place})` can be stopped, and tells
  where it met something.
- **It cannot see everything.** What lies only between the places that it reads, or
  belongs to a system that it does not know and hides behind an old, whole volume, is
  erased. The [README](README.md#known-hazards) has the places.

## When it goes wrong

Each failure is thrown as a `vtr::failure`, and `what()` is a text for the person at the
machine. What you may want to tell apart:

- **`io_failure`**: the card failed, or none is there. The drive is closed then. The next
  call looks for the card again, so there is nothing to clean up. A card that goes away in
  the middle of a call and is back at once is `vtr::drive::error::was_away`: make the call
  again, and it uses the card as it is now
  ([an example](../any-drive/USAGE.md#hold-a-card-for-longer)). When every call fails so
  though the card is there, an exFAT card may have lost a part of its list of files:
  `co_await drive.open_from_copies()` then lists and reads the others.
- **`io_failure` with `e.is(vtr::drive::error::first_block_lost)`**: the card has lost the
  block that says what is on it, as some do when the power goes while they write it. There
  is an old copy, which may be of somebody's earlier files, so no call uses it by itself.
  Ask the person. To save the files, `co_await drive.open_from_copies()`, list them, and
  save each under its `own_name()`. Look at each, since its bytes can be another file's:
  most of all those with `may_be_deleted`, which somebody may have deleted. When the
  list's `is_whole()` is false, names may be missing. Then
  `co_await drive.erase_whole_disk()` makes the card usable again, empty. No call repairs
  it with its files: nothing on it proves that it is still this person's.
  Your logger stops here on an exFAT card, whose first block is written each time. On
  FAT32 it is not, and the logger goes on: take that for a card in a place where the power
  fails.
- **`io_failure` with `file_table_lost` or `copy_unproven`**: FAT has lost a part of the
  list that says where files are, and the second list could not take its place. Files that
  do not need that part are read as always. `what()` says which call helps.
- **`drive.reads_copy()`** is true after a call that met such a block, also one that went
  well: show it as a warning that the card is failing.
- **`invalid_argument`**: the card holds something that is not for this drive, the file is
  longer than your memory, or a name is one that a file cannot have.
- **`state_conflict`**: nothing known is on the card, as on a new one, or it needs a repair
  that a person has to allow: `e.is(vtr::drive::error::needs_repair)`.
- **`malformed_data`**: the partition table or the volume is damaged. With
  `drive::error::changed` from an `append`, the card failed to save, and the file is
  shorter than it was. With `beyond_repair` no repair can say which files are right:
  `load()` those that you want to save elsewhere, then `erase_and_format()` the card.
- **`out_of_space`**: the card is full, or there was no memory. `what()` says which.

After an `append` that threw, some or all of the new bytes may be in the file. A program
that adds the line again may have it twice. After a `keep` that threw, the old contents
are there or the new ones.

Catch inside the coroutine, as `evening` does: a failure that leaves `vtr::exec::run`
stops the program.

Several coroutines can use one drive. A call waits until those before it have ended. When
some calls belong together, as a `load` and the `keep` of what it became, let the
coroutines take turns with a `vtr::sync::mutex` around both.

## Testing your program

The card in the examples is `vtr::block::simulated_disk`, a disk in memory, which like a
real one loses in a power cut what was not flushed. `vtr::block::at_every_cut` runs your
program on it, cuts the power at each of its writes, a hundred times with other damage,
and asks you each time whether what is left is right:
[`exfat_drive.cpp`](../exfat/examples/exfat_drive.cpp) is a camera that is tested so, and
[block](../block/USAGE.md) explains it. For a card that is pulled out there is
[sd](../sd/USAGE.md#testing-your-program)'s, in a slot.

Write the code that you test as `evening` is, with `auto& drive`, and run it over both.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The calls are the ones that we want, and no power cut in the tests cost a setting. On a
card that QEMU simulates both drives kept their files through 220 starts each. No real
card or stick has been tried.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::fat::drive fat(small_card, {.ours = coins});` breaks 1: the reader has to know why
  a drive wants the name of a file. A mark that the drive makes by itself would not do:
  each program with this library would take the others' cards for its own.
- `co_await drive.remove(std::string(directory) + "/" + std::string(file.name));` breaks
  1: the path of a listed file is put together by hand. Wanted:
  `co_await drive.remove(file.path());`.
