# fat: files on a memory card that any PC can open

A weather station writes its readings to a memory card. Its owner pulls the card out, puts
it into a laptop and opens the file. That works because both know the same file system,
and on small cards it is FAT. With this library your program knows it too: directories,
long names, reading, writing, and putting a card in order after a power cut. It needs no
operating system, and takes whatever holds blocks of 512 bytes or more: a card, a
partition, an image file, a piece of memory.

On a PC that mounts the card by itself, use the files that it gives you. Cards of more
than 32 GB usually come with exFAT, which is not FAT: for those there is
[`exfat`](../exfat/README.md).

## A first program

The station's log for a month. There is no card yet, so a piece of memory stands in for
it, and the program saves that as `card.img` at the end.

<!-- example: examples/fat_first.cpp -->
```cpp
// A weather station's log on a memory card. The card is a piece of memory here, which the
// program saves as card.img at the end: a PC opens that file as it would the card.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <fstream>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>

namespace fat = vtr::fat;

using card_type = vtr::block::legacy::memory_device<>;
using volume_type = fat::volume<card_type>;

// Adds a line at the end of a file.
vtr::task<void> add(volume_type& volume, fat::file& file, std::string line) {
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));
  bytes.commit(static_cast<std::uint32_t>(line.size()));
  (co_await volume.write(file, file.size, std::move(bytes))).first.value();
}

vtr::task<void> keep_log(card_type& card) {
  std::vector<std::byte> sectors(8 * 512); // the volume keeps the sectors it works on here
  volume_type volume;
  try {
    (co_await fat::format(card, sectors, {.label = "WEATHER"})).value(); // erases the card
    (co_await volume.mount(card, sectors)).value();

    (co_await volume.mkdir("/2026")).value();
    fat::file log =
        (co_await volume.open("/2026/December, kitchen window.csv", {.create = true})).value();
    co_await add(volume, log, "day,celsius\n");
    for (int day = 1; day <= 24; ++day)
      co_await add(volume, log, std::to_string(day) + "," + std::to_string(7 - day / 3) + "\n");

    const fat::file directory = (co_await volume.open("/2026")).value();
    fat::dir_cursor place = volume.list(directory);
    while (const auto entry = co_await volume.next(place))
      std::printf("%5u bytes  %s\n", entry->size, std::string(entry->name_view()).c_str());

    (co_await volume.unmount()).value(); // writes what is left: now the card may be taken out
  } catch (const std::bad_expected_access<fat::error>& failed) {
    std::printf("the card failed: error %d\n", static_cast<int>(failed.error()));
  }
}

int main() {
  std::vector<std::byte> memory(4 << 20); // a card of 4 MiB
  card_type card({.volatile_cache = false}, memory, {}, {});
  vtr::start_detached(keep_log(card));
  while (card.poll()) { // brings each answer of the card to the coroutine that waits for it
  }

  std::ofstream image("card.img", std::ios::binary);
  image.write(reinterpret_cast<const char*>(memory.data()), std::ssize(memory));
}
```

<!-- output: examples/fat_first.out -->
```text
  124 bytes  December, kitchen window.csv
```

**This program erases the card it is given:** that is what `fat::format` does. The next
section keeps what is there.

A PC opens `card.img` as it would the card: mount it, or look into it with
`mdir -i card.img ::/2026` from the mtools.

- `add` appends, because it writes at `file.size`, which `write` moves on. It hands its
  text over as a `vtr::lease`: `borrow` names the memory, and `commit` says how many bytes
  of it are filled. `write` gives the lease back beside its result, hence the `.first`.
- **Nothing is safe on the card before `sync` or `unmount`.** Until then lines may be in
  `sectors` only. A volume that ends without `unmount`, as when an exception leaves the
  function, writes nothing: what came after the last `sync` is gone, and the card needs a
  repair.
- `sectors` is for eight blocks, so its size is eight times the card's block size. It and
  the card have to outlive the volume.
- Each call gives a value or a `fat::error`, and `.value()` throws the error, so one
  `catch` is enough for all of them.
- One thing at a time: a volume has no lock. If several coroutines use it, let them take
  turns with a `vtr::sync::mutex`. And have one `fat::file` for a file that you write to,
  not two: each keeps its own idea of the size, and two of them can damage the card.

Link `vtr::fat` and `vtr::block`, and on Linux `vtr_allocators_hosted_pages` for the
memory of the coroutines.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Keep files on a card

The program above works with the file system itself, and erases its card at each start.
Most programs want less: this line at the end of that file, on the card that is in the
slot, safe when the call returns. That is a `fat::drive`, from `<vtr/fat/drive.hpp>`. This
station keeps its settings and its log:

<!-- example: examples/fat_station.cpp#station -->
```cpp
// Names that only this program gives. The drive has the first one in `.ours`: by it, it knows
// the station's card.
constexpr const char* settings = "/cellar-station.txt";
constexpr const char* log = "/cellar-log.txt";

// The card stays open from here on, so that a call does not look for it again. `done` counts
// the calls that have returned.
vtr::task<void> work(drive_type& drive, std::string_view wanted, int& done) {
  co_await drive.open();
  co_await drive.append(log, "started\n");
  ++done;
  co_await drive.keep(settings, wanted); // the old settings or these, never a half
  ++done;
  co_await drive.append(log, "settings changed\n");
  ++done;
  co_await drive.close();
}
```

It has `vtr::fat::drive drive(card, {.ours = settings});`, and `card` is any device of
this repository in its usual form.

- **`append`** adds to the end of a file, and makes the file when there is none.
- **`keep`** replaces a whole file. When the power goes in the middle, the old contents
  are there or the new ones, never a mixture. It is for settings, not for films.
- **`load`** reads a whole file into your memory. It gives nothing when there is no such
  file, and throws when the file is longer than the memory.
- **Without `open`** each call looks for the card, uses it and lets go of it, so the card
  may be another one the next time. Take that for a line now and then, and `open` when
  nobody can reach the card, or when you write often.
- A failure is thrown as a `vtr::failure`, and `what()` is a text for a person: that no
  card is there, or that this one holds an exFAT volume.

**After a power cut a PC may show `cellar-station.txt.1A2B3C4D.new`** in place of
`cellar-station.txt`. All of the settings are in it. `load` finds them there, and the next
`keep` gives the file its name back. `keep` writes the new file beside the old one, then
removes the old one, then changes the name, for on a FAT volume nobody can do the last two
in one step.

**`.ours` tells the drive which card is the station's.** A card on which a write was
broken off needs a repair before anybody writes to it, and a repair gives away what
belongs to no file yet. On the station's own card that was the station's write, so the
drive repairs it and goes on. On a card without that file it may have been the film of a
camera: the drive throws, and writes nothing. When a person has said that the card is
theirs, call `drive.repair()`. So take a name that no other program gives a file.

**A drive never formats a card by itself.** `erase_and_format()` does, for a person who
said so.

For all else an open drive gives you its volume, with the calls of the first program:

<!-- example: examples/fat_station.cpp#volume -->
```cpp
// Lists the files with their sizes, shows the log piece by piece, whatever its length, and
// removes it when it is long. An open drive gives its volume for that.
vtr::task<void> make_room(drive_type& drive) {
  co_await drive.open();
  auto& volume = drive.volume(); // until close()
  auto place = volume.list(volume.root());
  while (const auto entry = co_await volume.next(place))
    std::printf("%8u %s\n", entry->size, std::string(entry->name_view()).c_str());

  auto file = (co_await volume.open(log, {.write = false})).value();
  std::array<std::byte, 4096> piece;
  for (std::uint64_t at = 0;;) {
    const auto [read, bytes] = co_await volume.read(file, at, vtr::lease::borrow(piece));
    if (read.value() == 0)
      break;
    std::fwrite(piece.data(), 1, *read, stdout);
    at += *read;
  }
  if (file.size > 1'000'000)
    (co_await volume.remove(log)).value();
  co_await drive.close();
}
```

[`fat_station.cpp`](examples/fat_station.cpp) cuts the power at each write of the station,
starts again and looks what is there. Then it lists the files of the last run, and cuts
the power once more ([below](#when-the-power-goes)):

<!-- output: examples/fat_station.out -->
```text
2500 power cuts, something lost 0 times
      11 cellar-station.txt
      25 cellar-log.txt
started
settings changed
the power went while something was written, and the card is repaired
```

While it is open, a drive holds 8 KB of memory for a card with blocks of 512 bytes. An
`append` to an open drive is two writes and two flushes, and a `keep` is twelve flushes.
A card takes a moment for each, and wears a little: keep settings when they change, not
every second.

One call at a time: a second one while the first runs stops the program. Let coroutines
take turns with a `vtr::sync::mutex`.

## Keep a log for years

A station that runs for years starts again and again, also after a power cut, and works
with a card as it comes from the shop. Each start gets a file of its own:

<!-- example: examples/fat_log.cpp#begin -->
```cpp
using drive_type = fat::drive<card_type>;
using volume_type = drive_type::volume_type;

// An empty file that only this station gives a card. By it the drive knows the card again.
constexpr const char* mark = "/cellar-log.id";

vtr::task<void> begin(drive_type& drive) {
  drive.set_time({.year = 2026, .month = 12, .day = 24}); // from your clock
  co_await drive.open();                                  // until close()
  co_await drive.append(mark, "");
  const auto made = co_await drive.volume().mkdir("/log");
  if (!made && made.error() != fat::error::exists)
    made.value(); // throws
}
```

When the card has no FAT file system, `open` throws. The card is new then, or damaged, or
full of somebody's photographs in another file system, and no program can tell those apart
for certain. So the station says what seems to be on it and goes no further. Erasing is a
function of its own, behind a button that somebody has to press:

<!-- example: examples/fat_log.cpp#erase -->
```cpp
// ERASES THE CARD. Call it when a person has said so, and never because of a failure.
vtr::task<void> erase(drive_type& drive) { co_await drive.erase_and_format({.label = "WEATHER"}); }
```

It takes the partition that `open` would take. When there is none that fits, it takes the
whole card, with all of its partitions. When the power goes while it runs, there is
usually no file system left: press the button again.

The drive's repair settles whatever a power cut left. Only a card that something else has
damaged, so that two files stand in the same place, makes it fail with `corrupt`. Then
mount the card yourself, as the first program does, and call `fat::repair` from
`<vtr/fat/check.hpp>` with `{.on_shared = fat::shared_clusters::copy}` as its third
argument. It keeps both files, each with bytes of its own.

Then the station looks what is there. A list ends with `not_found`, and any other error
means that the card could not be read. The loop in the first program stops at both alike.

<!-- example: examples/fat_log.cpp#numbers -->
```cpp
// The files are called 1.csv, 2.csv and so on. 0: this is not one of them.
std::uint32_t number_of(const fat::entry_info& entry) {
  const std::string name(entry.name_view());
  std::uint32_t number = 0;
  std::from_chars(name.data(), name.data() + name.size(), number);
  const bool ours = !entry.is_dir() && number < 1'000'000'000 && // room to count on
                    name == std::to_string(number) + ".csv";
  return ours ? number : 0;
}

std::string path_of(std::uint32_t number) { return "/log/" + std::to_string(number) + ".csv"; }

struct log_files {
  std::uint32_t oldest = 0, newest = 0; // 0: there are none
};

vtr::task<log_files> look_around(volume_type& volume) {
  const fat::file directory = (co_await volume.open("/log", {.write = false})).value();
  log_files all;
  fat::dir_cursor place = volume.list(directory);
  for (;;) {
    const auto entry = co_await volume.next(place);
    if (!entry && entry.error() == fat::error::not_found)
      co_return all; // that was the last one
    const std::uint32_t number = number_of(entry.value());
    if (number == 0)
      continue;
    all.oldest = all.oldest == 0 ? number : std::min(all.oldest, number);
    all.newest = std::max(all.newest, number);
  }
}
```

`number_of` is strict on purpose. People put files of their own on a card, and
`20261224 kitchen.csv` is not the station's number 20,261,224. An entry also tells
`write_date` and `write_time`.

A card that stays in for years fills up, and then the oldest file has to go. **This
deletes files:** anything in `/log` that is called like the station's own.

<!-- example: examples/fat_log.cpp#room -->
```cpp
// Removes the oldest file but `current`, the one being written. Throws when there is none.
vtr::task<void> make_room(volume_type& volume, std::uint32_t current) {
  const log_files all = co_await look_around(volume);
  if (all.oldest == 0 || all.oldest == current)
    throw std::runtime_error("the card is full, and not of this log");
  (co_await volume.remove(path_of(all.oldest))).value();
}

vtr::task<void> add(drive_type& drive, std::uint32_t number, std::string_view text) {
  for (;;) {
    try {
      co_await drive.append(path_of(number), text); // safe when it returns
      co_return;
    } catch (const vtr::out_of_space& e) { // then nothing was added
      if (!e.is(fat::error::no_space))
        throw; // it is the memory
    }
    co_await make_room(drive.volume(), number);
  }
}
```

And now the whole of a start:

<!-- example: examples/fat_log.cpp#station -->
```cpp
vtr::task<void> station(drive_type& drive, int& safe) {
  co_await begin(drive);
  const std::uint32_t number = (co_await look_around(drive.volume())).newest + 1;
  std::string text; // what the card does not have yet
  for (int line = 1; line <= lines_a_start; ++line) {
    text += line_of(line);
    if (line % 10 != 0 && line != lines_a_start)
      continue;
    co_await add(drive, number, std::exchange(text, {}));
    safe = line;
  }
  co_await drive.close();
}
```

- Without `set_time`, all files are dated 1980. It returns false for a year that FAT
  cannot write, as from a clock that nobody has set.
- When `station` throws, the lines that are not on the card yet are lost, and the next
  start repairs the card.

[`fat_log.cpp`](examples/fat_log.cpp) shows the station a card without a file system,
presses the button and starts it. Then it cuts the power at each write of the second
start, in twenty ways, and reads what both starts had written. Last it starts the
station two hundred times on a card that is too small for that:

<!-- output: examples/fat_log.out -->
```text
nothing known is on this disk: see that it is the right one
To erase it and use it for the log, press the button for ten seconds.
340 power cuts: lines were missing after 0
a card of 64 KB after 200 starts: files 119 to 200, the last of 2026-12-24 with 351 bytes
```

### What it costs

[`fat_cost.cpp`](examples/fat_cost.cpp) measures the coroutine frames that each operation
needs at once, and the requests to the card until it returns, each time on a volume that
was just mounted. Where no writes are shown, they come with the next `sync`. With GCC 14
in this repository's debug build:

<!-- output: examples/fat_cost.gcc.out -->
```text
                         bytes of     requests
                         frames   reads writes flushes
nothing                     240       0      0       0
format a card of 8 MiB     3040       2     12       2
mount                      2176       1      1       1
unmount                    1824       0      1       1
make a directory          18512       2      7       3
open a new file in it     18032       2      0       0
the first line, sync       2736       2      5       4
one more, sync             2656       2      2       2
write 64 KiB, sync         2736       2      4       3
read 64 KiB                1808       3      0       0
the next name in a list    5808       1      0       0
remove the file           11568       3      1       1
repair                     6176      38      0       0
the volume: 528 bytes, and 4096 for its sectors
```

- **Where is it allocating?** Only for coroutine frames, from the default pool, which
  keeps them for the next call. You cannot name another place for them. The first line of
  the table is what the measurement itself takes.
- **How large are the frames?** Large, when a name is looked up: 12 to 18 KB here, and
  with an optimizing Clang 20 [up to 15 KB](examples/fat_cost.clang.out). Reading, writing
  and syncing take much less. On a small controller, open your files at the start.
- **What does a line cost the card?** Two writes and two flushes, when it is synced: the
  end of the file and its entry in the directory. When the file grows into a new cluster,
  one more write for each of the card's two tables, and a flush. The first line of a new
  file costs a write and a flush on top of that, so that a power cut cannot give the file
  another one's place. A card wears with each write, so sync many small lines together, as
  the station does, and accept that the last ones can be lost.
- **What does a repair need?** Two bits of memory for each cluster of the card, and time:
  it reads the whole table and every directory. The 38 reads above are for an empty card
  of 8 MiB. An empty card of 32 GB takes 45,771 and 488 KB of memory, and that is before
  the first photograph.
- **How large are the clusters?** `format` chooses as other systems do: 16 KB on a card of
  32 GB. Each file takes whole ones, so for many small files choose smaller ones,
  `{.sectors_per_cluster = 8}`, at the price of larger tables.

## Read a real card, partition and all

A card from a camera has a partition table first, and the file system in a partition.
This program shows a directory or a file of a card in a reader, or of an image of one,
without mounting it. Three layers do it: a device, its partition table, a file system on a
part of it.

<!-- example: examples/fat_card.cpp#layers -->
```cpp
// Looks for a FAT file system in a part of the disk, and shows what is at `path` in it.
vtr::task<bool> show(vtr::block::slice<disk_type> part, std::string path) {
  std::vector<std::byte> sectors(8 * part.geometry().block_size);
  fat::volume<vtr::block::slice<disk_type>> volume;
  const auto mounted = co_await volume.mount(part, sectors, {.read_only = true});
  if (!mounted && mounted.error() == fat::error::not_fat)
    co_return false;

  const auto found = mounted ? co_await volume.open(path, {.write = false})
                             : fat::result<fat::file>(std::unexpected(mounted.error()));
  if (!found)
    std::printf("%s: error %d\n", path.c_str(), static_cast<int>(found.error()));
  else if (found->is_dir())
    co_await show_directory(volume, *found);
  else
    co_await show_file(volume, *found);
  co_return true;
}

vtr::task<void> show_card(disk_type& disk, std::string path) {
  const vtr::io::block_geometry shape = disk.geometry();
  std::vector<std::byte> memory(shape.block_size);
  vtr::lease buffer = vtr::lease::borrow(memory);
  const auto table = co_await partition::read_table(disk, buffer);
  if (!table) {
    std::printf("the partition table: error %d\n", static_cast<int>(table.error()));
    co_return;
  }
  if (table->k == partition::kind::none && // no table: the disk is one file system
      co_await show({disk, 0, shape.block_count}, path))
    co_return;
  for (const partition::partition_info& part : table->partitions())
    if (co_await show({disk, part.first, part.count}, path))
      co_return;
  std::puts("no FAT file system on it");
}
```

`disk_type` is the device. Here it is a file or a device of Linux, opened for reading
only:

<!-- example: examples/fat_card.cpp#open -->
```cpp
disk_type disk{vtr::uring::block_file::open(ring, argv[1], {.read_only = true})};
```

`card.img` is the card of the first program, and `disk.img` the same one with a partition
table before it:

<!-- output: examples/fat_card.out -->
```text
$ fat_card card.img
         0  2026/
$ fat_card card.img /2026
       124  December, kitchen window.csv
$ fat_card disk.img /2026/december, kitchen window.csv
day,celsius
1,7
2,7
3,6
(and so on)
$ fat_card disk.img /2027
/2027: error 5
$ fat_card holiday.jpg
no FAT file system on it
$ fat_card nowhere.img
nowhere.img: I/O failure
```

Errors are numbers here, and 5 is `not_found`. Names are found in capitals or small
letters alike, for the letters A to Z. For others the library does not know that they
belong together: it takes `Été.txt` and `éTÉ.txt` for two files and makes both, and a PC
then shows the same name twice. Keep to one spelling for such names.

For another device, change `disk_type`. Any `io::block_device` in the form that returns
its errors will do: for an SD card on a board that is `vtr::sd::legacy::card` over the
board's SD controller ([`sd`](../sd/README.md)), for an NVMe disk
`vtr::nvme::legacy::device`. The rest stays. Some devices want aligned memory, so give
`sectors` the alignment that `disk.geometry().buffer_alignment` says.

The whole program is [`fat_card.cpp`](examples/fat_card.cpp). It links `vtr::partition`,
`vtr::uring` and `vtr::executor` as well.

## When the power goes

A device that people unplug has to expect it in the middle of a write. This is what you
can count on, with a card that keeps what it was told to flush:

- **A file that was not changed since the last `sync` is as it was.**
- **A file that was being changed** is as it was at its last `sync`, or newer. What was
  written into the middle of it may be old in one sector and new in the next.
- **The card is marked.** Until it is repaired, every write to it fails with
  `needs_repair`. Reading works. A drive repairs the card with its `.ours` file on it.

**There is an exception,** for cards that can leave a single sector half old and half new.
Makers seldom say whether theirs can. On such a card the size of the file that was being
changed can come out too small, 0 at worst. In
[our trials](../../../research/fat-torn-sector/torn_sector.cpp), with the cut at the worst
moment, that came 1 to 19 times in 20,000 cuts. The `append` of a drive has this exception
too, for the lines of earlier calls. Its `keep` does not: it never writes to a file that
is in force.

The lines that were safe are still on the card, but the repair cuts them off with the
rest. A drive tells how many files it did this to:

<!-- example: examples/fat_station.cpp#repaired -->
```cpp
// Call it after a call that wrote: the drive tells of a repair once.
void tell(drive_type& drive) {
  const auto repaired = drive.last_repair();
  if (!repaired)
    return;
  std::puts("the power went while something was written, and the card is repaired");
  if (repaired->tails != 0)
    std::printf("files that may have lost their last lines: %u\n", repaired->tails);
}
```

It counts a file that lost whole clusters. A smaller loss leaves no trace, so 0 does not
prove that every line is there.

To keep such lines, mount the card yourself, as the first program does, and call
`fat::repair` with `{.keep_tails = true}` before a drive writes to it. The file then goes
on to the end of its last cluster, with whatever was there before, so read it line by line
and stop at the first that makes no sense. It does the same to every file whose last lines
were not synced, because the card looks alike in both cases. With `.notes` in the options,
a list tells the names of such files.

So do not keep the only copy of something in a file that you add to. For a log, begin a
new file now and then: the station does so at each start, and one that runs for months
should do it every day. For settings, use `keep`.

**Worse is a card that cannot read a sector after a cut,** as disks with a checksum for
each sector may do. When it is a sector of the directory, the files in it are gone, and no
file system of this kind can help. Keep what the device needs to start in another place:
[`kept`](../kept/USAGE.md) keeps one value on a disk like that.

## When it goes wrong

A program that people use should say what the matter is. `fat::describe` has a text for
each error:

<!-- example: examples/fat_trouble.cpp#say -->
```cpp
void say(const char* what, const fat::result<void>& outcome) {
  std::printf("%s\n    %s\n", what, outcome ? "saved" : fat::describe(outcome.error()));
}
```

[`fat_trouble.cpp`](examples/fat_trouble.cpp) saves notes on cards that all have something
the matter:

<!-- output: examples/fat_trouble.out -->
```text
a new card:
    saved
a note:
    saved
a name with a ?:
    that name cannot be used on a FAT volume
in a missing directory:
    there is no file or directory of that name
mounted to read:
    the file, the volume or the disk can only be read
never formatted:
    no FAT volume was found here: the disk may be empty, or hold another file system
a full card:
    the volume is full, or its first directory takes no more names
after removing a file:
    saved
one more after 170 small files:
    the volume is full, or its first directory takes no more names
and in a directory:
    saved
pulled out:
    the disk failed to read or write: see that it is still connected, and try again
put in again:
    the volume was not unmounted properly the last time: it needs a repair before anything can be written
bad sectors:
    the disk failed to read or write: see that it is still connected, and try again
a small file, elsewhere:
    saved
```

- **`io` and `corrupt` are about the card.** `io` means that it did not do what it was
  told. Ask a few times more, as below. If it stays, try the card in another slot, then
  throw it away. `corrupt` means that it answered, with nonsense.
- **`no_space` is about you.** A write that does not fit changes nothing. But the file was
  opened, so an empty one stays behind, and if `.truncate` emptied an old one, that is
  gone.
- **A card can be full of names.** The first directory of a small card, up to half a
  gigabyte when this library formats it, has 512 places. A long name takes several of
  them. Other directories grow, so put the files into one.
- **After a card was pulled out, call `volume.abandon()`** before you mount again. The
  volume still belongs to the card that went. A file that was open has to be opened anew:
  the old `fat::file` gives `invalid_argument`.
- **`not_found` for a new file** means that its directory is missing. `mkdir` makes one
  level at a time.
- When memory runs out, the call itself throws `vtr::out_of_space`, as for every
  coroutine.

### When `sync` fails

A drive's `append` and `keep` see to this by themselves, up to five times. What follows is
for what you write through a volume.

**Call it again, and look at the answer.** Most programs need no more than that. The
volume still has what is not safe yet, and writes all of it once more. When `sync` says
that it worked, that is true, whatever went wrong before.

One error is different: `writes_lost`. Large pieces go straight from your memory to the
card, and the volume does not keep them. When the card then fails to save, nobody has them
but you. Calling `sync` again does not help: the volume writes nothing more until it is
mounted again. So keep what you wrote since the last good `sync` until the next one. After
`writes_lost` call `volume.abandon()`, mount, repair, and write it again. Not after `io`:
`abandon` writes nothing, and would throw away what the next `sync` can still save.

Linux does not write again after a failed `fsync`, and the next one may say that all is
well. That is why the database PostgreSQL stops itself at the first failure and starts
again from its log.

**After such a failure, do not believe what you read** until the card was taken out or
lost its power, file contents included. A card may go on showing what it has lost. So
write again from memory, without looking first what is missing. A drive does that within
one call. But when the call has thrown and the program starts again, `load` may give what
the card only shows. The library cannot see that, and we know no cure in a program: tell
your user, and let the card lose its power before anything is saved again.

If two volumes are on one card, only the one that asked hears of the failure. Tell the
other: `other.other_flush_failed()`.

## Testing your program

All programs here but the reader ran without a card. `vtr::block::memory_device` is one
made of memory, and it can do what a card on your desk does not do on demand. This is the
test of the station that keeps its settings:

<!-- example: examples/fat_station.cpp#test -->
```cpp
// What a call has written is there once the call has returned, and until then the old is.
vtr::task<bool> right(drive_type& drive, std::string_view before, std::string_view wanted,
                      int done) {
  std::array<char, 64> memory;
  const std::optional<std::string_view> found = co_await drive.load(settings, memory);
  if (!found || (*found != wanted && (*found != before || done >= 2)))
    co_return false;
  const std::string_view lines = (co_await drive.load(log, memory)).value_or("");
  const std::string_view safe = done == 0  ? ""
                                : done < 3 ? "started\n"
                                           : "started\nsettings changed\n";
  co_return lines.starts_with(safe);
}

vtr::task<void> prepare(drive_type& drive) {
  co_await drive.erase_and_format({.label = "STATION"});
  co_await drive.keep(settings, "20 degrees\n");
}

// `media`: a card, `cache`: what it shows, `waiting`: what it has not saved yet.
void cut_the_power(std::span<std::byte> media, std::span<std::byte> cache,
                   std::span<std::byte> waiting) {
  int cuts = 0, wrong = 0;
  bool finished = false;
  for (unsigned write = 1; !finished; ++write)    // the power goes during this write
    for (unsigned seed = 0; seed < 100; ++seed) { // and this decides what it leaves
      card_type card({}, media, cache, waiting);
      drive_type drive(card, {.ours = settings});
      vtr::exec::run(prepare(drive), card);
      card.cut_power_after_writes(write, {.seed = seed});
      int done = 0;
      finished = vtr::exec::run(try_work(drive, "21 degrees\n", done), card);
      card.power_on();
      cuts += !finished;
      wrong += !vtr::exec::run(right(drive, "20 degrees\n", "21 degrees\n", done), card);
    }
  std::printf("%d power cuts, something lost %d times\n", cuts, wrong);
}
```

`{}` in the place of the options gives a card that keeps writes in a cache until it is
told to flush, as real ones do. That needs the second and the third piece of memory; the
third may have any size, and a larger one lets more writes be lost together.
`cut_power_after_writes(1, ...)` cuts during the next write, counted from the call, and
`power_on` also calls off a cut that has not come yet.
`{.volatile_cache = false}`, as in the first program, writes at once.
`card.fail_writes(500, 100)` makes a hundred blocks bad from block 500 on, `fail_reads`
does the same for reading, and `{.read_only = true}` is a device that says it cannot be
written. An SD card with its switch on "lock" does not say so by itself: the driver in
[`sd`](../sd/README.md) does not report the switch, so your board has to read it.
Memory from an earlier run, or a file you read in, is a card with something on it.

Write your code against a `drive_type` of your own, as here, and the test differs from the
device in one line. `vtr::exec::run` runs a call to its end; what the call throws has to
be caught before, as `try_work` does in [`fat_station.cpp`](examples/fat_station.cpp).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It reads and writes cards that other systems made, and they read its own. It is ready for
a device that logs or keeps settings, and a drive says those things in a line. What it
lacks is a volume that is as easy to use, and frames that fit a small controller.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));` breaks
  1: three lines, a cast and a lease to write a text into a volume's file, where a drive
  takes one. Wanted: `co_await volume.write(file, file.size, line);`.
- `std::vector<std::byte> sectors(8 * 512); // the volume keeps the sectors it works on here`
  breaks 1: the reader has to work out the size, and gets `invalid_argument` when it is
  wrong. Wanted: `fat::volume volume(card);`.
- `using card_type = vtr::block::legacy::memory_device<>;` breaks 1: the devices in their
  usual form do not work, only those of a namespace called `legacy`. Wanted:
  `vtr::block::memory_device`.
- `(co_await volume.remove(path_of(all.oldest))).value();` breaks 2: what a volume's call
  throws does not say what the matter is, only its number. Wanted: a thrown `vtr::failure`
  that says `no space` by itself, as a drive's.
- `if (!entry && entry.error() == fat::error::not_found)` breaks 2: the end of a list and
  a card that broke look alike until you ask. Wanted: `next` gives an
  empty `std::optional` at the end, and throws when it cannot read.
- `constexpr const char* mark = "/cellar-log.id";` breaks 1: a drive that knows its card
  by a name needs a file that the reader has to invent. Wanted: a drive that makes one
  itself.
- "timestamps from a clock" breaks 4: files get the date that you set last, so a station
  that runs for days has to set it again. Wanted: `fat::volume volume(card, clock);`.
- "case folding beyond ASCII" breaks 4: `Été.txt` and `éTÉ.txt` can stand side by side.
  Wanted: names compared as other systems do.
- "An operation's frames take up to 18 KB" breaks 4: a controller with 32 KB of memory can
  hardly open a file. Wanted: 4 KB at most.
- "coroutine frames come from the default pool" breaks 3: you cannot give them a place of
  your own. Wanted: `co_await volume.open(std::allocator_arg, frames, path)`.
- "Its free count is not trusted" breaks 4: `free_hint()` tells how many clusters are
  left, but only on FAT32 and not after a power cut. Otherwise it takes a check of the
  whole card. Wanted: `co_await volume.free_bytes()`.
