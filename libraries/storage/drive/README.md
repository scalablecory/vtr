# drive

Status: experimental (0.1.0). Decision 0245.

Names: target `vtr::drive`, include `<vtr/drive/...>`, namespace `vtr::drive`.

A card, a stick or a disk with the volume on it, for a program that keeps a few files
there. It looks for the medium, finds the volume, mounts it, and repairs what a power cut
or a pull left of its own work. It names no file system: a program includes
`vtr/fat/drive.hpp` and uses `fat::drive`, or `vtr/exfat/drive.hpp` and `exfat::drive`.
[USAGE.md](USAGE.md) shows both in use, and what differs between them.

- `append` adds to a file, `keep` replaces a whole one, `load` reads one. What they wrote
  is safe when they return, also when a flush failed on the way.
- Between two calls the medium may be another one, or none; `open()` holds it for longer.
- Only a card with the program's own file is repaired without a question, and none is ever
  formatted without one.
- A disk with something else on it is named, not written.

API: `vtr/drive/drive.hpp` (`basic_drive`, `options`, `open_options`),
`vtr/drive/error.hpp` (`error`, `describe`).

```cpp
vtr::fat::drive drive(card, {.ours = "/cellar-weather.csv"});
co_await drive.append("/cellar-weather.csv", line);
co_await drive.keep("/cellar-weather.set", settings);
std::optional found = co_await drive.load("/cellar-weather.set", memory);
```

Examples: `examples/drive_first.cpp` (one program over both file systems),
`examples/drive_either.cpp` (whichever of the two is on the card),
`examples/drive_choose.cpp` (which of several disks is the program's).

Untrusted input: everything on the medium, file names too; fuzzed by `drive_fuzz` and `drive_exfat_fuzz`.
Footprint gate: `drive_footprint`.

## Files

Header-only.

- `include/vtr/drive/drive.hpp`: `basic_drive`, with the contract of each call.
- `include/vtr/drive/error.hpp`: what a drive refuses, with a text for each.
- `include/vtr/drive/detail/cause.hpp`: why a step failed, whoever said so, and the one
  place that throws it; the names of the files beside.
- `include/vtr/drive/detail/open_impl.hpp`: finding, mounting, repairing, formatting.
- `include/vtr/drive/detail/files_impl.hpp`: the calls on files, and the rule of `keep`.
- `include/vtr/drive/detail/page_memory.hpp`: memory from `alloc::pages`, given back.
- `include/vtr/drive/detail/window.hpp`: the device in the old form that a volume wants,
  as a whole or one partition of it; it remembers the device's last failure.
- `fuzz/drive_seeds.py`: writes the hand-made seeds of `drive_fuzz`; `fuzz/use_disk.hpp`:
  what both fuzz targets do with a disk, and what has to hold.
- `tests/kit.hpp`: the file system of a test. Each is built once for FAT and once for exFAT.

What a file system has to bring is `fat::drive_system` in
`libraries/storage/fat/include/vtr/fat/drive.hpp`, and `exfat::drive_system` beside it.

## Ownership, cancellation, allocation

The drive refers to the device and to the texts in its options, which must outlive it. It
is not movable, and making it asks nothing of the device. One call at a time: a second one
panics, and so does `forget()` during one. A call cannot be canceled; its path, bytes and
memory stay as they are until it returns.

An open drive has memory from `alloc::pages`: the volume's sectors, and 4096 bytes. That
is two pages at blocks of 512 bytes, and nine at 4096; with exFAT it is two more, for its
table of letters. A repair takes two bits for each
cluster while it runs, 488 KB for a card of 32 GB. `erase_and_format()` takes 64 KB if it
can get them, and else works with what it has. The default pool gives the coroutine
frames.

### Errors

- `io_failure`: `no_medium`; the device's failures; the volume's `io` and `writes_lost`.
- `state_conflict`: `nothing_known`, `no_such_partition`, `needs_repair`, `closed`; the
  volume's `not_found`, `exists` and `read_only`.
- `malformed_data`: `lost_table`, `first_copy_damaged`, `changed`; a damaged table or
  volume.
- `out_of_space`: a full volume, and `no_buffer_space` without memory.
- `invalid_argument`: every other code, among them a disk that holds something else.
- What the device's `find_medium()` throws passes through.
- Values: `load()` gives nothing for no such file, `holds()` is false for a disk without
  the file, whatever is on it.
- After a throw of `append()` the file has what it had, and perhaps some or all of the new
  bytes; of `keep()`, the old contents or the new. After a failure of the device the drive
  is closed, whoever opened it. The next call opens it again, finds the volume marked, and
  repairs it when the `.ours` file is there ("Known hazards" has the case that it is not).
- A failure to unmount after a call whose work is safe is not thrown: the program would do
  it twice. The next call finds the volume marked, as above.

## Limits and frames

- One change is tried five times: after a failed flush the volume is mounted again and
  repaired, and the change is made once more.
- The path of a file for `keep()` has at most 1011 bytes, and its name at most 242
  characters of UTF-16, since the file beside it has 13 more.
- More than eight files beside one name are `corrupt`: `keep()` leaves one or two. A
  `keep()` or `append()` that says so has removed eight.
- A table with more partitions than `partition::table<>` holds is `which_partition`.
- On an open drive an `append()` is two writes and two flushes, if the file does not grow
  into a new cluster, and a `keep()` 12 flushes over FAT and 7 over exFAT. FAT takes one
  more for each new name in a part of the directory where no long name was. Opening and
  closing takes two or three more. A medium that is there gets no request to look for it.
- A step that looks up a name takes 7.3 KB of frames with an optimizing Clang (exFAT: 12.4
  KB), and gives them back; what waits around it takes about 1 KB. `tests/frames.json` has
  each coroutine's limit.

## Known hazards

- **A second program with a file of the same name.** The name in `.ours` is all that tells
  whose a card is. Take one that no other program gives a file.
- **A first use that is broken off can ask for `repair()`.** The volume is marked before
  the `.ours` file is on it. A pull, a cut, a failed unmount or a refused frame between
  the two leaves a card that looks like a stranger's: every later write says
  `needs_repair`, until a person says `repair()`. A card that `erase_and_format()` made
  has the file from the start.
- **`erase_and_format()` on a damaged table** erases the whole disk, partitions too, when
  neither copy can be read, or the second one names no two that fit.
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
  directory, the files in it are lost. `kept` holds one value on such a disk.
- **After a cut a PC may show only `<name>.1A2B3C4D.new`**, with all of the bytes, until
  the next `keep()` or `append()` to that file.
- **Somebody who empties the file on a PC**, after such a cut and before the next
  `keep()`, gets the bytes back.
- **`open({.read_only = true})` and then a change** throws the volume's `read_only`.
- **A handle of `volume()` can end during a call.** After a failed flush the volume is
  mounted again. An old `file` then gives `invalid_argument`, and reaches no other file.
- **A device that shut down with a request in flight** may still write to its buffer. The
  drive never uses that memory again, nor gives it back: 8 KB at blocks of 512 bytes, 16
  with exFAT, for each time that the device shuts down, and once more while it stays shut.

## Not supported

Making directories, reading a file in parts and listing files: `volume()` does those.
Waiting until a card comes. Writing a partition table, or repairing one. A disk with two
volumes that both fit, unless `.partition` names one. A device whose buffers have to start
at multiples of more than 4096 bytes (`unsuitable_alignment`). `keep_tails` in the repair
that a drive makes by itself.

## Verification

On `block::memory_device` in a slot that can be emptied and counts requests. The `_exfat`
tests are the same cases over exFAT.

- `drive_test`, `drive_open_exfat_test` (38 cases, six of them over exFAT only): which
  volume is taken, and what is said when none is; when one is repaired; a card that is
  exchanged, or pulled at any request; `holds`, the memory, and the codes.
- `drive_files_test` (24 cases), `drive_files_exfat_test`: the three calls; their writes
  and flushes counted; files beside a name on a stranger's disk; a write or flush that
  fails; a full card; 520 to 840 power cuts in each of two shapes of a torn sector, and a
  second one. The file is the old one or the new one, and has each line of an earlier
  call. (The files are too short to show FAT's hazard above.)
- `drive_step_test` (2 cases), `drive_step_exfat_test`: each call broken off at each frame.
- `drive_refused_test` (4 cases), `drive_refused_exfat_test`: no pages, and none kept.
- `drive_fuzz`: any disk, `drive_exfat_fuzz`: a damaged one. What only reads writes nothing,
  and what `keep` and `append` returned for is there. `drive_frames`: the frames' limits.
- On a card of QEMU's, by hand: `tests/README.md`.
- Mutation specs: `tests/mutations.json`.

## Benchmarks

`drive_bench` measures what a call costs beside the medium: the disk is in memory, and
takes no time. On 2026-12-25, preset linux-clang (Clang 20), a Ryzen 9 5950X (32 threads)
under WSL2, quiet at a load of 1.6 at most, `drive_bench --cpu 6`, the median of three runs:
64 bytes over FAT take 5.85 us to keep and 0.52 us to load on an open drive, 6.90 us and
1.14 us on a closed one. A card's flushes take far longer ("Limits and frames" counts
them).
