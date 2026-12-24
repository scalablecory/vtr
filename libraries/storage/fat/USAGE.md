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

## Keep a log for years

The program above erases its card at each start. A real station goes on with it, also
after a power cut, and works with a card as it comes from the shop. Those have a partition
table first, and the file system in a partition; `block::slice` is that part of the card.
Each start gets a file of its own. First the station gets the card ready:

<!-- example: examples/fat_log.cpp#begin -->
```cpp
using part_type = vtr::block::slice<card_type>;
using volume_type = fat::volume<part_type>;

struct storage {
  card_type& card;
  std::span<std::byte> sectors;  // some blocks of memory, aligned as the card wants it
  std::optional<part_type> part; // where the file system is
  volume_type volume;
};

// Mounts the FAT file system in this part of the card, if there is one.
vtr::task<bool> try_part(storage& on, std::uint64_t first, std::uint64_t count) {
  on.part.emplace(on.card, first, count);
  const auto mounted = co_await on.volume.mount(*on.part, on.sectors);
  if (!mounted && mounted.error() == fat::error::not_fat)
    co_return false;
  mounted.value(); // throws when the card does not answer
  co_return true;
}

// Mounts the first FAT file system of the card, which may be one as a whole or have partitions.
vtr::task<bool> find_volume(storage& on) {
  const vtr::io::block_geometry shape = on.card.geometry();
  vtr::lease block = vtr::lease::borrow(on.sectors.first(shape.block_size));
  const auto table = co_await partition::read_table(on.card, block);
  if (!table && table.error() == partition::error::io)
    throw std::runtime_error("the card cannot be read");
  if (!table)
    co_return false;
  if (table->k == partition::kind::none)
    co_return co_await try_part(on, 0, shape.block_count);
  for (const partition::partition_info& part : table->partitions()) {
    const bool found = co_await try_part(on, part.first, part.count);
    if (found)
      co_return true;
  }
  co_return false;
}

// Makes a card ready for the log. False: it has no FAT file system, and nothing was written.
vtr::task<bool> begin(storage& on) {
  const bool found = co_await find_volume(on);
  if (!found)
    co_return false;
  if (on.volume.needs_repair()) { // the power went while the card was in use
    std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(on.volume.geometry()));
    (co_await fat::repair(on.volume, bitmap)).value();
  }
  const auto made = co_await on.volume.mkdir("/log");
  if (!made && made.error() != fat::error::exists)
    made.value(); // throws
  co_return true;
}
```

**`begin` never formats.** When it says false, the card is new, or damaged, or full of
somebody's photographs in another file system, and no program can tell those apart for
certain. So the station says what it found and goes no further. Erasing is a function of
its own, behind a button that somebody has to press:

<!-- example: examples/fat_log.cpp#erase -->
```cpp
// ERASES THE CARD. Call it when a person has said so, and never because begin() said false.
vtr::task<void> erase(card_type& card, std::span<std::byte> sectors) {
  (co_await fat::format(card, sectors, {.label = "WEATHER"})).value();
}
```

It takes the whole card, partitions included. When the power goes while it runs, there is
usually no file system left: press the button again.

`fat::repair` is in `<vtr/fat/check.hpp>`. It settles whatever a power cut left. Only a
card that something else has damaged, so that two files stand in the same place, makes it
fail with `corrupt`. `{.on_shared = fat::shared_clusters::copy}` as a third argument then
keeps both, each with bytes of its own. A volume whose `mount` failed can be mounted
again.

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

vtr::task<fat::file> new_file(volume_type& volume, std::uint32_t& number) {
  number = (co_await look_around(volume)).newest + 1;
  for (;;) {
    const auto file = co_await volume.open(path_of(number), {.create = true, .exclusive = true});
    if (!file && file.error() == fat::error::no_space)
      co_await make_room(volume, number);
    else if (!file && file.error() == fat::error::exists)
      ++number; // somebody else's
    else
      co_return file.value();
  }
}

vtr::task<void> add(volume_type& volume, fat::file& file, std::uint32_t number, std::string text) {
  for (;;) {
    vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(text)));
    bytes.commit(static_cast<std::uint32_t>(text.size()));
    const auto written = (co_await volume.write(file, file.size, std::move(bytes))).first;
    if (written || written.error() != fat::error::no_space) {
      written.value();
      co_return;
    }
    co_await make_room(volume, number); // a write that finds no room changes nothing
  }
}
```

And now the lines, and the whole of a start:

<!-- example: examples/fat_log.cpp#record -->
```cpp
vtr::task<void> record(volume_type& volume, int lines, int& safe) {
  std::uint32_t number = 0;
  fat::file file = co_await new_file(volume, number);
  std::string text; // what the card does not have yet
  for (int line = 1; line <= lines; ++line) {
    text += line_of(line);
    if (line % 10 != 0 && line != lines)
      continue;
    co_await add(volume, file, number, std::exchange(text, {}));
    (co_await volume.sync()).value();
    safe = line;
  }
}
```

<!-- example: examples/fat_log.cpp#station -->
```cpp
vtr::task<void> station(card_type& card, int& safe) {
  alignas(4096) static std::array<std::byte, 8 * 512> sectors;
  storage on{.card = card, .sectors = sectors, .part = {}, .volume = {}};
  on.volume.set_time({.year = 2026, .month = 12, .day = 24}); // from your clock
  const bool ready = co_await begin(on);
  if (!ready) {
    std::puts("This card has no FAT file system. It may hold something else.");
    std::puts("To erase it and use it for the log, press the button for ten seconds.");
    co_return;
  }
  co_await record(on.volume, lines_a_start, safe);
  (co_await on.volume.unmount()).value();
}
```

- Without `set_time`, all files are dated 1980. It returns false for a year that FAT
  cannot write, as from a clock that nobody has set.
- When `station` throws, `unmount` is skipped. The lines since the last `sync` are lost
  then, and the next start repairs the card.

[`fat_log.cpp`](examples/fat_log.cpp) shows the station a card without a file system,
presses the button and starts it. Then it cuts the power at each write of the second
start, in twenty ways, and reads what both starts had made safe. Last it starts the
station two hundred times on a card that is too small for that:

<!-- output: examples/fat_log.out -->
```text
This card has no FAT file system. It may hold something else.
To erase it and use it for the log, press the button for ten seconds.
300 power cuts: synced lines were missing after 0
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
remove the file           11824       3      1       1
repair                     6176      38      0       0
the volume: 528 bytes, and 4096 for its sectors
```

- **Where is it allocating?** Only for coroutine frames, from the default pool, which
  keeps them for the next call. You cannot name another place for them. The first line of
  the table is what the measurement itself takes.
- **How large are the frames?** Large, when a name is looked up: 12 to 18 KB here, and with
  an optimizing Clang 20 [up to 15 KB](examples/fat_cost.clang.out). Reading, writing and
  syncing take much less. On a small controller, open your files at the start.
- **What does a line cost the card?** Two writes and two flushes, when it is synced: the
  end of the file and its entry in the directory. When the file grows into a new cluster,
  one more write for each of the card's two tables, and a flush. The first line of a new
  file costs a write and a flush on top of that, so that a power cut cannot give the file
  another one's place. A card wears with each write, so sync many small lines together, as
  `record` does, and accept that the last ones can be lost.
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
  `needs_repair`. Reading works. `begin` in the log above repairs it.

**There is an exception,** for cards that can leave a single sector half old and half new.
Makers seldom say whether theirs can. On such a card the size of the file that was being
changed can come out too small, 0 at worst. In
[our trials](../../../research/fat-torn-sector/torn_sector.cpp), with the cut at the worst
moment, that came 1 to 19 times in 20,000 cuts.

The lines that a `sync` had made safe are still on the card, but the repair cuts them off
with the rest. `repair(volume, bitmap, {.keep_tails = true})` keeps them. The file then
goes on to the end of its last cluster, with whatever was there before, so read it line by
line and stop at the first that makes no sense. It does the same to every file whose last
lines were not synced, because the card looks alike in both cases.

Pass a `repair_report` as the last argument, and `tails` in it says how many files lost
such an end. With `.notes` in the options, a list tells their names.

So do not keep the only copy of something in a file that you write to. For a log, begin a
new file now and then: the station does so at each start, and one that runs for months
should do it every day. For settings, let two files take turns:

<!-- example: examples/fat_power.cpp#settings -->
```cpp
// Two files take turns, so that the one with the settings in force is never written to. Each
// begins with a checksum of the rest, and with the number of the save that wrote it.
struct header {
  std::uint32_t checksum = 0, number = 0;
};
struct settings {
  std::uint32_t number = 0; // 0: none were ever saved
  std::string text;
};
constexpr std::array places{"/settings.a", "/settings.b"};
constexpr std::uint32_t longest = 4096; // a damaged file may claim any size

std::uint32_t checksum(std::span<const std::byte> file) {
  return vtr::partition::crc32(file.subspan(sizeof(header::checksum)));
}

// What is in one of the two files, or nothing when it is missing or half written. A card that
// does not answer is neither: this throws, or save() would take the other file's place.
vtr::task<settings> look(volume_type& volume, const char* place) {
  auto file = co_await volume.open(place, {.write = false});
  if (!file && file.error() == fat::error::not_found)
    co_return settings{};
  if (file.value().size < sizeof(header) || file->size > longest)
    co_return settings{};
  std::vector<std::byte> bytes(file->size);
  (co_await volume.read(*file, 0, vtr::lease::borrow(bytes))).first.value();
  header head;
  std::memcpy(&head, bytes.data(), sizeof head);
  if (head.checksum != checksum(bytes))
    co_return settings{};
  const auto text = std::span(bytes).subspan(sizeof head);
  co_return settings{head.number, {reinterpret_cast<const char*>(text.data()), text.size()}};
}

vtr::task<settings> load(volume_type& volume) {
  settings first = co_await look(volume, places[0]);
  settings second = co_await look(volume, places[1]);
  co_return first.number > second.number ? std::move(first) : std::move(second);
}

vtr::task<void> save(volume_type& volume, std::string text) {
  if (text.size() > longest - sizeof(header))
    throw std::length_error("too many settings");
  const settings in_force = co_await load(volume);
  header head{.number = in_force.number + 1};
  std::vector<std::byte> bytes(sizeof head + text.size());
  std::memcpy(bytes.data(), &head, sizeof head);
  std::memcpy(bytes.data() + sizeof head, text.data(), text.size());
  head.checksum = checksum(bytes);
  std::memcpy(bytes.data(), &head, sizeof head);

  const char* place = places[head.number % 2]; // not the file with the settings in force
  auto file = (co_await volume.open(place, {.create = true, .truncate = true})).value();
  vtr::lease whole = vtr::lease::borrow(bytes);
  whole.commit(static_cast<std::uint32_t>(bytes.size()));
  (co_await volume.write(file, 0, std::move(whole))).first.value();
  (co_await volume.sync()).value(); // from here on the new ones are in force
}
```

**A file that cannot be read is not a file that is missing.** `look` takes only
`not_found`, a wrong size and a wrong checksum for "nothing here". When the card does not
answer, it throws and `save` stops. If it went on, it would take the settings in force for
none, and write over them.

The simulated card cuts the power, and it does leave sectors half old and half new.
[`fat_power.cpp`](examples/fat_power.cpp) saves new settings again and again, and cuts
during each write in turn, in fifty different ways. Then it makes each block with
something in it unreadable while it saves:

<!-- output: examples/fat_power.out -->
```text
400 power cuts: the old settings 323 times, the new ones 77, neither 0
6 blocks that could not be read: the old settings 4 times, the new ones 2, neither 0
```

`crc32` is from `vtr::partition`. The numbers in the header are stored as your processor
keeps them, so read the file on the same kind of machine.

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

**Call it again, and look at the answer.** Most programs need no more than that. The
volume still has what is not safe yet, and writes all of it once more. When `sync` says
that it worked, that is true, whatever went wrong before.

One error is different: `writes_lost`. Large pieces go straight from your memory to the
card, and the volume does not keep them. When the card then fails to save, nobody has them
but you. Calling `sync` again does not help: the volume writes nothing more until it is
mounted again. So keep what you wrote since the last good `sync` until the next one:

<!-- example: examples/fat_keep.cpp#safe -->
```cpp
// Makes a note safe that was written. `note` is all that was written since the last good sync.
// False: this card does not save any more.
vtr::task<bool> make_safe(storage& on, const std::string& note) {
  for (int tries = 0; tries < 5; ++tries) {
    const auto saved = co_await on.volume.sync();
    if (saved)
      co_return true;
    if (saved.error() != fat::error::writes_lost)
      continue; // the volume has everything yet, and the next sync writes it again

    on.volume.abandon(); // it does not have the note any more, but we do
    (co_await on.volume.mount(on.card, on.sectors)).value();
    std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(on.volume.geometry()));
    (co_await fat::repair(on.volume, bitmap)).value();
    co_await write(on.volume, note);
    ++on.mounted_again;
  }
  co_return false;
}
```

The order matters. `abandon` ends the mount and writes nothing, so after `io` it would
throw away what the next `sync` can still save.

[`fat_keep.cpp`](examples/fat_keep.cpp) does this on cards that fail once while they save,
and lose other things each time. Then it cuts the power:

<!-- output: examples/fat_keep.out -->
```text
100 notes of  100 bytes: mounted again for   0, missing after a power cut 0
100 notes of 4096 bytes: mounted again for 100, missing after a power cut 0
```

Linux does not write again after a failed `fsync`, and the next one may say that all is
well. That is why the database PostgreSQL stops itself at the first failure and starts
again from its log.

**After such a failure, do not believe what you read** until the card was taken out or lost
its power, file contents included. A card may go on showing what it has lost. So write
again from memory, without looking first what is missing. A program that keeps two copies,
as the settings above do, and starts again meanwhile, can take the lost one for the newer
one and write over the only good one. The library cannot see that, and we know no cure in a
program: tell your user, and let the card lose its power before anything is saved again.

If two volumes are on one card, only the one that asked hears of the failure. Tell the
other: `other.other_flush_failed()`.

## Testing your program

All programs here but the reader ran without a card. `vtr::block::legacy::memory_device`
is one made of memory, and it can do what a card on your desk does not do on demand:

<!-- example: examples/fat_power.cpp#test -->
```cpp
// A card in memory. When its power goes, it forgets or garbles what it has not flushed.
struct test_card {
  explicit test_card(std::vector<std::byte> content) : memory(std::move(content)) {}
  std::vector<std::byte> memory;
  std::vector<std::byte> cache = std::vector<std::byte>(memory.size());
  std::vector<std::byte> log = std::vector<std::byte>(65536); // for the unflushed writes
  card_type card{{}, memory, cache, log};
};

vtr::task<void> note_success(vtr::task<void> work, bool& worked) {
  try {
    co_await std::move(work);
    worked = true;
  } catch (const std::bad_expected_access<fat::error>&) { // as when the power goes
  }
}

bool run(card_type& card, vtr::task<void> work) {
  bool worked = false;
  vtr::start_detached(note_success(std::move(work), worked));
  while (card.poll()) {
  }
  return worked;
}

// What the card holds after some trouble.
struct outcomes {
  int old_ones = 0, new_ones = 0, neither = 0;

  void look_at(card_type& card) {
    std::string text;
    run(card, load_from(card, text));
    ++(text == "volume=11" ? old_ones : text == "volume=20" ? new_ones : neither);
  }
  void print(const char* trouble) const {
    std::printf("%d %s: the old settings %d times, the new ones %d, neither %d\n",
                old_ones + new_ones + neither, trouble, old_ones, new_ones, neither);
  }
};

outcomes cut_the_power(const std::vector<std::byte>& before) {
  outcomes seen;
  for (unsigned write = 1;; ++write)             // the power goes during this write
    for (unsigned seed = 0; seed < 50; ++seed) { // and this decides what it leaves
      test_card test(before);
      test.card.cut_power_after_writes(write, {.seed = seed * 1000 + write});
      run(test.card, save_on(test.card, "volume=20"));
      if (test.card.powered()) // there are fewer writes than that
        return seen;
      test.card.power_on();
      seen.look_at(test.card);
    }
}

outcomes break_a_block(const std::vector<std::byte>& before) {
  outcomes seen;
  for (std::uint64_t block = 0; block < before.size() / 512; ++block) {
    if (before[block * 512] == std::byte{0}) // nothing in it
      continue;
    test_card test(before);
    run(test.card, save_on(test.card, "volume=20", block));
    test.card.fail_reads(0, 0); // it was only a moment
    seen.look_at(test.card);
  }
  return seen;
}

int main() {
  test_card before(std::vector<std::byte>(1 << 20));
  if (!run(before.card, new_card(before.card)) ||
      !run(before.card, save_on(before.card, "volume=3")) ||
      !run(before.card, save_on(before.card, "volume=11")))
    return 1;
  cut_the_power(before.memory).print("power cuts");
  break_a_block(before.memory).print("blocks that could not be read");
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

Write your code against a `volume_type` of your own, as here, and the test differs from
the device in one line.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It reads and writes cards that other systems made, and they read its own. It is ready for
a device that logs or keeps settings, if you follow the advice on power cuts above. What
it lacks is a short way to say the usual things, and frames that fit a small controller.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));` breaks
  1: three lines, a cast and a lease to write a text at the end of a file. Wanted:
  `co_await log.append(line);`.
- `std::vector<std::byte> sectors(8 * 512); // the volume keeps the sectors it works on here`
  breaks 1: the reader has to work out the size, and gets `invalid_argument` when it is
  wrong. Wanted: `fat::volume volume(card);`.
- `using card_type = vtr::block::legacy::memory_device<>;` breaks 1: the devices in their
  usual form do not work, only those of a namespace called `legacy`. Wanted:
  `vtr::block::memory_device`.
- `(co_await fat::format(card, sectors, {.label = "WEATHER"})).value();` breaks 2: what it
  throws does not say what the matter is, only its number. Wanted: a thrown `vtr::failure`
  that says `no space` by itself.
- `vtr::task<bool> find_volume(storage& on) {` breaks 4: finding the file system of an
  ordinary card takes two functions, and three objects that have to outlive each other.
  Wanted: `co_await volume.mount(fat::first_of(card))`.
- `std::puts("This card has no FAT file system. It may hold something else.");` breaks 2:
  a blank card, a damaged one and one of another system get the same answer. Wanted: an
  error that says what stands there.
- `if (!entry && entry.error() == fat::error::not_found)` breaks 2: the end of a list and
  a card that broke look alike until you ask. Wanted: `next` gives an
  empty `std::optional` at the end, and throws when it cannot read.
- `if (saved.error() != fat::error::writes_lost)` breaks 4: when the card fails to save, each
  program needs a loop, a mount and a repair to get its bytes there. Wanted:
  `co_await volume.keep("/note.txt", note);`, which returns when they are safe.
- `if (on.volume.needs_repair()) { // the power went while the card was in use` breaks 1:
  every program that writes needs this, and one that forgets it works until the first
  power cut. Wanted: `co_await volume.mount(card, {.repair = true})`.
- `constexpr std::array places{"/settings.a", "/settings.b"};` breaks 4: replacing a file
  safely is left to you, and there is no `rename` to do it with. Wanted:
  `co_await volume.replace("/settings", bytes);`.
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
