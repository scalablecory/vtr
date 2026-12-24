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

A PC opens `card.img` as it would the card: mount it, or look into it with
`mdir -i card.img ::/2026` from the mtools.

- `add` appends, because it writes at `file.size`, which `write` moves on. It hands its
  text over as a `vtr::lease`: `borrow` names the memory, and `commit` says how many bytes
  of it are filled. `write` gives the lease back beside its result, hence the `.first`.
- **Nothing is safe on the card before `sync` or `unmount`.** Until then lines may be in
  `sectors` only.
- `sectors` is for eight blocks, so its size is eight times the card's block size. It and
  the card have to outlive the volume.
- Each call gives a value or a `fat::error`, and `.value()` throws the error, so one
  `catch` is enough for all of them.
- One thing at a time: a volume has no lock. If several coroutines use it, let them take
  turns with a `vtr::sync::mutex`. And have one `fat::file` for a file that you write to,
  not two: each keeps its own idea of the size, and two of them can damage the card.

Link `vtr::fat` and `vtr::block`, and on Linux `vtr_allocators_hosted_pages` for the
memory of the coroutines.

## Keep a log for years

The program above erases its card at each start. A real station goes on with it, also
after a power cut, and takes a new card without a word. This one gives each start a file
of its own. First it gets the card ready:

<!-- example: examples/fat_log.cpp#begin -->
```cpp
// Whether nothing was ever written to the card. One with a partition table, another file system
// or a damaged one is not blank.
vtr::task<bool> is_blank(card_type& card) {
  std::vector<std::byte> first(card.geometry().block_size);
  const auto read = co_await card.read_blocks(0, 1, vtr::lease::borrow(first));
  if (!read.status)
    co_return false;
  const bool all_the_same = std::ranges::all_of(first, [&](std::byte b) { return b == first[0]; });
  co_return all_the_same && (first[0] == std::byte{0} || first[0] == std::byte{0xff});
}

// Makes a card ready for the log, whatever happened to it before.
vtr::task<void> begin(volume_type& volume, card_type& card, std::span<std::byte> sectors) {
  auto mounted = co_await volume.mount(card, sectors);
  if (!mounted && mounted.error() == fat::error::not_fat && co_await is_blank(card)) {
    (co_await fat::format(card, sectors, {.label = "WEATHER"})).value();
    mounted = co_await volume.mount(card, sectors);
  }
  mounted.value();
  if (volume.needs_repair()) { // the power went while the card was in use
    std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(volume.geometry()));
    (co_await fat::repair(volume, bitmap)).value();
  }
  const auto made = co_await volume.mkdir("/log");
  if (!made && made.error() != fat::error::exists)
    made.value(); // throws
}
```

**Do not format whenever `mount` says `not_fat`.** It says so of a blank card, but of a
damaged one and of one with a partition table as well, and `format` erases them all. That
is what `is_blank` is for. For the rest, ask somebody. When the power goes during the very
first format, the card may be neither blank nor FAT: format it once more by hand.

`fat::repair` is in `<vtr/fat/check.hpp>`. A volume whose `mount` failed can be mounted
again.

Then it looks what is there. A list ends with `not_found`, and any other error means that
the card could not be read. The loop in the first program stops at both alike.

<!-- example: examples/fat_log.cpp#entries -->
```cpp
vtr::task<std::vector<fat::entry_info>> entries(volume_type& volume, const char* path) {
  const fat::file directory = (co_await volume.open(path, {.write = false})).value();
  std::vector<fat::entry_info> all;
  fat::dir_cursor place = volume.list(directory);
  for (;;) {
    auto entry = co_await volume.next(place);
    if (!entry && entry.error() == fat::error::not_found)
      co_return all; // that was the last one
    all.push_back(std::move(entry).value());
  }
}
```

An entry also tells `is_dir()`, `write_date` and `write_time`. And now the lines:

<!-- example: examples/fat_log.cpp#record -->
```cpp
// The files are called 1.csv, 2.csv and so on.
vtr::task<std::string> next_name(volume_type& volume) {
  std::uint32_t last = 0;
  for (const fat::entry_info& entry : co_await entries(volume, "/log")) {
    const std::string name(entry.name_view());
    std::uint32_t number = 0; // stays 0 when the name begins with something else
    std::from_chars(name.data(), name.data() + name.size(), number);
    last = std::max(last, number);
  }
  co_return "/log/" + std::to_string(last + 1) + ".csv";
}

void set_day(volume_type& volume, std::chrono::year_month_day day) {
  const int years = static_cast<int>(day.year()) - 1980;
  volume.set_time(static_cast<std::uint16_t>(static_cast<unsigned>(years) << 9 |
                                             static_cast<unsigned>(day.month()) << 5 |
                                             static_cast<unsigned>(day.day())),
                  0);
}

vtr::task<void> record(volume_type& volume, int lines, int& safe) {
  const std::string name = co_await next_name(volume);
  auto file = (co_await volume.open(name, {.create = true, .exclusive = true})).value();
  std::string text; // what the card does not have yet
  for (int line = 1; line <= lines; ++line) {
    text += std::to_string(line) + ",21.5\n";
    if (line % 10 != 0 && line != lines)
      continue;
    vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(text)));
    bytes.commit(static_cast<std::uint32_t>(text.size()));
    (co_await volume.write(file, file.size, std::move(bytes))).first.value();
    (co_await volume.sync()).value();
    safe = line;
    text.clear();
  }
}
```

Without `set_time`, all files are dated 1980. [`fat_log.cpp`](examples/fat_log.cpp) cuts
the power at each write of the station's second start, in twenty ways, starts it again
each time and counts the lines. At the end it lists three starts that went well:

<!-- output: examples/fat_log.out -->
```text
 351 bytes, 2026-12-24  1.csv
 351 bytes, 2026-12-24  2.csv
 351 bytes, 2026-12-24  3.csv
280 power cuts: synced lines were missing after 0
```

### What it costs

[`fat_cost.cpp`](examples/fat_cost.cpp) measures the coroutine frames that each operation
needs at once, and the requests to the card until it returns, each time on a volume that
was just mounted. Where no writes are shown, they come with the next `sync`. With GCC 14
in this repository's debug build:

<!-- output: examples/fat_cost.gcc.out -->
```text
                         bytes of     requests
                         frames   reads writes
nothing                     240       0      0
format a card of 8 MiB     3040       0     11
mount                      2176       1      1
unmount                    1824       0      1
make a directory          17968       2      0
open a new file in it     17808       2      0
the first line, sync       2736       2      4
one more, sync             2656       2      2
write 64 KiB, sync         2736       2      4
read 64 KiB                1808       3      0
the next name in a list    5808       1      0
remove the file           11824       3      1
repair                     6304      38      0
the volume: 416 bytes, and 4096 for its sectors
```

- **Where is it allocating?** Only for coroutine frames, from the default pool, which
  keeps them for the next call. You cannot name another place for them. The first line of
  the table is what the measurement itself takes.
- **How large are the frames?** Large, when a name is looked up: 12 to 18 KB here. An
  optimizing Clang 20 makes one frame of a call and all that it calls, and
  [needs](examples/fat_cost.clang.out) up to 36 KB, for a repair 38. Reading, writing and
  syncing take much less. On a small controller, open your files at the start.
- **What does a line cost the card?** Two writes, when it is synced: the end of the file
  and its entry in the directory. A card wears with each, so sync many small lines
  together, as `record` does, and accept that the last ones can be lost.
- **What does a repair need?** Two bits for each cluster of the card. Choose the clusters
  when you format a large one: `{.sectors_per_cluster = 64}` for a card of 32 GB, or it
  gets the smallest ones, two tables of 250 MB, and needs 15 MB for a repair.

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
letters alike, for the letters A to Z.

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
Makers seldom say whether theirs can. On such a card the file being changed can be lost
altogether, also the lines that a `sync` had already made safe. Where files are deleted
too, the repair can fail with `corrupt`. Then no more can be written: copy the files off
and format the card. Both are rare. In
[our trials](../../../research/fat-torn-sector/torn_sector.cpp), with the cut at the worst
moment, the first happened 1 to 19 times in 20,000, the second 9 to 86 times in 5000,
depending on how the card tears.

So do not keep the only copy of something in a file that you write to. For a log, begin a
new file now and then, as the station does. For settings, let two files take turns:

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

// What is in one of the two files, or nothing when it is missing, unreadable or half written.
vtr::task<settings> look(volume_type& volume, const char* place) {
  auto file = co_await volume.open(place, {.write = false});
  if (!file || file->size < sizeof(header) || file->size > longest)
    co_return settings{};
  std::vector<std::byte> bytes(file->size);
  const auto count = (co_await volume.read(*file, 0, vtr::lease::borrow(bytes))).first;
  header head;
  std::memcpy(&head, bytes.data(), sizeof head);
  if (!count || *count != bytes.size() || head.checksum != checksum(bytes))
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

The simulated card cuts the power, and it does leave sectors half old and half new.
[`fat_power.cpp`](examples/fat_power.cpp) saves new settings again and again, and cuts
during each write in turn, in fifty different ways:

<!-- output: examples/fat_power.out -->
```text
300 power cuts: the old settings 224 times, the new ones 76, neither 0
```

`crc32` is from `vtr::partition`. The numbers in the header are stored as your processor
keeps them, so read the file on the same kind of machine.

## When it goes wrong

A program that people use should say what the matter is. The library has no texts, so you
write them:

<!-- example: examples/fat_trouble.cpp#words -->
```cpp
const char* in_words(fat::error code) {
  switch (code) {
  case fat::error::io:
    return "the card does not answer: it is out, or worn out";
  case fat::error::no_space:
    return "the card is full, or its first directory is";
  case fat::error::read_only:
    return "the card is write-protected, or was opened for reading only";
  case fat::error::not_fat:
    return "the card has no FAT file system, or a broken one";
  case fat::error::needs_repair:
    return "the card was pulled out too early, and needs a repair";
  case fat::error::corrupt:
    return "what is on the card makes no sense";
  case fat::error::not_found:
    return "there is no such file, or no such directory";
  case fat::error::invalid_name:
    return "a file cannot have that name";
  default:
    return "that cannot be done";
  }
}
```

[`fat_trouble.cpp`](examples/fat_trouble.cpp) saves notes on cards that all have something
the matter, and prints `in_words`:

<!-- output: examples/fat_trouble.out -->
```text
a new card:                saved
a note:                    saved
a name with a ?:           a file cannot have that name
in a missing directory:    there is no such file, or no such directory
mounted to read:           the card is write-protected, or was opened for reading only
never formatted:           the card has no FAT file system, or a broken one
a full card:               the card is full, or its first directory is
after removing a file:     saved
170 small files, then
  one more:                the card is full, or its first directory is
  in a directory:          saved
pulled out:                the card does not answer: it is out, or worn out
put in again:              the card was pulled out too early, and needs a repair
bad sectors:               the card does not answer: it is out, or worn out
a small file, elsewhere:   saved
```

- **`io` and `corrupt` are about the card.** `io` means that it did not do what it was
  told: try it in another slot, then throw it away. `corrupt` means that it answered, with
  nonsense.
- **`no_space` is about you.** A write that does not fit changes nothing. But the file was
  opened, so an empty one stays behind, and if `.truncate` emptied an old one, that is
  gone.
- **A card can be full of names.** The first directory of a small card, up to half a
  gigabyte when this library formats it, has 512 places. A long name takes several of
  them. Other directories grow, so put the files into one.
- **After a card was pulled out, start with a new `volume`.** The old one still belongs to
  the card that went, and will not mount another.
- **`not_found` for a new file** means that its directory is missing. `mkdir` makes one
  level at a time.
- When memory runs out, the call itself throws `vtr::out_of_space`, as for every
  coroutine.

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

int main() {
  test_card before(std::vector<std::byte>(1 << 20));
  if (!run(before.card, new_card(before.card)) ||
      !run(before.card, save_on(before.card, "volume=3")))
    return 1;

  int cuts = 0, old_ones = 0, new_ones = 0, neither = 0;
  for (unsigned write = 1; write <= 1000; ++write) // the power goes during this write
    for (unsigned seed = 0; seed < 50; ++seed) {   // and this decides what it leaves
      test_card test(before.memory);
      test.card.cut_power_after_writes(write, {.seed = seed * 1000 + write});
      run(test.card, save_on(test.card, "volume=11"));
      if (test.card.powered()) { // there are fewer writes than that
        std::printf("%d power cuts: the old settings %d times, the new ones %d, neither %d\n", cuts,
                    old_ones, new_ones, neither);
        return 0;
      }
      test.card.power_on();
      std::string text;
      run(test.card, load_from(test.card, text));
      ++cuts;
      ++(text == "volume=3" ? old_ones : text == "volume=11" ? new_ones : neither);
    }
}
```

`{}` in the place of the options gives a card that keeps writes in a cache until it is
told to flush, as real ones do. That needs the second and the third piece of memory; the
third may have any size, and a larger one lets more writes be lost together.
`cut_power_after_writes(1, ...)` cuts during the next write, counted from the call, and
`power_on` also calls off a cut that has not come yet.
`{.volatile_cache = false}`, as in the first program, writes at once.
`card.fail_writes(500, 100)` makes a hundred blocks bad from block 500 on, `fail_reads`
does the same for reading, and `{.read_only = true}` is a card with its switch on "lock".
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
- `const char* in_words(fat::error code) {` breaks 2: the errors have no texts, so each
  program begins with a switch like this, or prints numbers. Wanted: a thrown
  `vtr::failure` that says `no space` by itself.
- `if (!mounted && mounted.error() == fat::error::not_fat && co_await is_blank(card)) {`
  breaks 2: a blank card and a damaged one get the same answer. Wanted: an error of its
  own for a blank card.
- `if (!entry && entry.error() == fat::error::not_found)` breaks 2: the end of a list and
  a card that broke look alike until you ask. Wanted: `next` gives an
  empty `std::optional` at the end, and throws when it cannot read.
- `volume_type again; // the old one still belongs to the card that went` breaks 2: a
  volume cannot let go of a card that was pulled out. Wanted: `volume.abandon();`.
- `if (volume.needs_repair()) {` breaks 1: every program that writes needs this, and one
  that forgets it works until the first power cut. Wanted:
  `co_await volume.mount(card, {.repair = true})`.
- `constexpr std::array places{"/settings.a", "/settings.b"};` breaks 4: replacing a file
  safely is left to you, and there is no `rename` to do it with. Wanted:
  `co_await volume.replace("/settings", bytes);`.
- "timestamps from a clock" breaks 4: files are dated 1980 unless you put today's date
  together from shifted bits. Wanted: `fat::volume volume(card, clock);`.
- "An operation's frames take up to 18 KB" breaks 4: a controller with 32 KB of memory can
  hardly open a file. Wanted: 4 KB at most.
- "coroutine frames come from the default pool" breaks 3: you cannot give them a place of
  your own. Wanted: `co_await volume.open(std::allocator_arg, frames, path)`.
- "Its free count is not trusted" breaks 4: `free_hint()` tells how many clusters are
  left, but only on FAT32 and not after a power cut. Otherwise it takes a check of the
  whole card. Wanted: `co_await volume.free_bytes()`.
- "Without a cluster size, `format` takes the smallest" breaks 3: a large card gets huge
  tables unless you know better. Wanted: `format` chooses as other systems do.
