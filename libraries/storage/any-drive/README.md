# any-drive

Status: experimental (0.1.0). Decisions 0262 and 0267.

Names: target `vtr::any-drive`, include `<vtr/any_drive/...>`, namespace `vtr`.

One drive for a card, a stick or a disk with FAT or with exFAT, for a program that takes
what somebody puts in. It has the calls of `drive`, looks at each call which of the two is
there, and gives the call to `fat::drive` or `exfat::drive`. It is no file system of its
own. [USAGE.md](USAGE.md) shows it in use.

- The same program for either kind of card, and for the next card, which may be of the
  other kind, also on a drive that is held open.
- Of a disk with one volume of each kind it takes the one that has the program's file.
- A new volume is of the old one's kind; without an old one, FAT up to 32 GB and exFAT
  above.
- Calls of several coroutines take turns.

API: `vtr/any_drive/any_drive.hpp` (`any_drive`, `any_format`, `any_repair`).

```cpp
vtr::any_drive drive(card, clock, {.ours = "/orchard-gate.csv"});
while (co_await drive.changed(stop))
  co_await drive.append("/orchard-gate.csv", "a card was put in\n");
```

Examples: `examples/drive_guests.cpp` (a line on each day's card),
`examples/drive_any.cpp` (a gate that writes, and people who change its cards),
`examples/drive_hold.cpp` (a card that stays open, and goes to a PC meanwhile),
`examples/drive_mixed.cpp` (what is said of each kind of card, repair and erase).

Untrusted input: everything on the medium, file names too; fuzzed by `any_drive_fuzz`.
Footprint gate: `any-drive_footprint`.

## Files

Header-only.

- `include/vtr/any_drive/any_drive.hpp`: `any_drive`, and what it does on top of a drive.
- `include/vtr/any_drive/detail/any_drive_impl.hpp`: how it chooses, and the calls.
- `tests/bay.hpp`: a bay for disks of any size, of which only the written blocks take
  memory.

## Ownership, cancellation, allocation

It refers to the device, to the clock and to the texts in its options, which must outlive
it. It is not movable, and making it asks nothing of the device. It holds one drive of
each kind, of which at most one is open and has memory
([drive](../drive/README.md#ownership-cancellation-allocation)). A look at the disk takes
the memory of an open FAT drive and gives it back. A call cannot be canceled; its path,
bytes and memory stay as they are until it returns. A call waits for those before it, in
their order; `turn(stop)` waits for that and can be canceled. `forget()` during a call
panics, and so does the destructor while a call runs or waits, `changed()` included. The
default pool gives the coroutine frames.

### Errors

Those of [drive](../drive/README.md#errors), with the same guarantees. The look at the
disk throws the device's failures, `no_medium` and `no_buffer_space`; it writes nothing.
`which_partition` also says that one volume of each kind is there, or one beside a
partition that cannot be read, and the program's file is on neither or on both. A disk
with neither kind throws what `fat::drive` says of it. `holds()` is false for it.

## Limits and frames

- A call on a closed drive makes two reads more than the call on `fat::drive` or
  `exfat::drive`, when the volume is on the whole disk: the table, and the first block of
  the volume. On a disk with partitions it is one read for each that could be meant.
- A call on a drive that is held open reads one block, to see whether the card was away.
  Who pays: a program that calls `open()`, over an `sd::card` in a slot without the wire
  that tells of cards. With the wire, and on a USB stick, the call reads nothing for it.
- With one volume of each kind, both are asked for the `.ours` file at each call on a
  closed drive.
- The border between FAT and exFAT for a new volume is 2^35 bytes: of the disk, or of the
  partition that `.partition` names.

## Known hazards

- **On a disk with both, a new file name moves the program.** The volume with the `.ours`
  file is taken. A program that gets another `.ours` writes to the other volume when that
  one has the file, or to none.
- **A code of a volume is of its own file system.** `e.is(fat::error::no_space)` is false
  for a full exFAT card: compare `e.code()`, or catch the kind.
- The hazards of [drive](../drive/README.md#known-hazards) hold for the volume that is
  taken: a power cut during an `append()` can cost FAT lines that were safe, and leave
  exFAT with bytes that are not the file's. So does what `erase_and_format()` takes: a
  disk out of a Windows computer too, and what a Raspberry Pi's card starts from.

## Not supported

`volume()`: a program that needs the volume itself takes the drive of its file system.
Options of the format other than the label. NTFS, ext4 and other file systems: they are
named, not written. A device without a card detect in `changed()` (it does not compile).
Telling a card that is exchanged in a USB reader: only a reader that is plugged in is
told.

## Verification

- `any_drive_reader_test` (2 cases): a card that is exchanged in a simulated USB reader,
  which says so, says only that it was reset, or whose answer is lost.
- `any_drive_away_test` (11 cases): the simulated SD card, in a slot with the wire,
  without it, and with one that is tied to ground, goes to a PC between two calls and at
  each command of a call, and comes back with the PC's files: they stay, and each line
  that a call said was safe is there. The same for the user of `fat::drive`'s `volume()`.
- `any_drive_test` (33 cases): every call on both kinds, open and closed, on the whole
  disk and in a partition; one volume of each kind, and two of one; a disk with neither;
  the next card of the other kind, told and not told; a device that fails at each request;
  repair; a first block that cannot be read; what is erased, and what is refused or
  stopped; the kind of a new volume at its borders; dates; turns; the reads counted.
- What the calls do on one volume, and their power cuts: `drive`'s tests, on the same
  code.
- `any_drive_fuzz`: a sound disk of each kind, or with both, whose table and first blocks
  are damaged. What only reads writes nothing; two calls choose the same volume.
- Mutation specs: `tests/mutations.json`.

## Benchmarks

`any_drive_bench` measures what the look costs beside the medium: the disk is in memory,
and takes no time. On 2026-12-27, preset linux-clang (Clang 20), a Ryzen 9 5950X (32
threads) under WSL2, quiet at a load of 1.5 at most, `any_drive_bench --cpu 6`, the median
of five runs: 64 bytes over FAT take 0.58 us to load on an open drive and 1.64 us on a
closed one, where `fat::drive` takes 0.53 us and 1.19 us.
