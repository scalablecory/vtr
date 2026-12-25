# drive: a few files on a card, FAT or exFAT

Your machine has a slot, and somebody puts a card in. It is a small one with FAT, or a
large one with exFAT, with a partition table or without, and the last time it was pulled
out in the middle of a write. You want to add a line to a file and keep some settings. A
drive finds the volume, puts it in order, and does that: one call for each, and what you
wrote is on the card when the call returns.

There are two of them with the same calls: `fat::drive`, from [fat](../fat/USAGE.md), and
`exfat::drive`, from [exfat](../exfat/USAGE.md). Those guides show each in a program of
its own. This page is for a program that may meet both.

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
#include <cstddef>
#include <cstdio>
#include <string_view>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exfat/drive.hpp>
#include <vtr/fat/drive.hpp>

using card_type = vtr::block::memory_device<>;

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
  std::vector<std::byte> small(1 << 20), large(1 << 20);
  card_type small_card({.volatile_cache = false}, small, {}, {});
  card_type large_card({.volatile_cache = false}, large, {}, {});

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
- **`erase_and_format`** erases, and no other call does. It stands here because the two
  cards are new. In your program put it behind a button, and say there what goes: the one
  partition that this drive would take, or **the whole card with all of its partitions**
  when none is for this drive. Afterwards the `.ours` file is there, and empty.

Each call here looks for the card, uses it and lets go of it, so the card may be another
one the next time. For a program that writes often, `drive.open()` and `drive.close()`
around the calls leave that out.

These are coroutines: a call takes its frames from the default pool and gives them back.
The largest single one is 7.3 KB over FAT and 12.4 KB over exFAT, with Clang. While it is
open, a drive holds memory too ([What differs](#what-differs)).

Link `vtr::fat`, `vtr::exfat`, `vtr::block` and `vtr::executor`, and on Linux
`vtr_allocators_hosted_pages` for the memory.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Take either kind of card

FAT is on most cards of up to 32 GB, and exFAT on the larger ones. A gate in an orchard
takes what it gets:

<!-- example: examples/drive_either.cpp#either -->
```cpp
constexpr const char* log = "/orchard-gate.csv"; // a name that no other program gives a file

// Whether the card is one for exFAT, by what the drive for FAT says of it. It only reads.
vtr::task<bool> is_for_exfat(auto& fat_drive) {
  try {
    co_await fat_drive.open({.read_only = true});
  } catch (const vtr::invalid_argument& e) {
    if (e.is(vtr::drive::error::other_exfat) || e.is(vtr::drive::error::other_partitions))
      co_return true;
    throw; // exFAT would not help
  }
  co_await fat_drive.close();
  co_return false;
}

// Does `work` with the drive that fits the card: the one that has our log, or else the first.
vtr::task<void> with_drive(auto& card, auto work) {
  vtr::fat::drive small(card, {.ours = log});
  vtr::exfat::drive large(card, {.ours = log});
  bool use_large = co_await large.holds(log);
  if (!use_large)
    use_large = co_await is_for_exfat(small);
  if (use_large)
    co_await work(large);
  else
    co_await work(small);
}

vtr::task<void> write_down(auto& card, std::string_view line) {
  co_await with_drive(card, [line](auto& drive) { return drive.append(log, line); });
}

// Only when a person has said that the card is theirs. It erases nothing.
vtr::task<void> it_is_mine(auto& card) {
  co_await with_drive(card, [](auto& drive) { return drive.repair(); });
}
```

`card` is any device of this repository in its usual form: a card in a slot, a stick, a
disk. The program tries it with cards of several kinds. The last one is pulled out during
the first write of all, before the log is on it:

<!-- output: examples/drive_either.out -->
```text
FAT: written
exFAT: written
exFAT, in a partition: written
FAT twice: more than one partition of this disk could be meant: the program has to name one
a new card: nothing known is on this disk: see that it is the right one
somebody's films: this disk holds something that this program does not know: see that it is the right one
pulled out: the disk failed to read or write: see that it is still connected, and try again
put in again: the card was pulled out while something was written, and nothing shows that it is this program's: if it is yours, repair() it
"it is mine": written
```

- **Only a card for exFAT leads to the other drive.** An empty slot, a card that fails, a
  new one and a damaged one throw, and say so.
- **On a disk with both kinds of volume** the log stays where it is. When there is none
  yet, it goes to the FAT one. When two volumes of one kind fit, the drive takes neither.
  If all of your disks have a GPT, name the partition: `{.ours = log, .partition =
  u"orchard"}`. A disk without that name is then refused.
- **A card that was pulled before your file was on it asks for a person.** `it_is_mine`
  is for their button.
- **A new card stays new.** When you format it, choose the drive by the size of the card:
  PCs expect FAT up to 32 GB, and exFAT above.

The search costs a few reads for each line. A program that has both drives in it also
carries the code of both file systems. If you hand out the cards yourself, take one.

### What differs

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
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

using disk_type = vtr::block::memory_device<>;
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
  std::vector<std::byte> memory = std::vector<std::byte>(2048 * 512);
  disk_type disk{{.volatile_cache = false}, memory, {}, {}};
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

## When it goes wrong

Each failure is thrown as a `vtr::failure`, and `what()` is a text for the person at the
machine. What you may want to tell apart:

- **`io_failure`**: the card failed, or none is there. The drive is closed then. The next
  call looks for the card again, so there is nothing to clean up.
- **`invalid_argument`**: the card holds something that is not for this drive, the file is
  longer than your memory, or a name is one that a file cannot have.
- **`state_conflict`**: nothing known is on the card, as on a new one, or it needs a repair
  that a person has to allow: `e.is(vtr::drive::error::needs_repair)`.
- **`malformed_data`**: the partition table or the volume is damaged. With
  `drive::error::changed` from an `append`, the card failed to save, and the file is
  shorter than it was.
- **`out_of_space`**: the card is full, or there was no memory. `what()` says which.

After an `append` that threw, some or all of the new bytes may be in the file. A program
that adds the line again may have it twice. After a `keep` that threw, the old contents
are there or the new ones.

Catch inside the coroutine, as `evening` does: a failure that leaves `vtr::exec::run` stops
the program. So does a second call while the first one runs. Let coroutines take turns with
a `vtr::sync::mutex`.

## Testing your program

The card in the examples is `vtr::block::memory_device`, a disk in memory, and
`card.cut_power_after_writes(n, {.seed = s})` cuts its power in the middle of the `n`-th
write, with other damage for each seed. After `card.power_on()` your program starts again.
The examples say `.volatile_cache = false`: such a card loses nothing that it had
answered. A real one does, until a flush. For that leave it out, and give two vectors of
bytes as large as the disk in place of the two `{}`, as
[`exfat_drive.cpp`](../exfat/examples/exfat_drive.cpp) does. It cuts at each write. For a
card that is pulled out there is [sd](../sd/USAGE.md#testing-your-program)'s, in a slot.

Write the code that you test as `evening` is, with `auto& drive`, and run it over both.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The calls are the ones that we want, and no power cut in the tests cost a setting. On a
card that QEMU simulates both drives kept their files through 220 starts each. No real
card or stick has been tried.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::task<bool> is_for_exfat(auto& fat_drive) {` breaks 3: a program that takes either
  kind of card has to ask one drive, and then use the other. Wanted: `vtr::any_drive
  drive(card, {.ours = log});`.
- `vtr::fat::drive fat(small_card, {.ours = coins});` breaks 1: the reader has to know why a
  drive wants the name of a file. Wanted: a drive that makes a mark of its own.
- "Waiting until a card comes" breaks 4: a program asks again and again. Wanted:
  `co_await drive.changed();`.
- "Making directories, reading a file in parts and listing files" breaks 4: for those the
  program takes `volume()`, whose calls return their errors and want buffers. Wanted:
  `drive.list("/logs")`.
