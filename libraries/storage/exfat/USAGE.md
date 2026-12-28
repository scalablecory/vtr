# exfat: large memory cards, and files of any length

A trail camera films foxes for a season and keeps the clips on a memory card of 128 GB. A
card of that size comes with exFAT on it, the file system that takes files of more than
4 GB and that PCs and cameras read. With this library your program reads and writes such a
card itself: directories, names in any script, renaming, and putting a card in order after
a power cut. It needs no operating system, and takes whatever holds blocks of 512 to 4096
bytes: a card, a partition, a piece of memory.

On a PC, let the system mount the card and use plain files: that is less code than
anything here. Cards of up to 32 GB usually come with FAT, which is another file system:
for those there is [`fat`](../fat/README.md), with nearly the same calls and smaller
needs. On a small controller look at FatFs first, a well-known C library that also writes
exFAT. What this one adds is the repair after a power cut, and calls that let other work
go on while the card is busy.

**That repair decides how much memory you need:** for a card of 128 GB about 250 KB for a
map of the card, or 1 MB if it was formatted with clusters of 32 KB. The coroutines of any
operation take up to 22 KB ([What it costs](#what-it-costs)). A program that only reads
does without the map.

## A first program

The camera films three clips. There is no card yet, so a piece of memory stands in for it,
and the program saves that as `camera.img` at the end.

<!-- example: examples/exfat_first.cpp -->
```cpp
// A trail camera puts its clips on a memory card. A clip gets its name when all of it is on the
// card. The card is a piece of memory here, which the program saves as camera.img at the end: a
// PC should open that file as it would the card.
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
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>

namespace exfat = vtr::exfat;

using card_type = vtr::block::legacy::memory_device<>;
using volume_type = exfat::volume<card_type>;

// Adds a piece at the end of a file.
vtr::task<void> add(volume_type& volume, exfat::file& file, std::span<std::byte> piece) {
  vtr::lease bytes = vtr::lease::borrow(piece);
  bytes.commit(static_cast<std::uint32_t>(piece.size()));
  (co_await volume.write(file, file.size, std::move(bytes))).first.value();
}

// Films something, and gives the clip its name when it is whole: "name (2)" if there is a clip of
// that name.
vtr::task<void> film(volume_type& volume, std::string name, int seconds) {
  exfat::file clip =
      (co_await volume.open("/Clips/unfinished", {.create = true, .truncate = true})).value();
  std::vector<std::byte> second(20'000, std::byte{0x5a}); // what the camera sees
  for (int i = 0; i < seconds; ++i)
    co_await add(volume, clip, second);
  auto named = co_await volume.rename("/Clips/unfinished", "/Clips/" + name + ".mov");
  for (int i = 2; !named && named.error() == exfat::error::exists; ++i)
    named = co_await volume.rename("/Clips/unfinished",
                                   "/Clips/" + name + " (" + std::to_string(i) + ").mov");
  named.value();
}

vtr::task<void> camera(card_type& card) {
  std::vector<std::byte> sectors(8 * 512); // the volume keeps the sectors it works on here
  std::vector<std::uint32_t> letters(exfat::upcase_room); // and which letters are alike here
  volume_type volume;
  try {
    (co_await exfat::format(card, sectors, {.label = "TRAIL"})).value(); // erases the card
    (co_await volume.mount(card, sectors, letters)).value();
    volume.set_time({.year = 2026, .month = 12, .day = 24, .hour = 6}); // from your clock

    (co_await volume.mkdir("/Clips")).value();
    co_await film(volume, "06.12 a fox at the feeder", 9);
    co_await film(volume, "07.40 Füchse, two of them", 31);
    co_await film(volume, "06.12 a fox at the feeder", 4); // the clock was set back

    const exfat::file directory = (co_await volume.open("/clips")).value();
    exfat::dir_cursor place = volume.list(directory);
    while (const auto entry = co_await volume.next(place))
      std::printf("%7llu bytes  %s\n", static_cast<unsigned long long>(entry->size),
                  std::string(entry->name_view()).c_str());

    (co_await volume.unmount()).value(); // writes what is left: now the card may be taken out
  } catch (const std::bad_expected_access<exfat::error>& failed) {
    std::printf("the card failed: error %d\n", static_cast<int>(failed.error()));
  }
}

int main() {
  std::vector<std::byte> memory(4 << 20); // a card of 4 MiB
  card_type card({.volatile_cache = false}, memory, {}, {});
  vtr::start_detached(camera(card));
  while (card.poll()) { // brings each answer of the card to the coroutine that waits for it
  }

  // The file gets its name when it is whole, as a clip does, so a full disk leaves no half card.
  std::ofstream image("camera.img.part", std::ios::binary);
  image.write(reinterpret_cast<const char*>(memory.data()), std::ssize(memory));
  image.close();
  std::error_code no;
  if (image)
    std::filesystem::rename("camera.img.part", "camera.img", no);
  if (!image || no) {
    std::remove("camera.img.part");
    std::fputs("camera.img cannot be written: is the disk full?\n", stderr);
    return 1;
  }
}
```

<!-- output: examples/exfat_first.out -->
```text
 180000 bytes  06.12 a fox at the feeder.mov
 620000 bytes  07.40 Füchse, two of them.mov
  80000 bytes  06.12 a fox at the feeder (2).mov
```

**This program erases the card it is given:** that is what `exfat::format` does. The next
section takes a card as it is.

- **A clip that has its name is whole.** `film` writes to a file called `unfinished`, and
  `rename` first makes everything written so far safe and then gives the name. When the
  power goes before that, `unfinished` stays, and the next clip starts it anew, once the
  card is repaired (below).
- **A name that is taken is no reason to lose a clip.** `rename` never replaces a file: it
  fails with `exists`, and the clip would stay `unfinished` until the next one erases it.
  So `film` tries the next name.
- `add` appends, because it writes at `file.size`, which `write` moves on. It hands its
  bytes over as a `vtr::lease`: `borrow` names the memory, and `commit` says how many bytes
  of it are filled. `write` gives the lease back beside its result, hence the `.first`.
- What you wrote is safe on the card once `sync`, `rename` or `unmount` has returned, and
  not before. A volume that ends without `unmount`, as when an exception leaves the
  function, writes nothing more, and the card needs a repair.
- The loop over the directory ends at its last name, and at a failed read just the same.
  `newest`, further down, tells them apart.
- `sectors` is for eight blocks, so its size is eight times the card's block size. For
  more of them, say `exfat::volume<card_type, 16>`. `letters` takes the card's own table
  of small and capital letters: `/clips` and `/Clips` are one directory. Both, and the
  card, have to outlive the volume.
- Each call gives a value or an `exfat::error`, and `.value()` throws the error, so one
  `catch` is enough for all of them.
- One thing at a time: a volume has no lock. If several coroutines use it, let them take
  turns with a `vtr::sync::mutex`. And have one `exfat::file` for a file that you write to,
  not two: two of them can damage the card.

Link `vtr::exfat` and `vtr::block`, and on Linux `vtr_allocators_hosted_pages` for the
memory of the coroutines.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Settings and a log beside the clips

The program above works with the file system itself, and erases its card at each start.
For a line at the end of a file, or a small file that has to be whole, there is an
`exfat::drive`, from `<vtr/exfat/drive.hpp>`. It finds the volume on the card, in a
partition or without one, and repairs it after a power cut:

<!-- example: examples/exfat_drive.cpp#camera -->
```cpp
// Names that only this program gives. By the first one, in `.ours`, the drive knows the camera's
// own card.
constexpr const char* settings = "/foxcam-settings.txt";
constexpr const char* log = "/foxcam-log.txt";

// `done` counts the calls that have returned.
vtr::task<void> night(card_type& card, std::string_view wanted, int& done) {
  drive_type drive(card, {.ours = settings});
  done = 0;
  co_await drive.open(); // until close(); it repairs the card if the power went the last time
  co_await drive.append(log, "19:02 armed\n");
  ++done;
  co_await drive.keep(settings, wanted); // the old settings or these, never a half
  ++done;
  co_await drive.append(log, "02:41 fox\n");
  ++done;
  co_await drive.close();
}
```

It has `vtr::exfat::drive drive(card, {.ours = settings});`, and `card` is any device of
this repository in its usual form.

- **`append`** adds to the end of a file, and makes the file when there is none.
- **`keep`** replaces a whole file. When the power goes in the middle, the old contents
  are there or the new ones, never a mixture. It is for settings, not for clips.
- **`load`** reads a whole file into your memory. It gives nothing when there is no such
  file, and throws when the file is longer than the memory.
- **`volume()`** gives the volume of an open drive, with the calls of the first program:
  that is where the clips go.
- A failure is thrown as a `vtr::failure`, and `what()` is a text for a person.

[`exfat_drive.cpp`](examples/exfat_drive.cpp) cuts the power at each write, a hundred
times with other damage:

<!-- output: examples/exfat_drive.out -->
```text
1500 power cuts, something lost 0 times
```

A card can also fail a write while the power is on. A drive then mounts the volume again
and writes again, five times at most, before a call throws.

**`.ours` tells the drive which card is the camera's.** A card on which a write was broken
off needs a repair before anybody writes to it, and a repair gives away what belongs to no
file yet. On a card without that file it may have been the film of another camera: the
drive throws, and writes nothing. When a person has said that the card is theirs, call
`drive.repair()`. So take a name that no other program gives a file.

**A drive never formats a card by itself.** `erase_and_format()` does, for a person who
said so.

**A line that `append` had made safe stays, but after a power cut other bytes can stand
behind the last one.** `drive.last_repair()` tells: `notes` in it counts the files whose
entry was half written. For a log that has to be exact, give each line a checksum, as the
recorder [below](#record-for-hours-and-lose-the-power) does. A file from `keep` is not
affected.

Several coroutines can use one drive: a call waits until those before it have ended. The
guide of [`drive`](../drive/USAGE.md) shows more: directories, parts of a file, dates from
a clock and the free space.

## Take the card that somebody puts in

A drive does this for you. If you want the volume without one, this is how. A card from
the shop has a partition table first, and the file system in a partition; `block::slice`
is that part of the card. `mount_first` looks at each part, and at the whole card when it
has none:

<!-- example: examples/exfat_card.cpp#find -->
```cpp
using part_type = vtr::block::slice<card_type>;
using volume_type = exfat::volume<part_type>;

struct storage {
  card_type& card;
  std::span<std::byte> sectors;     // eight blocks of memory, aligned as the card wants it
  std::span<std::uint32_t> letters; // exfat::upcase_room of them
  std::optional<part_type> part;    // where the file system is
  volume_type volume;
};

vtr::task<exfat::result<void>> mount_part(storage& on, std::uint64_t first, std::uint64_t count) {
  on.part.emplace(on.card, first, count);
  co_return co_await on.volume.mount(*on.part, on.sectors, on.letters);
}

// Mounts the first exFAT file system of the card, which may be one as a whole or have
// partitions. not_exfat: it has none.
vtr::task<exfat::result<void>> mount_first(storage& on) {
  const vtr::io::block_geometry shape = on.card.geometry();
  vtr::lease block = vtr::lease::borrow(on.sectors.first(shape.block_size));
  const auto table = co_await partition::read_table(on.card, block);
  if (!table && table.error() == partition::error::io)
    co_return std::unexpected(exfat::error::io);
  if (!table)
    co_return std::unexpected(exfat::error::not_exfat);
  if (table->k == partition::kind::none)
    co_return co_await mount_part(on, 0, shape.block_count);
  for (const partition::partition_info& part : table->partitions()) {
    const auto mounted = co_await mount_part(on, part.first, part.count);
    if (mounted || mounted.error() != exfat::error::not_exfat)
      co_return mounted;
  }
  co_return std::unexpected(exfat::error::not_exfat);
}
```

[`exfat_card.cpp`](examples/exfat_card.cpp) puts in six cards, and says what each is:

<!-- output: examples/exfat_card.out -->
```text
exFAT on the whole card:
    "HOLIDAY" is ready
exFAT in a partition:
    "HOLIDAY" is ready
pulled out in use:
    the volume was not unmounted properly the last time: it needs a repair before anything can be written
formatted with FAT since:
    it is a FAT card: use vtr::fat
never formatted:
    no exFAT volume was found here: the disk may be empty, or hold another file system
with a start that broke:
    the disk failed to read or write: see that it is still connected, and try again; if it goes on, a part of it is lost: the call that ends in from_copies() reads the rest
```

**None of them is formatted.** When `mount_first` fails, the card is new, or damaged, or
full of somebody's photographs in another file system, and your program cannot tell those
apart for certain. So say what you found, and let a person decide. Erasing belongs behind
a button.

`partition::read_table` is in `<vtr/partition/partition.hpp>`, of `vtr::partition`. For
another device, change `card_type`. Our devices come in two forms, and `exfat` takes the
one that returns its errors, in a namespace called `legacy`: for an SD card on a board
that is `vtr::sd::legacy::card` over the board's SD controller ([`sd`](../sd/README.md)).
Some devices want aligned memory, so give `sectors` the alignment that
`card.geometry().buffer_alignment` says.

## Record for hours, and lose the power

A name that comes at the end is right for a clip. A recording that runs all night has to be
of use up to the moment when the power went, so make it safe piece by piece with `sync`.
Then you can count on this, with a card that keeps what it was told to flush:

- **A file that was not changed since the last `sync` is as it was.**
- **The file that you were adding to has every byte of its last `sync`**, once the card is
  repaired. Until then a list of the directory may leave it out, and `open` then fails
  with `corrupt`. Bytes that you wrote over are another matter: they can be old in one
  sector and new in the next.
- **That file may not end where your bytes end.** A card can leave one sector half old and
  half new, and when that is the sector with the file's entry, the repair cannot know the
  length. It then gives the file too much rather than too little. What follows your bytes
  is what the card held there before: **perhaps a file that somebody deleted.** Do not
  show it or send it on. It can be much: on a card with the usual clusters of 128 KB, one
  torn sector gave a recording 127 whole records of a deleted one, 64 KB
  ([`exfat_records_test.cpp`](tests/exfat_records_test.cpp)).

So only your program can tell where the recording ends, and it needs records that can be
checked:

<!-- example: examples/exfat_power.cpp#records -->
```cpp
// A recording is a head and then records. Each record has its length and a checksum, which also
// covers the checksum before it: a record of another recording, or one from further along in
// this one, does not fit.
struct head {
  std::uint32_t number = 0; // of the file's name
  std::uint32_t id = 0;     // drawn for each recording, for when a number comes again
};
struct record_head {
  std::uint32_t size = 0, checksum = 0;
};
constexpr std::uint32_t longest = 4096; // a damaged record may claim any size

struct recording {
  exfat::file file;
  std::uint32_t last = 0; // the checksum of the last record, or of the head
};

std::uint32_t checksum(std::uint32_t before, std::span<const std::byte> bytes) {
  const auto start = std::as_bytes(std::span(&before, 1));
  return vtr::partition::crc32_final(vtr::partition::crc32_update(
      vtr::partition::crc32_update(vtr::partition::crc32_init, start), bytes));
}
```

The checksum before it is part of each checksum. Without that, a whole record of a
recording that was deleted would be taken for one of this. `crc32_update` is in
`<vtr/partition/crc32.hpp>`, of `vtr::partition`.

To write a record, `append` uses `add` of the first program. To read one, there is `read`,
which takes a lease as `write` does and gives the number of bytes that it read:

<!-- example: examples/exfat_power.cpp#read -->
```cpp
// Fills `out` from a file, or throws.
vtr::task<void> read_at(volume_type& volume, exfat::file& file, std::uint64_t at,
                        std::span<std::byte> out) {
  const auto got = (co_await volume.read(file, at, vtr::lease::borrow(out))).first;
  if (got.value() != out.size())
    throw std::runtime_error("the file is shorter than that");
}
```

<!-- example: examples/exfat_power.cpp#append -->
```cpp
vtr::task<void> append(volume_type& volume, recording& to, std::string_view data) {
  if (data.empty() || data.size() > longest)
    throw std::length_error("a record has 1 to 4096 bytes");
  const auto content = std::as_bytes(std::span(data));
  const record_head front{static_cast<std::uint32_t>(data.size()), checksum(to.last, content)};
  std::vector<std::byte> bytes(sizeof front + content.size());
  std::memcpy(bytes.data(), &front, sizeof front);
  std::ranges::copy(content, bytes.begin() + sizeof front);
  co_await add(volume, to.file, bytes);
  to.last = front.checksum;
}

// The record at `at`, or an empty text when no whole one is there. Throws when the card cannot
// be read: that is not the end of the recording.
vtr::task<std::string> record_at(volume_type& volume, recording& from, std::uint64_t at) {
  record_head front;
  if (from.file.size - at < sizeof front)
    co_return "";
  co_await read_at(volume, from.file, at, std::as_writable_bytes(std::span(&front, 1)));
  if (front.size == 0 || front.size > longest || from.file.size - at - sizeof front < front.size)
    co_return "";
  std::string data(front.size, ' ');
  co_await read_at(volume, from.file, at + sizeof front, std::as_writable_bytes(std::span(data)));
  if (front.checksum != checksum(from.last, std::as_bytes(std::span(data))))
    co_return "";
  from.last = front.checksum;
  co_return data;
}
```

`play` goes through the records and stops at the first that does not fit, and
`cut_to_records` ends the file there:

<!-- example: examples/exfat_power.cpp#whole -->
```cpp
// Calls `use` with each whole record of a recording. Returns where the last one ends, or 0 for a
// file that is no recording of that number.
template <class Use>
vtr::task<std::uint64_t> play(volume_type& volume, recording& what, std::uint32_t number,
                              Use& use) {
  head top;
  if (what.file.size < sizeof top)
    co_return 0;
  co_await read_at(volume, what.file, 0, std::as_writable_bytes(std::span(&top, 1)));
  if (top.number != number)
    co_return 0;
  what.last = checksum(0, std::as_bytes(std::span(&top, 1)));
  std::uint64_t end = sizeof top;
  for (;;) {
    const std::string data = co_await record_at(volume, what, end);
    if (data.empty())
      co_return end;
    use(data);
    end += sizeof(record_head) + data.size();
  }
}

std::string path_of(std::uint32_t number) {
  return "/Recordings/" + std::to_string(number) + ".rec";
}

// Cuts a recording at the end of its last whole record. Returns how many bytes went.
vtr::task<std::uint64_t> cut_to_records(volume_type& volume, std::uint32_t number) {
  recording what{(co_await volume.open(path_of(number))).value()};
  auto ignore = [](const std::string&) {};
  const std::uint64_t size = what.file.size;
  const std::uint64_t end = co_await play(volume, what, number, ignore);
  if (end == 0 || end == size) // nothing in it yet, or somebody else's file, or in order
    co_return 0;
  (co_await volume.truncate(what.file, end)).value(); // safe when it returns
  co_return size - end;
}
```

Which recording was the last one, the directory tells. People put files of their own on a
card, so this takes only names like `17.rec`:

<!-- example: examples/exfat_power.cpp#newest -->
```cpp
// The recorder's files are called 1.rec, 2.rec and so on. Returns the highest number, 0 for none.
vtr::task<std::uint32_t> newest(volume_type& volume) {
  std::uint32_t highest = 0;
  const exfat::file directory = (co_await volume.open("/Recordings", {.write = false})).value();
  exfat::dir_cursor place = volume.list(directory);
  for (;;) {
    const auto entry = co_await volume.next(place);
    if (!entry && entry.error() == exfat::error::not_found)
      co_return highest; // that was the last one
    const std::string name(entry.value().name_view());
    std::uint32_t number = 0;
    std::from_chars(name.data(), name.data() + name.size(), number);
    if (!entry->is_dir() && number < 1'000'000'000 && name == std::to_string(number) + ".rec")
      highest = std::max(highest, number);
  }
}
```

Now a start: mount, repair, and cut the last recording. `exfat::repair` and what belongs to
it are in `<vtr/exfat/check.hpp>`.

<!-- example: examples/exfat_power.cpp#start -->
```cpp
struct after_a_cut {
  int brought_back = 0;    // files whose entry was half written
  std::uint64_t taken = 0; // bytes at the end of the recording that were not whole records
};

// Mounts the card, and puts it in order if the power went while it was in use.
vtr::task<after_a_cut> start(volume_type& volume, card_type& card, std::span<std::byte> sectors,
                             std::span<std::uint32_t> letters) {
  after_a_cut found;
  (co_await volume.mount(card, sectors, letters)).value();
  if (volume.needs_repair()) {
    std::vector<std::uint64_t> bitmap(exfat::repair_bitmap_words(volume.geometry()));
    std::array<exfat::repair_note, 8> notes;
    exfat::repair_report report;
    (co_await exfat::repair(volume, bitmap, &report, notes)).value();
    const std::size_t noted = std::min<std::size_t>(report.notes, notes.size());
    for (const exfat::repair_note& note : std::span(notes).first(noted))
      found.brought_back += note.removed ? 0 : 1; // note.name_view() says which: tell your user
  }
  const auto made = co_await volume.mkdir("/Recordings");
  if (!made && made.error() != exfat::error::exists)
    made.value(); // throws
  const std::uint32_t last = co_await newest(volume);
  if (last != 0) // every time: the repair may have happened before, or on another machine
    found.taken = co_await cut_to_records(volume, last);
  co_return found;
}
```

- **A volume that needs a repair takes no writes.** Each fails with `needs_repair`, so a
  program that forgets this works until the first power cut. Every card needs one that was
  mounted and not unmounted, even if nothing was written. A mount with
  `{.read_only = true}` leaves no such mark.
- **The notes are for people.** Each names a file whose entry was half written, with the
  length found and the one given, and `removed` when nothing could be brought back.
- **The last recording is checked at every start,** and not only after a repair or a note.
  A note comes once: when the power goes again after the repair, the next one finds
  nothing to note. And when a PC repaired the card in between, this mount finds it in
  order, with the bytes of others still at the end of your file.
- **That costs a read of the whole file.** An hour with a record of 500 bytes each second
  is 1.8 MB, and 3572 requests to the card. So begin a new file every hour or so.
- **It checks one file, because the recorder writes to one,** the newest. If yours has
  several open at once, check each of them.
- `cut_to_records` leaves a file alone that has the name of a recording and does not begin
  with its number: it is somebody else's.

And the recording itself, which begins a new file at each start:

<!-- example: examples/exfat_power.cpp#record -->
```cpp
vtr::task<void> record(volume_type& volume, std::string source, int records, int& safe) {
  const std::uint32_t number = co_await newest(volume) + 1;
  recording to{
      (co_await volume.open(path_of(number), {.create = true, .exclusive = true})).value()};
  head top{number, std::random_device{}()};
  const auto bytes = std::as_writable_bytes(std::span(&top, 1));
  co_await add(volume, to.file, bytes);
  to.last = checksum(0, bytes);
  for (int i = 1; i <= records; ++i) {
    co_await append(volume, to, next_from(source, i));
    (co_await volume.sync()).value();
    safe = i; // from here on this one is safe
  }
}
```

`next_from` makes up the text of a record. With small records, call `sync` for every tenth
only: what came after the last `sync` is lost.

[`exfat_power.cpp`](examples/exfat_power.cpp) runs this on a simulated card on which an
older recording was deleted. It cuts the power at each write, a hundred times with other
damage, on a card that leaves every unflushed write half done. The next start loses its
power as well, and the one after that has to find everything:

<!-- output: examples/exfat_power.out -->
```text
3600 power cuts
38 times the recording's entry was half written, and brought back
1 of those times it had other bytes after its last record
after the next start, a synced record was missing 0 times,
and the recording had something not its own 0 times
```

The one time with other bytes is what the records are for. It is rare, and it can put
somebody's deleted file at the end of yours. The clusters of 4 KB on this card hide how
much it can be.

**After a power cut, put the card back into the recorder before anything else repairs it
or writes to it.** What we know of the others:

- **Linux** mounts such a card with no more than a warning in its log, and lets you write
  to it. Do not.
- **`fsck.exfat`**, the repair tool on Linux, deletes a file whose entry is half written,
  the one that ours brings back. We read that in the source of exfatprogs and have not run
  it.
- **Windows**: we do not know.

### What it costs

[`exfat_cost.cpp`](examples/exfat_cost.cpp) measures the coroutine frames that each
operation needs at once, and the requests to the card until it returns, each time on a
volume that was just mounted. Where no flushes are shown, the change is not safe yet. With
GCC 14 in this repository's debug build:

<!-- output: examples/exfat_cost.gcc.out -->
```text
                         bytes of     requests
                         frames   reads writes flushes
nothing                     400       0      0       0
format a card of 8 MiB     4304      56     47       5
mount                      4656      28      1       1
unmount                    2416       0      1       1
make a directory           7088       2      2       0
open a new file in it      6032       2      0       0
the first record, sync     4784       1      3       3
one more, sync             4144       2      2       2
write 64 KiB, sync         4784       1      3       3
read 64 KiB                1840       1      0       0
the next name in a list    2928       1      0       0
rename the file            6192       2      2       2
repair, nothing torn       7696      28      0       0
repair, the file torn      8912      28      1       1
remove the file            4016       2      1       1
the volume: 760 bytes, 4096 for its sectors, 8192 for its letters
```

- **Where is it allocating?** Only for coroutine frames, from the default pool, which keeps
  them for the next call. You cannot name another place for them. The first line of the
  table is what the measurement itself takes.
- **How large are the frames?** Up to 6 KB, when a directory is made. An optimizing Clang
  20 needs [no more](examples/exfat_cost.clang.out). A repair takes 8 and 10 KB. With the
  12 KB for `sectors` and `letters` that is about 22 KB, and the map for a repair comes on
  top: on a board with 64 KB, look at that one first.
- **What does a record cost the card?** Two or three writes and as many flushes, when it is
  synced. A card wears with each write, so sync many small records together, and accept
  that the last ones can be lost.
- **What does a repair need?** Two bits of memory for each cluster of the card, and whoever
  formatted the card chose those: 128 GB in clusters of 128 KB make 250 KB, and in
  clusters of 32 KB 1 MB. `exfat::repair_bitmap_words(volume.geometry())` says it for the
  card that is in. If that is more than you have, tell your user, and leave the card
  mounted for reading. And time: it reads every directory at least four times.
- **How large are the clusters?** `format` takes 4 KB up to 256 MB, 32 KB up to 32 GB and
  128 KB above. Each file takes whole ones.

## When it goes wrong

`exfat::describe(error)` gives a text for each error, for the person who runs your program.

- **`not_exfat`** is also the answer for a card that something else formatted or
  partitioned since, even when an old exFAT backup is still on it. A mount that used the
  backup there would write into the new contents.
- **`reads_copy`** from `mount`: the start of the card cannot be read, as after a power
  cut while it was written. exFAT keeps a copy of it, which can be of files that somebody
  has replaced since. Mount it again first: a card that was loose for a moment is whole
  then. If it stays so, `volume.mount_from_copies` opens it by the copy, to be read only:
  copy the files off, and look at each. A person who knows that nothing else has formatted
  this card since can have its start written again, with `exfat::repair_from_copies`.
- **`io` from `repair`,** again after a second try, means that the card can no longer keep
  what is written to one of its own sectors. Everything on it can still be read: copy the
  files off, and take another card.
- **`corrupt` for a file, on a card that needs a repair,** means that the file is there and
  its entry is half written. Repair, and look again. It is not `not_found`: do not make a
  new file in its place.
- **`corrupt` from `repair`** means that something other than a power cut damaged the card,
  so that two files claim the same place. Reading still works: copy the files off, compare
  them with what they should hold, and format.
- **`no_space`** changes nothing in the file. But the file was opened, so an empty one stays
  behind, and if `.truncate` emptied an old one, that is gone.
- **After a `rename` that failed with `io`, ask `volume.needs_repair()`.** The card may
  hold the file under both names then, and the volume takes no more writes, because
  removing one of them would free the other's bytes. Call `exfat::repair` as `start` does,
  on the same volume and without a new mount: it leaves the file one name, either of the
  two. The same can happen when a new file or directory makes its directory grow.
- **After a card was pulled out, call `volume.abandon()`** before you mount again. The
  volume still belongs to the card that went. A file that was open has to be opened anew:
  the old `exfat::file` gives `invalid_argument`.
- **`set_time`** returns false for a year that exFAT cannot write, as from a clock that
  nobody has set. Without it, all files are dated 1980.
- When memory runs out, the call itself throws `vtr::out_of_space`, as for every coroutine.
  Ask `needs_repair()` then as well.

### When `sync` fails

A drive's `append` and `keep` see to this by themselves, up to five times. What follows is
for what you write through a volume.

**Call it again, and look at the answer.** Most programs need no more than that. The
volume still has what is not safe yet, and writes all of it once more. When `sync` says
that it worked, that is true, whatever went wrong before. If `io` stays, try the card in
another slot, then throw it away.

One error is different: `writes_lost`. Large pieces go straight from your memory to the
card, and the volume does not keep them. When the card then fails to save, nobody has them
but you. Calling `sync` again does not help: the volume writes nothing more until it is
mounted again. So keep what you wrote since the last good `sync` until the next one. After
`writes_lost` call `volume.abandon()`, mount, repair, and write it again. Not after `io`:
`abandon` writes nothing, and would throw away what the next `sync` can still save.

Linux does not write again after a failed `fsync`, and the next one may say that all is
well. That is why the database PostgreSQL stops itself at the first failure and starts
again from its log.

**After such a failure, do not believe what you read** until the card was taken out or lost
its power, file contents included. A card may go on showing what it has lost. So write
again from memory, without looking first what is missing. A drive does that within one
call. But when the call has thrown and the program starts again, `load` may give what the
card only shows. The library cannot see that, and we know no cure in a program: tell your
user, and let the card lose its power before anything is saved again.

If two volumes are on one card, only the one that asked hears of the failure. Tell the
other: `other.other_flush_failed()`.

## Testing your program

All programs here ran without a card. `vtr::block::legacy::memory_device` is one made of
memory. With `{.volatile_cache = false}`, as in the first program, it writes at once. With
`{}` it keeps writes in a cache until it is told to flush, as real cards do, and needs two
more pieces of memory for that:

<!-- example: examples/exfat_power.cpp#card -->
```cpp
// A card in memory that keeps writes in a cache until it is told to flush.
struct test_card {
  explicit test_card(std::vector<std::byte> content) : memory(std::move(content)) {}
  std::vector<std::byte> memory;
  std::vector<std::byte> cache = std::vector<std::byte>(memory.size());
  std::vector<std::byte> log = std::vector<std::byte>(65536); // the unflushed writes
  card_type card{{}, memory, cache, log};
};
```

`cut_power_after_writes(1, {.seed = 7})` cuts during the next write, and another seed
leaves other damage. `{.seed = 7, .keep = false, .lose = false}` leaves each unflushed
write half done. From then on every request fails, so your calls return `io`, until
`power_on()`. Then use a new volume, as after a restart. `fail_reads(500, 100)` makes a
hundred blocks unreadable from block 500 on, and `fail_writes` does the same for writing.

Write your code against a `volume_type` of your own, as here, and the test differs from the
device in one line.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It reads and writes cards of any size that exFAT allows, and keeps what was synced through
a power cut, if you follow the advice on records above. A drive says the usual things of
settings and logs in a line. What it lacks is a volume that is as easy to use, and a
recording that finds its own end.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::vector<std::uint32_t> letters(exfat::upcase_room); // and which letters are alike here`
  breaks 1: memory that exists only for the library, of a size and type that a reader has to
  look up. Wanted: `exfat::volume volume(card);`.
- `vtr::lease bytes = vtr::lease::borrow(piece);` breaks 1: a lease and its length to write
  bytes at the end of a file. Wanted: `co_await clip.append(second);`.
- `using card_type = vtr::block::legacy::memory_device<>;` breaks 1: the devices in their
  usual form do not work, only those of a namespace called `legacy`. Wanted:
  `vtr::block::memory_device`.
- `(co_await volume.mount(card, sectors, letters)).value();` breaks 2: what it throws does
  not say what the matter is, only its number. Wanted: a thrown `vtr::failure` that says
  `no space` by itself.
- `if (!entry && entry.error() == exfat::error::not_found)` breaks 2: the end of a list and
  a card that broke look alike until you ask. Wanted: `next` gives an empty
  `std::optional` at the end, and throws when it cannot read.
- `struct record_head {` breaks 4: each program that records has to make up a format to
  find its own end again. Wanted: `exfat::journal log(volume, "/Recordings/1.rec");`,
  which opens at the last whole record.
- "timestamps from a clock" breaks 4: files get the date that you set last, so a recorder
  that runs for days has to set it again. Wanted: `exfat::volume volume(card, clock);`.
- "coroutine frames come from the default pool" breaks 3: you cannot give them a place of
  your own. Wanted: `co_await volume.open(std::allocator_arg, frames, path)`.
