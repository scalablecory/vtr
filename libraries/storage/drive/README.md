# drive

Status: experimental (0.1.0). Decisions 0245, 0262 and 0267.

Names: target `vtr::drive`, include `<vtr/drive/...>`, namespace `vtr::drive`.

A card, a stick or a disk with the volume on it, for a program that keeps a few files
there. It looks for the medium, finds the volume, mounts it, and repairs what a power cut
or a pull left of its own work. It names no file system: a program includes
`vtr/fat/drive.hpp` and uses `fat::drive`, or `vtr/exfat/drive.hpp` and `exfat::drive`.
`any-drive` takes either. [USAGE.md](USAGE.md) shows both in use, and what differs between
them.

- `append` adds to a file, `keep` replaces a whole one, `load` reads one. What they wrote
  is safe when they return, also when a flush failed on the way.
- `list`, `read` (a part of a file), `make_directory`, `remove` and `free_bytes`. Files
  get their dates from the program's clock.
- Between two calls the medium may be another one, or none; `open()` holds it for longer.
  `changed` waits until one is put in.
- Calls of several coroutines take turns.
- Only a card with the program's own file is repaired without a question, and none is ever
  formatted without one.
- `erase_and_format` takes a blank medium or the one partition for files,
  `erase_partition` the one that a person was shown, `erase_whole_disk` everything
  (decision 0267).
- A disk with something else on it is named, not written.

API: `vtr/drive/drive.hpp` (`basic_drive`, `options`, `open_options`, `list_options`),
`vtr/drive/listing.hpp` (`listing`, `entry`), `vtr/drive/erase.hpp` (`partition_there`,
`look_options`, `data_place`), `vtr/drive/clock.hpp` (`clock`, `date_time`),
`vtr/drive/error.hpp` (`error`, `describe`).

```cpp
vtr::fat::drive drive(card, {.ours = "/cellar-weather.csv"});
co_await drive.append("/cellar-weather.csv", line);
co_await drive.keep("/cellar-weather.set", settings);
std::optional found = co_await drive.load("/cellar-weather.set", memory);
```

Examples: `examples/drive_first.cpp` (one program over both file systems),
`examples/drive_days.cpp` (a file a day, and the oldest removed),
`examples/drive_choose.cpp` (which of several disks is the program's),
`examples/drive_erase.cpp` (a button that erases, and what a person is asked).

Untrusted input: everything on the medium, file names too; fuzzed by `drive_fuzz` and `drive_exfat_fuzz`.
Footprint gate: `drive_footprint`, `drive_reads_footprint`.

## Files

Header-only.

- `include/vtr/drive/drive.hpp`: `basic_drive`, with the contract of each call.
- `include/vtr/drive/listing.hpp`: what `list()` gives, in pages of its own.
- `include/vtr/drive/clock.hpp`: a date, and how a clock's time becomes one.
- `include/vtr/drive/turns.hpp`: whose turn it is; the waiting ones are in their own
  frames.
- `include/vtr/drive/error.hpp`: what a drive refuses, with a text for each.
- `include/vtr/drive/detail/medium.hpp`: what a device says of its medium, and how
  `changed()` waits.
- `include/vtr/drive/detail/cause.hpp`: why a step failed, whoever said so, and the one
  place that throws it; the names of the files beside.
- `include/vtr/drive/erase.hpp`: what a program can tell a person before it erases: which
  partition, and where something was met.
- `include/vtr/drive/detail/open_impl.hpp`: finding, mounting, repairing, formatting.
- `include/vtr/drive/detail/copies_impl.hpp`: whose a disk is that only the copy of its
  first block names.
- `include/vtr/drive/detail/erase_impl.hpp`: what may be erased, and the calls that do it.
- `include/vtr/drive/detail/files_impl.hpp`: the calls on files, and the rule of `keep`.
- `include/vtr/drive/detail/page_memory.hpp`: memory from `alloc::pages`, given back.
- `include/vtr/drive/detail/window.hpp`: the device in the old form that a volume wants,
  as a whole or one partition of it; it remembers the device's last failure.
- `fuzz/drive_seeds.py`: writes the hand-made seeds of `drive_fuzz`; `fuzz/use_disk.hpp`:
  what both fuzz targets do with a disk, and what has to hold.
- `tests/kit.hpp`: the file system of a test. Each is built once for FAT and once for
  exFAT. `tests/erase_kit.hpp`: disks of other systems, and what the tests of erasing do
  with them. `tests/worn_kit.hpp`: cards that have lost sectors.

What a file system has to bring is `fat::drive_system` in
`libraries/storage/fat/include/vtr/fat/drive.hpp`, and `exfat::drive_system` beside it.

## Ownership, cancellation, allocation

The drive refers to the device, to the clock and to the texts in its options, which must
outlive it. It is not movable, and making it asks nothing of the device. A call waits for
those before it, in their order, without memory; `turn(stop)` waits for that and can be
canceled. `forget()` during a call panics. A call cannot be canceled; its path, bytes and
memory stay as they are until it returns. A drive that is destroyed while a call runs or
waits, `changed()` included, panics and says so.

`changed(stop)` takes no turn, and one coroutine at a time may be in it. It needs two
members of the device: `medium_sign()`, 0 without a medium and another number for each
that was put in, and `timers()`. `sd::card`, `sd::high_speed_card` (over a controller that
has `card_sign()`) and `usb::stick` have them. A device whose medium can be taken out
needs `find_medium()`; one that nobody can change says `medium_stays`. Neither: it does
not compile.

A drive that is held open has to learn that its medium was away. `medium_sign()` tells it;
where that is missing, `medium_finds()` does, how often the device has found a medium. A
device with neither fails each request on a medium that was away, with `not_connected`,
`not_found` or `closed`, until `find_medium()`.

A `listing` has pages of its own from `alloc::pages`, and is good when the drive has gone.

An open drive has memory from `alloc::pages`: the volume's sectors, and 4096 bytes. That
is two pages at blocks of 512 bytes, and nine at 4096; with exFAT it is two more, for its
table of letters. A repair takes two bits for each
cluster while it runs, 488 KB for a card of 32 GB. `erase_and_format()` takes 64 KB if it
can get them, and else works with what it has. The default pool gives the coroutine
frames.

### Errors

- `io_failure`: `no_medium`, `was_away`; `first_block_lost`, `file_table_lost` and
  `copy_unproven` ("A second copy" below); the device's failures; the volume's `io` and
  `writes_lost`.
- `state_conflict`: `nothing_known`, `no_such_partition`, `needs_repair`, `closed`; the
  volume's `not_found`, `exists` and `read_only`.
- `malformed_data`: `lost_table`, `first_copy_damaged`, `changed`, `beyond_repair`; a
  damaged table or volume.
- `out_of_space`: a full volume, and `no_buffer_space` without memory.
- `invalid_argument`: every other code, among them a disk that holds something else, and
  `may_hold_files`, which only `erase_and_format()` throws, and `not_as_shown`, from
  `erase_partition()` alone.
- What the device's `find_medium()` throws passes through.
  `no_card_detect` is from `changed()` alone.
- Values: `load()` and `read()` give nothing for no such file, `list()` is empty for no
  such directory, `remove()` is false when there was nothing, `holds()` for a disk without
  the file, whatever is on it. `changed()` is false after a stop.
- A listing without the damaged entries and those whose name cannot be in a path, or cut
  at `at_most`, says so: `is_whole()`.
- After a throw of `make_directory()` some of the directories may be there, whole and
  empty; of `remove()`, the file with all its bytes, or none.
- After a throw of `append()` the file has what it had, and perhaps some or all of the new
  bytes; of `keep()`, the old contents or the new. After a failure of the device the drive
  is closed, whoever opened it. The next call opens it again, finds the volume marked, and
  repairs it when the `.ours` file is there ("Known hazards" has the case that it is not).
- A failure to unmount after a call whose work is safe is not thrown: the program would do
  it twice. The next call finds the volume marked, as above.

### A second copy

**A volume that writes never reads from a copy, and a volume that reads from a copy never
writes.** A card can lose the block that was being written when the power went: it fails
each read of it. FAT32 and exFAT have their first block twice, and FAT its table. A copy
can be old, or of a volume that somebody has replaced since, and nothing on the card
tells.

| cannot be read | `load()`, `list()`, `holds()` | a change, and `repair()` |
|---|---|---|
| the first block of FAT32 or exFAT | `first_block_lost` | `first_block_lost` |
| a block of FAT's first table | files that need it: `file_table_lost`; the others as always | the block is written again when the second table is what a cut leaves; else `copy_unproven` |

- **A program that writes to an exFAT card stops when a cut took the first block,** which
  exFAT writes each time the card is opened for writing. FAT32 writes its first block only
  in a format, so there it goes on.
- `open_from_copies()` is for a person who wants to save what is left: it reads by the
  copies, whatever they are, and never writes. **A file's bytes can be another's then.**
  It stays open when one file cannot be read. Over exFAT it is also the way past a lost
  sector of the root directory, with which every other call fails with "the disk failed to
  read or write": the other files are there, and `list()` says that it is not whole.
- **No repair writes the first block from its copy.** Nothing on a disk without it proves
  that it is still yours, so `repair()` and `repair_from_copies()` refuse
  (`first_block_lost`), and nothing was written. Copy the files off with
  `open_from_copies()`, then format: `erase_whole_disk()` needs no block that can be read.
  On exFAT that is so for each of the first twelve blocks.
- `repair_from_copies()` repairs a drive that is open by its copies, when its first block
  is there, and leaves it open for writing.
- `reads_copy()` says that the last call met such a block: the card is failing.
- `last_repair()` counts and names the files that only FAT's second table could place.
- To be sure of the second table takes a look at the whole volume. A call does that by
  itself up to 2^20 clusters (a card of 32 GB): some 50,000 reads more. Over that it looks
  through both tables once, as each repair does, and throws `file_table_lost`. Then a
  person has to say `repair()`: 98,000 reads more on an empty card of 128 GB, with 218,000
  for the repair when it is full.
- After five calls whose own repair failed, only one of 16 calls tries it again; the
  others give the last failure at once. `repair()` always tries.
- One read that fails is made again by the drive, on the same card, when it mounts. The
  volumes never do so: they cannot know whose card is there by then.

## Limits and frames

- One change is tried five times: the volume is mounted again and repaired, and the change
  is made once more. A disk can go on showing what a failed flush lost, so before the
  repair each table and directory sector in question is written once more, as the disk
  shows it, and in the order of every other change. That needs a device that knows its
  medium (`medium_sign()`, `medium_finds()` or `medium_stays`).
- The path of a file for `keep()` has at most 1011 bytes, and its name at most 242
  characters of UTF-16, since the file beside it has 13 more.
- More than eight files beside one name are `corrupt`: `keep()` leaves one or two. A
  `keep()` or `append()` that says so has removed eight.
- A table with more partitions than `partition::table<>` holds is `which_partition`.
- On an open drive an `append()` is two writes and two flushes, if the file does not grow
  into a new cluster, and a `keep()` 15 flushes over FAT and 7 over exFAT. FAT takes one
  more for each new name in a part of the directory where no long name was. Opening and
  closing takes two or three more. A medium that is there gets no request to look for it.
- A call on a drive that is held open reads one block, to see whether the medium was away.
  Who pays: a program that calls `open()`, over an `sd::card` in a slot without the wire
  that tells of cards. With the wire, on a USB stick, over a medium that stays and on a
  closed drive, a call reads nothing for it.
- The largest frames with an optimizing Clang: 5.1 KB while `partition::read_table` runs,
  2.4 KB for the search around it, 1.3 KB for a look at the files beside a name. The
  repair of a FAT volume has one of 5.7 KB. `erase_and_format()` has one of 7.5 KB when it
  looks for the partition for files, with the table's reading in it, and so have
  `partition_to_erase()` and `erase_partition()`. `tests/frames.json`
  has the limit of each coroutine of the drive's own.
- `changed()` looks four times a second, only while somebody waits, and tells a card that
  two looks in a row have found.
- `free_bytes()` reads the FAT, or the bitmap of exFAT, once for each mount.
- `erase_and_format()` reads up to 39 MiB of a blank medium, whatever its size, before it
  writes: half a second at 80 MB/s, 15 s over a slow SPI. `look_options::stop` ends that
  with nothing written. A medium with a volume takes 40 to 60 reads.

### Size

What a program links, in bytes, over the same program with the device alone (Clang 20,
`-O2`, x86-64, `--gc-sections`, a `fat::drive` over `block::memory_device`), as
`tools/footprint/size_table.py drive` measures it (within 2 % or 256 bytes, by the test
`drive_size_table`):

| the program | code | constants |
|---|---|---|
| calls `append()`, for names in every alphabet | 240,304 | 11,208 |
| the same with `fat::ascii_letters` | 239,728 | 10,480 |
| and calls `list()` | +5,792 | +128 |
| or calls `keep()` | +8,864 | +176 |
| calls `load()` alone, and so has no code that writes | 115,408 | 8,984 |
| the first line's, and calls `erase_and_format()` | +40,848 | +844 |
| or calls `erase_whole_disk()` | +25,936 | +556 |
| or calls `partition_to_erase()` and `erase_partition()` | +46,832 | +924 |

Each further type of device has nearly all of this code once more. Of the first line about
81,000 are the volume's functions and 57,000 those of its repair, both in
[fat](../fat/README.md#size). The turns are in each line: a program with one coroutine has
them too, as its calls go through the same code. Dates, `changed()`, `read()`, `remove()`
and the erasing add no code where nobody calls them. Each erasing call links its own steps
alone: `erase_whole_disk()`, which asks nothing of the disk, has none of the code that
looks whose it is.

On a Cortex-M33 (GCC, `-Os`) `append()` takes 140,792 bytes of code on FAT and 134,932 on
exFAT, and `load()` alone 67,088 and 70,144. **Who has no room for 140,792 bytes takes
[fat](../fat/README.md) itself, with 50,040** for mounting, writing a file and
unmounting. The program then finds the partition, decides when to repair, and writes again
what a failed flush lost.

## Known hazards

- **A second program with a file of the same name.** The name in `.ours` is all that tells
  whose a card is. Take one that no other program gives a file.
- **A first use that is broken off can ask for `repair()`.** The volume is marked before
  the `.ours` file is on it. A pull, a cut, a failed unmount or a refused frame between
  the two leaves a card that looks like a stranger's: every later write says
  `needs_repair`, until a person says `repair()`. A card that `erase_and_format()` made
  has the file from the start. For any other, `append(ours, "")` when the card is put in
  makes the time short.
- **A card that is exchanged on an open drive.** The next call goes on with the card that
  is there, the same or another. After a use of `volume()` it throws `was_away` instead:
  what that user had not synced is lost. So do `remove()` and `keep()`, since on another
  card the file of that name can be somebody else's. `open()` never throws it. **A closed
  drive says nothing of an exchange**: each call takes the card that is in.
- **A card that goes away in the middle of an `append()`** makes it throw `was_away`,
  though the line may be on the card. A program that adds it again can have it twice.
- **A card detect that is tied to ground** says for ever that a card is there, so an
  exchange costs one call. The first one that needs the next card fails: with `was_away`
  when it changes files, else with the device's failure. It writes nothing to that card,
  and the call after it takes it. What a call answers from memory until then is the old
  card's. Leave such a pin out of the controller's configuration: the drive then looks for
  a card by itself.
- **A card that is exchanged in a USB reader** is found only by a request that fails,
  since only the reader is told. A call that needs no request, as a `holds()` or `list()`
  whose blocks are in memory, answers for the card that has gone. Over `usb::msc::disk`
  the request fails when the reader says that the medium changed or that it was reset, or
  when its answer is lost; a change can reach the new card only if the reader reports
  nothing, or says that its medium cannot be taken out. `close()` the drive before the
  card goes to a PC.
- **A line between a `load()` and a `keep()`.** Each call has its turn, but two calls do
  not belong together: another coroutine's can come between.
- **`erase_and_format()` erases a disk of Windows.** It takes a blank medium, or a disk or
  card whose one partition for files is FAT, exFAT or NTFS, with everything on it. A disk
  out of a Windows computer in a USB adapter is such a one. So is a Raspberry Pi's card:
  its start-up partition is the only one for files, so that is what goes, and the Pi no
  longer starts from it. To ask the person first, begin with `partition_to_erase()`.
- **`erase_and_format()` does not see everything.** A blank disk is looked at in its first
  16 MiB, its last 2 MiB, and 128 KiB at each power of two and at 128 places between: data
  that lies only elsewhere is erased. On a disk with a whole FAT, exFAT or NTFS volume it
  looks for the marks of `partition/foreign_marks.hpp` alone, a list of common systems. A
  system that is not in it, and left the old volume whole, is erased.
- **`erase_whole_disk()` asks for nothing**: every partition goes, a Linux system's too.
  When a power cut ends it early, `erase_and_format()` may refuse what is left, and a
  person has to say `erase_whole_disk()` again.
- **An old FAT volume can be mounted on a disk that another system uses now.** `open()`,
  `append()` and `keep()` take a FAT volume that holds together, as every system does, and
  look for nobody else's marks. A file then goes into clusters that the FAT calls free.
- **A cut can cost lines that were safe,** over FAT. On a card that leaves a sector half
  old and half new, the size of a file that `append()` was changing can come out too
  small, and the repair cuts the file there. `last_repair()` counts it in `tails` when the
  file loses whole clusters by it; a smaller loss leaves no trace. `keep()` never writes to
  the file that is in force.
- **A cut can put bytes behind the last safe line that are not the file's,** over exFAT,
  on such a card: the repair gives the file too much and not too little. They can be a
  deleted file's. `last_repair()` counts it in `notes`. Until that repair the file is
  hidden: `load()` on a closed drive, which repairs nothing, throws `corrupt`, if `keep()`
  has left no whole copy beside it.
- **A card that cannot read a sector after a cut.** When that is a sector of the
  directory, the files in it are lost. `kept` holds one value on such a disk. "A second
  copy" above says what else can be read, and when the card takes changes again. FAT12 and
  FAT16, on small cards, have no copy of the first block.
- **An old copy of a first block can speak for a volume that is gone,** when the block
  itself cannot be read. Only `open_from_copies()` listens to it, and never writes: the
  files that it lists can be an earlier owner's, and their bytes the present one's.
- **A name behind a lost sector of a directory may be a deleted file's.** The list of a
  drive that is open by its copies says so (`entry::may_be_deleted`), and that names may
  be missing (`is_whole()`). Show such files apart: their bytes can be another file's.
- **A disk that says yes to a flush and does nothing.** After a power cut a file that a
  call had made safe can be gone, old, or have bytes that nobody wrote to it, and no
  program can see it. On exFAT every file can go: when the directory was growing, the card
  does not open any more (`beyond_repair`), and has to be erased. `kept` gives an older
  value or none on such a disk, and never one that nobody saved.
- **After a cut a PC may show only `<name>.1A2B3C4D.new`**, with all of the bytes, until
  the next `keep()` or `append()` to that file.
- **Somebody who empties the file on a PC**, after such a cut and before the next
  `keep()`, gets the bytes back.
- **`open({.read_only = true})` and then a change** throws the volume's `read_only`.
- **A handle of `volume()` can end during a call.** After a failed flush the volume is
  mounted again. An old `file` then gives `invalid_argument`, and reaches no other file.
- **After a call that threw because the disk failed**, what the disk shows may not be on
  it, and a file that seems to be removed can be back after a power cut. The same drive
  object remembers what is in question, whatever is called in between, and its next call
  that changes files puts it right, on the same medium. Nobody does that when the program
  was started again while the disk kept its power, when `repair_from_copies()` has failed
  several times, or **over a device that cannot tell its media apart**, with none of
  `medium_sign()`, `medium_finds()` and `medium_stays`. There it also holds for a
  `remove()` or `keep()` that has returned, when a flush in it failed once.
- **A device that shut down with a request in flight** may still write to its buffer. The
  drive never uses that memory again, nor gives it back: 8 KB at blocks of 512 bytes, 16
  with exFAT, for each time that the device shuts down, and once more while it stays shut.

## Not supported

Renaming, and writing in the middle of a file: `volume()` does those. `changed()` over a
device without `medium_sign()` (it does not compile): `raspberry-pi`'s `card_slot` is one.
Telling a card that is put into a USB reader. Removing a directory
that has files. Writing a partition table, or repairing one. A disk with two
volumes that both fit, unless `.partition` names one. A device whose buffers have to start
at multiples of more than 4096 bytes (`unsuitable_alignment`). `keep_tails` in the repair
that a drive makes by itself.

## Verification

On `block::memory_device` in a slot that can be emptied and counts requests. The `_exfat`
tests are the same cases over exFAT.

- `drive_test`, `drive_open_exfat_test`: which volume is taken and when it is repaired; a
  card that is exchanged, or pulled at any request; `holds`, the memory, and the codes.
- `drive_files_test` (26 cases): the three calls, a write or flush that fails, a full
  card, and power cuts at each write in two shapes of a torn sector: the file is the old
  one or the new one, with each line of an earlier call. (Too short to show FAT's hazard
  above.) `drive_flush_test` (6 cases): what a failed flush lost, with each other call
  between it and the next change, a cut while it is put right, and another card.
- `drive_tree_test` (19 cases): `list`, `read`, directories, `remove`, dates, turns, 720
  to 1,760 power cuts for each call that writes.
- `drive_guests_test` (9 cases): what others left on the card: a file marked read-only,
  names that are none, a damaged partition beside the good one; what an erase takes and
  what it refuses; a format of a whole disk cut at each write, and done again.
- `drive_erase_test` (17 cases): other systems' disks and partitions behind a blank first
  block; the look, stopped, or with another card in the middle or at its end; a format cut
  at any byte of the first block; a partition shown to a person, and the medium compared
  before and after.
- `drive_theirs_test` (16 cases): the marks of ten other systems behind a whole volume and
  behind a format that was cut off, against each call that erases; tables that this
  program cannot use, also behind a volume's fields; an old volume of which only the
  beginning is left; blocks that cannot be read.
- `drive_changed_test` (12 cases): cards put in and out, on a drive open and closed. A
  card that goes to a PC at each request of a call: `any-drive`'s `any_drive_away_test`.
- `drive_unreadable_test` (17 cases): "A second copy", on a drive open and closed.
  `drive_copies_test` (10 cases): what a copy must not do, on a disk that may be another
  system's now, or with another card in the place; the call that each refusal names; the
  names and marks in the list of a damaged card. `drive_rescue_test` (1 case): a search
  over cards that lost sectors: each file comes back or is said to be lost.
- `drive_bad_days_test` (4 cases): `sim::search`es over what can happen to a card for some
  days, held against what the program was told; a card with another owner before; one that
  is exchanged for a copy of it; a disk whose flush lies.
- `drive_step_test` (8 cases): each call broken off at each frame. `drive_refused_test` (5
  cases): no pages, and none kept.
- `drive_sweep_test` (3 cases): random calls against a model, with the power cut, a write
  torn, or requests that fail.
- `drive_fuzz`: any disk, `drive_exfat_fuzz`: a damaged one. What only reads writes nothing,
  and what `keep` and `append` returned for is there. `drive_frames`: the frames' limits.
- `drive_reads_footprint`: a program that only reads has no code that writes, over FAT and
  exFAT (`tests/drive_reads_probe.cpp`).
- On a card of QEMU's, by hand: `tests/README.md`.
- Mutation specs: `tests/mutations.json`.

## Benchmarks

`drive_bench` measures what a call costs beside the medium: the disk is in memory, and
takes no time. On 2026-12-27, preset linux-clang (Clang 20), a Ryzen 9 5950X (32 threads)
under WSL2, quiet at a load of 1.5 at most, `drive_bench --cpu 6`, the median of five
runs: 64 bytes over FAT take 6.38 us to keep and 0.51 us to load on an open drive, 7.47 us
and 1.18 us on a closed one. `free_bytes()` of 32 GB of FAT32 takes 2.16 ms on a closed
drive. A card's reads and flushes take far longer ("Limits and frames" counts the
flushes). `drive_bench_counts` holds the instructions of each case within 5 %
(`benchmarks/counts.json`).
