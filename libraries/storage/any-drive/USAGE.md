# any-drive: keep files on whatever card somebody puts in

Your machine writes to a memory card or a stick, and other people bring it: a small one
with FAT, a large one with exFAT, one that has a camera's films on it, one straight from
the shop. They pull it out when they feel like it, and read it on a PC.

`vtr::any_drive` takes what is there. Adding a line is one call, and the line is on the
card when the call returns.

Under Linux or Windows let the system mount the card, and use plain files: that is less
code. If you hand out the cards yourself, take [the drive of one file
system](../drive/USAGE.md): the calls are the same, and the program is smaller.

## A first program

A museum's guest book writes to the card of the day:

<!-- example: examples/drive_guests.cpp -->
```cpp
// A museum's guest book. In the morning somebody puts a card in, and nobody asks of which kind it
// is: the cards of two days are here, pieces of memory.
#include <cstddef>
#include <cstdio>
#include <string_view>
#include <vector>
#include <vtr/any_drive/any_drive.hpp>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>

using card_type = vtr::block::memory_device<>;

constexpr const char* book = "/guest-book.txt"; // a name that no other program gives a file

vtr::task<void> sign(card_type& card, std::string_view guest) {
  vtr::any_drive drive(card, {.ours = book});
  try {
    co_await drive.append(book, guest); // a line at the end

    const auto files = co_await drive.list("/");
    for (const auto& file : files)
      std::printf("%.*s: %u bytes\n", static_cast<int>(file.name.size()), file.name.data(),
                  static_cast<unsigned>(file.size));
  } catch (const vtr::failure& e) {
    std::printf("not written: %s\n", e.what());
  }
}

int main() {
  std::vector<std::byte> first(1 << 20), second(1 << 20), third(1 << 20);
  card_type monday({.volatile_cache = false}, first, {}, {});
  card_type tuesday({.volatile_cache = false}, second, {}, {});
  card_type wednesday({.volatile_cache = false}, third, {}, {}); // nobody has formatted it

  vtr::fat::drive small(monday);
  vtr::exfat::drive large(tuesday);
  vtr::exec::run(small.erase_and_format(), monday); // as the cards come from the shop
  vtr::exec::run(large.erase_and_format(), tuesday);

  vtr::exec::run(sign(monday, "Ada: we liked the clocks\n"), monday);
  vtr::exec::run(sign(tuesday, "Tom: more dinosaurs please\n"), tuesday);
  vtr::exec::run(sign(wednesday, "Eve: lovely\n"), wednesday);
}
```

<!-- output: examples/drive_guests.out -->
```text
guest-book.txt: 25 bytes
guest-book.txt: 27 bytes
not written: nothing known is on this disk: see that it is the right one
```

- **`append`** adds to the end of a file, and makes the file when there is none.
- **`list`** gives the names, sizes and dates in a directory.
- **`.ours`** names a file by which the drive knows your card. A card that was pulled out
  during a write has to be repaired; when that file is on it, the drive does so without a
  question. Without `.ours`, or on a card that does not have the file yet, the write may
  have been somebody's film, so the calls throw until a person has said `repair()`.

A drive also replaces a whole file (`keep`), reads one (`load`, or `read` for a part of
it), makes directories and removes files, as [drive](../drive/USAGE.md) shows.

Link `vtr::any-drive`, `vtr::block` and `vtr::executor`, and on Linux
`vtr_allocators_hosted_pages` for the memory.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Greet each card that somebody puts in

The gate of an orchard writes down when it opens and closes, and the people who work there
change its cards. Two coroutines share one drive. One waits for the gate, the other for
the people:

<!-- example: examples/drive_any.cpp#gate -->
```cpp
// A name that no other program gives a file: a card with this file on it is ours.
constexpr const char* log = "/orchard-gate.csv";

// Each time the gate moves. Lines that found no card wait for the next time.
vtr::task<void> write_down(auto& drive, auto& gate) {
  std::string lines;
  while (const auto event = co_await gate.next()) {
    lines += *event + "\n";
    try {
      co_await drive.append(log, lines);
      std::printf("%s: written\n", event->c_str());
      lines.clear();
    } catch (const vtr::failure& e) {
      std::printf("%s: later, since %s\n", event->c_str(), e.what());
    }
  }
}

// Each time somebody puts a card in.
vtr::task<void> greet(auto& drive, vtr::io::cancel_token stop) {
  while (co_await drive.changed(stop)) {
    try {
      co_await drive.append(log, ""); // makes the file, and so the card ours
      const auto files = co_await drive.list("/");
      const auto megabytes = static_cast<unsigned>(co_await drive.free_bytes() / 1'000'000);
      std::printf("a card with %zu files, and room for %u MB\n", files.size(), megabytes);
      for (const auto& file : files)
        std::printf("  %.*s, of %d-%02u-%02u\n", static_cast<int>(file.name.size()),
                    file.name.data(), file.changed.year, file.changed.month, file.changed.day);
    } catch (const vtr::failure& e) {
      std::printf("not a card for the gate: %s\n", e.what());
    }
  }
}
```

<!-- example: examples/drive_any.cpp#main -->
```cpp
vtr::any_drive drive(card, clock, {.ours = log});
vtr::io::cancel_source stopping;
loop.spawn(greet(drive, stopping.token()));
```

`card` is an `sd::card` in a slot here, on a simulated controller, and `clock` anything
that has `unix_ms()`, for the dates of the files. This is a day at the gate:

<!-- output: examples/drive_any.out -->
```text
06:10,open: later, since no card or disk answers: see that it is in its place
a card with 2 files, and room for 8 MB
  holiday.txt, of 1980-01-01
  orchard-gate.csv, of 2027-04-25
09:30,closed: written
12:00,open: later, since no card or disk answers: see that it is in its place
a card with 2 files, and room for 8 MB
  song.txt, of 1980-01-01
  orchard-gate.csv, of 2027-04-25
15:45,closed: written
not a card for the gate: nothing known is on this disk: see that it is the right one
18:05,open: later, since nothing known is on this disk: see that it is the right one
```

At eight somebody puts in a card with FAT, and at one another person one with exFAT. The
last card is new, and has no file system at all.

- **When `append` throws**, the lines stay in the program for the next try. After a
  failure in the middle some of them may be on the card already, and then they are there
  twice.
- **`changed`** waits until a card is put in, and tells each one once, at most half a
  second later. It works while other calls run, and needs a device that can tell: a slot
  with a card detect wire, or a USB stick. For another device it does not compile. It
  also waits after a failure: when a card is full or not the gate's, the loop comes back
  to `changed`, which returns with the next card.
- **An `append` of nothing** makes the `.ours` file. `greet` does it at once, so that a
  card is the gate's before the first line, and a pull during that line needs no person.
- **The two coroutines need no lock.** A call waits until the ones before it have ended.

## Hold a card for longer

Each call looks for the card, uses it, and lets go of it, so that it may be pulled out
between two calls. A program that writes often opens the drive and leaves it open. Here a
greenhouse writes its temperature every ten minutes. The gardener takes the card to a PC
twice, writes a note into the same file, and puts the card back: at 12:15, between two
lines, and at 12:30, while a line is written. The slot has no wire that tells of cards.

<!-- example: examples/drive_hold.cpp#hold -->
```cpp
constexpr const char* log = "/greenhouse.csv";

vtr::task<void> write_down(auto& drive, auto& thermometer) {
  std::string lines; // those that are not safe on the card yet
  while (const auto line = co_await thermometer.next()) {
    lines += *line + "\n";
    try {
      if (!drive.is_open())
        co_await drive.open(); // and it stays open
      co_await drive.append(log, lines);
      std::printf("%s: written\n", line->c_str());
      lines.clear();
    } catch (const vtr::failure& e) {
      std::printf("%s: kept, since %s\n", line->c_str(), e.what());
    }
  }
}
```

<!-- output: examples/drive_hold.out -->
```text
12:00,24.1: written
12:10,24.6: written
12:20,25.2: written
12:30,25.0: kept, since the card was taken out meanwhile: save again what you were saving, it may not be on the card
12:40,24.8: written

/greenhouse.csv
12:00,24.1
12:10,24.6
I have opened a window. Mia
12:20,25.2
And closed it. Mia
12:30,25.0
12:40,24.8
```

- **Between two calls** the card may go and come back, or another one may come. The next
  call finds that out, forgets what the drive remembered, and goes on with the card that
  is there. So the call at 12:20 adds its line behind the note.
- **In the middle of a call** the card's going is a failure, `was_away`: nobody can tell
  whether the line is on the card. The drive is closed then, and the next call opens the
  card as it is now. When you want to tell this from other failures, ask
  `e.is(vtr::drive::error::was_away)`.
- **Keep the lines until `append` returns.** After a failure in the middle they may be on
  the card already, and the next try writes them once more. If that matters, give each
  line a number or its time, as here, and drop the second one when you read the file.
- **A `read` that goes on in the middle of a file** throws `was_away` too, so that no file
  is put together from two cards. Read it again from its beginning.
- **`remove` and `keep`** throw `was_away` when the card was away since the last call. The
  name came from the card that was there, and on another one the picture of that name is
  somebody else's. Look at the card again before you say it a second time.
- **The `.ours` file is asked for again.** Somebody else's card in the same slot is not
  repaired, and says what is wrong with it.
- **`co_await drive.close()`** before the card goes leaves it as a PC expects it, with
  nothing to repair.

## Say what is wrong with a card, and put it right

Cards of every kind, one after the other. The last one is pulled out during the first line
of all, before the log is on it:

<!-- output: examples/drive_mixed.out -->
```text
FAT: written
exFAT: written
exFAT, in a partition: written
one of each: more than one partition of this disk could be meant: the program has to name one
somebody's films: this disk holds something that this program does not know: see that it is the right one
a new card: nothing known is on this disk: see that it is the right one
after make_new(): written
pulled out: the disk failed to read or write: see that it is still connected, and try again
put in again: the card was pulled out while something was written, and nothing shows that it is this program's: if it is yours, repair() it
after it_is_mine(): written
```

The texts are `what()` of the failure that was thrown, and are for the person at the
machine. Two of these cards need that person's word:

<!-- example: examples/drive_mixed.cpp#person -->
```cpp
// Only when a person has said that the card is theirs. It erases nothing.
vtr::task<void> it_is_mine(auto& drive) {
  try {
    co_await drive.repair();
  } catch (const vtr::failure& e) {
    std::printf("not repaired: %s\n", e.what());
  }
}

// Only when a person has said that the card may be erased.
vtr::task<void> make_new(auto& drive) {
  try {
    co_await drive.erase_and_format({.label = "ORCHARD"});
  } catch (const vtr::failure& e) {
    std::printf("not formatted: %s\n", e.what());
  }
}
```

- **`erase_and_format` erases** a blank card, or a card or disk whose one partition for
  files is FAT, exFAT or NTFS, with everything on it: a Windows disk in a USB adapter too,
  and a Raspberry Pi's card, which then no longer starts the Pi. Put it behind a button
  that says so. The new volume is of the kind that was there. A card without one gets FAT
  up to 32 GB and exFAT above, as PCs expect.
- **It refuses everything else**: another system's partitions or files, more than one
  partition that could be meant, a damaged list of them. Then show the person what is
  there with `partition_to_erase`, and take just that with `erase_partition`
  ([an example](../drive/USAGE.md#before-you-erase)), or give **the whole card with all of
  its partitions** to `erase_whole_disk`, behind a button of its own.
- **On a card with one volume of each kind** the drive takes the one with the `.ours`
  file. When neither has it, or both do, it takes none. If all of your disks have a GPT,
  name the partition: `{.ours = log, .partition = u"orchard"}`.
- **`last_repair`** says once what a repair changed. `files_cut` above 0 means that lines
  may be missing at the end of a file, `files_unsure` that a file may have bytes at its
  end that are not its own.

### What it costs

A call on a drive that is not open reads two blocks more than the drive of one file system
does. An open drive holds the memory of the file system that is there, 8 KB for FAT and 16
KB for exFAT at blocks of 512 bytes. The frames of a call come from the default pool. With
Clang the largest is 5.1 KB, while the partition table is read, and 5.7 KB when a FAT
volume is repaired. The program has the code of both file systems in it.

`changed` looks at the slot four times a second, only while somebody waits. It asks
nothing of the card.

## When it goes wrong

The failures are those of [drive](../drive/USAGE.md#when-it-goes-wrong), and are thrown as
a `vtr::failure`. One thing is different. The code of a full card is
`fat::error::no_space` on one card and `exfat::error::no_space` on another. Catch the
kind, `vtr::out_of_space`, or compare `e.code()`, which is the same for both.

Catch inside the coroutine, as `write_down` and `greet` do. A failure that leaves a
coroutine that was given to `loop.spawn` stops the program.

## Testing your program

`examples/drive_any.cpp` has a slot, its cards and a whole day in it, on a simulated
clock: the day takes no time. The slot is `sd`'s ([Testing your
program](../sd/USAGE.md#testing-your-program)); to put a card in, say `present = true` and
count `inserted` up. For a card whose power is cut in the middle of a write take
`vtr::block::memory_device`, as `examples/drive_mixed.cpp` does.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The calls are the ones that we want. No real card, slot or stick has been tried.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `co_await drive.append(log, ""); // makes the file, and so the card ours` breaks 1: the
  reader has to know why a card needs that. A mark that the drive makes by itself would
  not do: each program with this library would take the others' cards for its own.
- "Telling a card that is exchanged in a USB reader" breaks 4: such a program finds the
  next card when it writes. Wanted: `changed` asks the reader.
