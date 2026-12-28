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
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <system_error>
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

  // The file gets its name when it is whole, so a full disk leaves no half card.
  std::ofstream image("card.img.part", std::ios::binary);
  image.write(reinterpret_cast<const char*>(memory.data()), std::ssize(memory));
  image.close();
  std::error_code no;
  if (image)
    std::filesystem::rename("card.img.part", "card.img", no);
  if (!image || no) {
    std::remove("card.img.part");
    std::fputs("card.img cannot be written: is the disk full?\n", stderr);
    return 1;
  }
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

A drive also lists a directory, reads a file of any length in parts, and removes one:

<!-- example: examples/fat_station.cpp#look -->
```cpp
// Lists the files with their sizes, shows the log piece by piece, whatever its length, and
// removes it when it is long.
vtr::task<void> make_room(drive_type& drive) {
  const vtr::drive::listing files = co_await drive.list("/");
  for (const vtr::drive::entry& file : files)
    std::printf("%8u %.*s\n", static_cast<unsigned>(file.size), static_cast<int>(file.name.size()),
                file.name.data());

  std::array<char, 4096> memory;
  std::uint64_t at = 0;
  while (const auto piece = co_await drive.read(log, at, memory)) { // nothing: no such file
    if (piece->empty())
      break; // its end
    std::fwrite(piece->data(), 1, piece->size(), stdout);
    at += piece->size();
  }
  if (at > 1'000'000)
    co_await drive.remove(log);
}
```

[`fat_station.cpp`](examples/fat_station.cpp) cuts the power at each write of the station,
starts again and looks what is there. Then it lists the files of the last run, and cuts
the power once more ([below](#when-the-power-goes)):

<!-- output: examples/fat_station.out -->
```text
2600 power cuts, something lost 0 times
      11 cellar-station.txt
      25 cellar-log.txt
started
settings changed
the power went while something was written, and the card is repaired
```

While it is open, a drive holds 8 KB of memory for a card with blocks of 512 bytes. An
`append` to an open drive is two writes and two flushes, and a `keep` is fifteen flushes.
A card takes a moment for each, and wears a little: keep settings when they change, not
every second.

Several coroutines can use one drive: a call waits until those before it have ended. The
guide of [`drive`](../drive/USAGE.md) shows more, such as dates from a clock and the free
space. For all else `drive.volume()` is the volume of an open drive, with the calls of the
first program.

## Keep a log for years

A station that runs for years starts again and again, also after a power cut, and works
with a card as it comes from the shop. Each start gets a file of its own:

<!-- example: examples/fat_log.cpp#begin -->
```cpp
using drive_type = fat::drive<card_type>;

// An empty file that only this station gives a card. By it the drive knows the card again.
constexpr const char* mark = "/cellar-log.id";

vtr::task<void> begin(drive_type& drive) {
  drive.set_time({.year = 2026, .month = 12, .day = 24}); // from your clock
  co_await drive.open();                                  // until close()
  co_await drive.append(mark, "");
  co_await drive.make_directory("/log"); // does nothing when it is there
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

Then the station looks what is there. `list` throws when the card cannot be read, so
an empty list means that nothing is there.

<!-- example: examples/fat_log.cpp#numbers -->
```cpp
// The files are called 1.csv, 2.csv and so on. 0: this is not one of them.
std::uint32_t number_of(const vtr::drive::entry& file) {
  const std::string_view name = file.name;
  std::uint32_t number = 0;
  std::from_chars(name.data(), name.data() + name.size(), number);
  const bool ours = !file.is_directory && number < 1'000'000'000 && // room to count on
                    name == std::to_string(number) + ".csv";
  return ours ? number : 0;
}

std::string path_of(std::uint32_t number) { return "/log/" + std::to_string(number) + ".csv"; }

struct log_files {
  std::uint32_t oldest = 0, newest = 0; // 0: there are none
};

vtr::task<log_files> look_around(drive_type& drive) {
  log_files all;
  const vtr::drive::listing files = co_await drive.list("/log");
  for (const vtr::drive::entry& file : files) {
    const std::uint32_t number = number_of(file);
    if (number == 0)
      continue;
    all.oldest = all.oldest == 0 ? number : std::min(all.oldest, number);
    all.newest = std::max(all.newest, number);
  }
  co_return all;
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
vtr::task<void> make_room(drive_type& drive, std::uint32_t current) {
  const log_files all = co_await look_around(drive);
  if (all.oldest == 0 || all.oldest == current)
    throw std::runtime_error("the card is full, and not of this log");
  co_await drive.remove(path_of(all.oldest));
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
    co_await make_room(drive, number);
  }
}
```

And now the whole of a start:

<!-- example: examples/fat_log.cpp#station -->
```cpp
vtr::task<void> station(drive_type& drive, int& safe) {
  co_await begin(drive);
  const std::uint32_t number = (co_await look_around(drive)).newest + 1;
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
360 power cuts: lines were missing after 0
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
nothing                     400       0      0       0
format a card of 8 MiB     4400      56     13       4
mount                      2960       1      1       1
unmount                    2704       0      1       1
make a directory           4976       2      7       4
open a new file in it      5264       2      0       0
the first line, sync       3696       2      5       5
one more, sync             3376       2      2       2
write 64 KiB, sync         3696       2      4       4
read 64 KiB                2416       3      0       0
the next name in a list    2640       1      0       0
remove the file            4336       3      1       1
repair                     7536      42      0       0
the volume: 552 bytes, and 4096 for its sectors
```

- **Where is it allocating?** Only for coroutine frames, from the default pool, which
  keeps them for the next call. You cannot name another place for them. The first line of
  the table is what the measurement itself takes.
- **How large are the frames?** Up to 4.9 KB, and with an optimizing Clang 20
  [up to 3.7 KB](examples/fat_cost.clang.out). A repair takes 7 and 10 KB.
- **What does a line cost the card?** Two writes and two flushes, when it is synced: the
  end of the file and its entry in the directory. When the file grows into a new cluster,
  one more write for each of the card's two tables, and a flush after each. The first line
  of a new file costs a write and a flush on top of that, so that a power cut cannot give
  the file another one's place. A card wears with each write, so sync many small lines
  together, as the station does, and accept that the last ones can be lost.
- **What does a repair need?** Two bits of memory for each cluster of the card, and time:
  it reads the whole table and every directory. The 42 reads above are for an empty card
  of 8 MiB. An empty card of 32 GB takes about 49,600 and 488 KB of memory, and that is
  before the first photograph.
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
    throw std::runtime_error(path + ": " + describe(found.error()));
  if (found->is_dir())
    co_await show_directory(volume, *found);
  else
    co_await show_file(volume, *found);
  co_return true;
}

// Returns the program's status.
vtr::task<int> show_card(disk_type& disk, std::string path) {
  try {
    const auto table = co_await partition::read_table(disk);
    if (table.k == partition::kind::none && // no table: the disk is one file system
        co_await show({disk, 0, disk.geometry().block_count}, path))
      co_return 0;
    for (const partition::partition_info& part : table.partitions())
      if (co_await show(part.on(disk), path))
        co_return 0;
    std::fputs("no FAT file system on it\n", stderr);
  } catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
  }
  co_return 1;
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
/2027: there is no file or directory of that name
$ fat_card holiday.jpg
no FAT file system on it
$ fat_card nowhere.img
nowhere.img: I/O failure
```

What went wrong goes to stderr, and the program ends with 1, so a script that takes a file
out with `fat_card card.img /note.txt > note.txt` knows whether it has all of it. Names
are found in capitals or small letters alike, for the letters A to Z. When your program's
names have other letters, make the volume a `fat::volume<disk_type, 8, fat::all_letters>`,
so that `Été.txt` and `éTÉ.txt` are one file, as on a PC. The table for it takes 0.7 KB of
the program.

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
- **A card can lose the sector that was being written.** The table that says where files
  are is there twice, so a repair can bring it back. Until then a file that only the
  second table knows fails with `reads_copy` rather than give you bytes that may be
  another file's. When the repair says `reads_copy` too, copy off what can be read, and
  format the card.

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
each sector may do. The table of what is where stands on the card twice, and the repair
takes the sector from the other one. But a sector of the directory is there once: then the
files in it are gone, and no file system of this kind can help. Keep what the device needs
to start in another place: [`kept`](../kept/USAGE.md) keeps one value on a disk like that.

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
    the disk failed to read or write: see that it is still connected, and try again; if it goes on, a part of it is lost: the call that ends in from_copies() reads the rest
put in again:
    the volume was not unmounted properly the last time: it needs a repair before anything can be written
bad sectors:
    the disk failed to read or write: see that it is still connected, and try again; if it goes on, a part of it is lost: the call that ends in from_copies() reads the rest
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

All programs here but the reader ran without a card. `vtr::block::simulated_disk` is one
made of memory, and it can do what a card on your desk does not do on demand. This is the
test of the station that keeps its settings:

<!-- example: examples/fat_station.cpp#test -->
```cpp
// What a call has written is there once the call has returned, and until then the old is.
vtr::task<bool> right(card_type& card, int done) {
  drive_type drive(card, {.ours = settings});
  std::array<char, 64> memory;
  const std::optional<std::string_view> found = co_await drive.load(settings, memory);
  if (!found || (*found != "21 degrees\n" && (*found != "20 degrees\n" || done >= 2)))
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

vtr::task<void> one_start(card_type& card, int& done) {
  drive_type drive(card, {.ours = settings});
  done = 0;
  co_await work(drive, "21 degrees\n", done);
}

void cut_the_power(const card_type& prepared) {
  int done = 0;
  const auto tried = vtr::block::at_every_cut(
      prepared.visible(), [&](auto& card) { return one_start(card, done); },
      [&](auto& card) { return right(card, done); });
  std::printf("%d power cuts, something lost %d times\n", static_cast<int>(tried.cuts),
              static_cast<int>(tried.wrong));
}
```

[`at_every_cut`](../block/USAGE.md) starts the station on the prepared card, cuts the
power at each of its writes, a hundred times with other damage, and calls `right` when the
power is back. The card keeps writes in a cache until it is told to flush, as real ones
do, and loses them in a cut. For one cut of your own,
`card.cut_power_after_writes(1, ...)` cuts during the next write, counted from the call,
and `power_on` also calls off a cut that has not come yet.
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
- `(co_await volume.mkdir("/2026")).value();` breaks 2: what a volume's call
  throws does not say what the matter is, only its number. Wanted: a thrown `vtr::failure`
  that says `no space` by itself, as a drive's.
- `while (const auto entry = co_await volume.next(place))` breaks 2: the end of a list and
  a card that broke look alike until you ask. Wanted: `next` gives an
  empty `std::optional` at the end, and throws when it cannot read.
- `constexpr const char* mark = "/cellar-log.id";` breaks 1: a drive that knows its card
  by a name needs a file that the reader has to invent. A name of the library's own would
  not do: each program with this library would take the others' cards for its own.
- "timestamps from a clock" breaks 4: files get the date that you set last, so a station
  that runs for days has to set it again. Wanted: `fat::volume volume(card, clock);`.
- "coroutine frames come from the default pool" breaks 3: you cannot give them a place of
  your own. Wanted: `co_await volume.open(std::allocator_arg, frames, path)`.
