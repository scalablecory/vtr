# kept

Status: experimental (0.1.0). Decision 0245.

Names: target `vtr::kept`, include `<vtr/kept/...>`, namespace `vtr::kept`.

One value that a program keeps on a disk or in raw flash: its settings, a score, a
counter. After a power cut the old value or the new one is there, and nothing of anybody
else's is written over. It is no file system and no store of many keys.
[USAGE.md](USAGE.md) shows it in use.

- The same three calls on every `io::block_device` and every `flash::device`.
- The place knows its program by name; anything else in it is refused, until a person says
  that it may go.
- A changed type is a new version, which reads the older one before it replaces it.
- Two copies take turns. What a power cut can still lose in flash is stated and swept.

API: `vtr/kept/value.hpp` (`value`, `kept_value`, `on_blocks`, `in_flash`),
`vtr/kept/error.hpp` (`error`, `describe`).

```cpp
auto kept = vtr::kept::value<settings>(chip, {.name = "thermostat"});
settings now = co_await kept.load_or(settings{});
now.celsius = 19;
co_await kept.save(now);
```

Untrusted input: the bytes of the place on the medium; fuzzed by `kept_fuzz`.
Footprint gate: `kept_footprint`.

## Files

Header-only.

- `include/vtr/kept/value.hpp`: `value()`, the object with `load`, `save` and `claim`, and
  where a value is kept.
- `include/vtr/kept/error.hpp`: the errors and their texts.
- `include/vtr/kept/detail/format.hpp`: the bytes on the medium, read and written.
- `include/vtr/kept/detail/medium.hpp`: blocks and flash, each as two areas.
- `include/vtr/kept/detail/place.hpp`: the protocol: what a place holds, and the order of
  the writes.
- `tests/kept_search.py`: the exhaustive search over the rule in flash.
- `fuzz/kept_seeds.py`: writes the seeds of `kept_fuzz`.

### On the medium

This is the whole format, number 2. Media hold it, so it does not change; a place of
another format, number 1 among them, is answered with `other_version`. Each format keeps
bytes 0 to 15, those of the name, and the rule for the checksum, so that a broken copy of
one does not pass for another one. All numbers are little-endian. A sector here is 4096
bytes, or a block when that is larger. A place has two areas, one behind the other:

- on blocks, from block `at` on, each `room` bytes, rounded up to whole sectors, and a
  sector more. `at` is at a multiple of 4096 bytes. A sector is the most that a cut
  damages, so a copy and a mark never share one;
- in flash, from unit `at` on, one erase unit each.

Each area begins with a copy:

| Bytes | |
|---|---|
| 0 to 6 | `vtrkept` in ASCII |
| 7 | the format, 2 |
| 8 to 11 | CRC-32 (that of zlib) of byte 7, then of bytes 12 to 63, then of the value |
| 12 to 15 | the size of the value, in bytes; 0 for a place that was claimed |
| 16 to 23 | the rank, 1 to 2^62; the higher one is in force |
| 24 to 27 | the version |
| 28 to 31 | 0: a value; 1: claimed, and nothing saved yet |
| 32 to 63 | the name, zeros behind it |
| 64 on | the value, as it is in memory: a machine with another byte order reads another value |

The rest of its last block is zeros, and in flash, of its last program unit, ones. Behind
the copy stand its marks. On blocks there is one, at the start of the area's last sector,
with zeros up to the end of its block. In flash the first one begins at the next multiple
of `page` (256 unless told otherwise, at least 32, rounded up to whole program units), and
each other one as much further on. There are as many places as the erase unit has, up to
15. A mark:

| Bytes | |
|---|---|
| 0 to 6 | `vtrmark` in ASCII |
| 7 | the format, 2 |
| 8 to 11 | CRC-32 of bytes 12 to 31 |
| 12 to 15 | the CRC-32 of the copy that it belongs to |
| 16 to 23 | a rank |
| 24 to 31 | zeros |

A mark is written once its copy is there to stay: on blocks after a flush. The first copy
has rank 3, and a new one has the rank in force and 3, or that of a higher mark in its own
area and 3. On blocks the mark has the rank of
its copy, and the copy with the higher rank is in force, with its mark or without. In
flash a copy counts only with a mark, and its rank is the highest one of its marks; the
two that confirm it have its rank and 2, and 2 more.

### What a broken save leaves

- **On blocks**: the old value or the new one, however many broken saves there are. A new
  copy goes over the older one only when the newer one's mark was seen, or this object
  wrote both. Without that mark the newer copy is of a save that never returned, and the
  next copy goes over it. When only one copy is whole, the next one goes beside it. The
  sweep breaks one to three saves in a row, 41,148 times, and none loses a value: by a cut
  in the copy, in the mark or later, by a failed flush that loses what it covered, and by
  a program that is killed between two steps, with and without a new start.
- **A copy that cannot be read** counts as one that is not whole. Most disks answer so for
  a sector that a cut has torn, and the sweep has such disks, with sectors of 512 bytes
  and of 4096. `load()` gives the other copy, which is then the right one, and the next
  save writes over what cannot be read. It is read twice before it is given up, and only
  `io_failure` with the code `io_failure` counts: a device that is gone, late or canceled
  throws, and nothing is decided from it. When nothing whole is beside it, each call
  throws and nothing is written until `claim()`.
- **What is left**: the copy of a finished save can go bad later, by itself. `load()` then
  gives the value before it, and `may_be_older()` is true. The marks behind the bad copy
  tell this from a cut, for which it stays false: one that ranks above the copy in force
  is of a finished save. In flash they are looked for all over the erase unit, since the
  size in a bad copy may be wrong. When a mark cannot be read either, and for an
  unreadable copy in flash, it is true to be safe. The sweep in flash gave no false alarm,
  but where reads fail. On a disk that cannot read a torn sector two cuts in a row can
  give one: the first in the mark, the second in the copy. A second loss says nothing: the
  marks of a finished save go bad with its copy, or alone, and the next save is then cut.
- **In flash, no three broken saves in a row lose a value; four can.** This holds for a
  model of the cells and not for a chip: a cell whose write or erase was cut shows at each
  start ones, noise or anything that was written to it since the last whole erase, and
  keeps that until the next start. No real chip has been cut yet. A save that returns
  starts the count again.
  The sweep also has a part that fails some reads of such cells: a mark that cannot be
  read is a broken one, as if it read as noise.
- `tests/kept_search.py` tries every order of cuts in that model. With two in a row, and
  with three, it ends by itself: no number of starts loses a value. For three that takes
  98 s (16,770 states, `--starts 30`), so ctest runs five starts of it.
- What was tried first and loses: one confirming mark (178 of 230,400 runs of three cuts);
  a save that only confirms a value which is in force already (two cuts, `--skip-same`: a
  mark of a broken save that did not show comes back above it); places for seven marks
  (three cuts); marks that share a page, on a chip whose cut damages all of it (200 of
  1,000 single cuts). On blocks: writing the copy in force again, byte for byte, to be
  sure of it (26 of 1,080 single troubles, on a disk whose torn sectors cannot be read:
  the cut in that write takes the only good copy).

## Ownership, cancellation, allocation

The object refers to the device, which must outlive it. It must outlive its calls, which
refer to it. It is not movable, and making it reads nothing. One call at a time: a second
one panics. Each call takes one run from `alloc::pages`, 4096 bytes or what the value
needs, and gives it back when it ends; the default pool gives the coroutine frames. There
is no cancellation token. A call that is destroyed while it waits leaves what a power cut
would, and its memory comes back when the device lets go of it.

### Errors
- All: `invalid_argument` (`no_room`; `not_aligned` on blocks; `small_page` in flash);
  `out_of_space` (`no_buffer_space`) without memory; `state_conflict` (`foreign`,
  `other_version`); `malformed_data` (`damaged`) when both copies are there and neither is
  whole; `io_failure` (`io_failure`) when one cannot be read and the other is not whole;
  and what the device throws. What the device returns as a value (`canceled`,
  `no_buffer_space`) is thrown here too. `claim()` throws none of those about the content,
  and writes over what cannot be read.
- `save()` in flash throws `io_failure` when the chip said that it had written, and
  reading shows otherwise.
- Values: no value for a place that was never saved to.
- After a throw nothing was written for `kept`'s own errors, and the same call fails
  again. After another one the old value is in force or the new one, and the same call can
  be made again. In flash each such failure of a save counts as a broken one.

## Limits and frames

- A name has 1 to 32 bytes. A value has at most `room` - 64 bytes on blocks: 4032 without
  another `room`. In flash the copy and nine marks fit in an erase unit: 1728 bytes in one
  of 4096 with pages of 256, and 3744 with pages of 32.
- On blocks a place without another `room` is 32 blocks of 512 bytes, or 4 of 4096.
- A load reads both copies, and in flash the up to 15 mark places of each; then the copy
  in force once more, so that a device that went away in between is a failure. For a
  copy that is not whole it also reads the mark on blocks, and in flash the whole unit: a
  unit still blank after the first save, or one that a cut left, costs that in each load.
- A save on blocks is two writes and two flushes, the copy and its mark, after three
  reads; the first one after a start or a failure reads a mark more. In flash a save is
  one erase, the copy and a mark; the first one, two marks more.
- **A device that wakes, saves and sleeps** makes a first save each time: four short
  programs in place of two, about 46.6 ms in place of 45.8 with the times that
  `memory_device` assumes (0.4 ms for a program, 45 ms for an erase). The wear is the
  erase, one for each save, half of them on each unit. The first save after a start erases
  even when the value has not changed, so such a device compares with what it loaded, and
  saves only what is new.
- Frames of a save in `kept_first`: Clang puts most of them in one of 3432 bytes; GCC's
  largest is 368 bytes, and up to six are alive at once beside the device's.

## Known hazards

- **The very first save is not protected.** When the power goes in it, or in a `claim()`,
  the place can read as somebody else's: nothing on the medium tells it from that. It
  takes another `claim()`, so save once where the device is made.
- **One damaged copy is no failure.** `load()` then gives the value of the other one,
  which can be older, or none when there was only one. `may_be_older()` says it, unless all
  marks of the copy went bad too: then it looks like a save that was cut.
- **A cached read can hide a disk that is gone.** `load()` gives an older value only after
  it has read that one twice. Where the system answers the second read from its memory, as
  Linux does for a file that is not opened `direct`, a disk that went away in between is
  not noticed.
- **Two places that overlap.** A neighbour's whole copy in one of the two areas is
  `foreign`, and on blocks also one where this place has a mark. In flash a neighbour
  whose second unit is still blank is not seen, and one of the two is refused later. Data
  without a `kept` head beside a copy of ours pass for a save that was cut, and are
  written over. Two objects for one place write over each other.
- **A smaller `page` than the chip's.** On a chip whose cut damages the whole page, one
  cut can then lose the value. It is refused (`small_page`) where the device says its page
  (`flash::geometry::page`), as `spi_nor::device` does. Leave it at 256 when in doubt.
- **A slice that does not begin at a multiple of 4096 bytes.** `at` counts from its start,
  so `not_aligned` cannot see it. A cut can then damage a copy and a mark together.
- **`page`, `room` and `at` can never change.** They say where the bytes are.
- **Two members that change places are not seen**, nor a number that means something else
  now, as long as the size is the same. Change the version by hand.
- **The medium can lie.** The CRC-32 finds accidents. Somebody who writes to the medium
  can write a value with the right one. Check what a wrong number would harm.
- **A card may damage sectors beside the one that it was writing** when the power goes.
  The two copies are 8192 bytes apart, and no more is done about it.
- **A disk that says yes to a flush and does nothing.** After a power cut `load()` can
  give an older value, or none, or refuse the place, and `may_be_older()` need not say so.
  It never gives a value that nobody saved.

## Not supported

Many keys, a log, wear levelling over more than two units, a value larger than a flash
erase unit, and a type with pointers.

## Verification

- `kept_test` (53 cases): whose a place is, with `claim()`; places that overlap; versions
  and sizes; damage; copies and marks that cannot be read; a device that fails, lies,
  misreads or goes away; the largest value; pieces; that nothing else is touched. Its
  format cases hold the bytes above, with checksums from zlib.
- `kept_power_test` (7 cases): the sweeps of "What a broken save leaves", on blocks with
  torn sectors that read as a mixture and as a failure, and with a flush that lies, in
  flash with program units of 1, 16 and 256 bytes and cells that settle at a start; a
  quarter of the runs without optimization or with ASan, and fewer under an emulator
  (linux-aarch64), with each step cut still.
- `kept_search_two`, `kept_search_three`, `kept_search_skip_same`: the search; the last
  one has to lose.
- `kept_refused_test`: no memory for a call.
- `kept_fuzz`: any bytes in the place. What is refused stays as it was, and `claim()` and
  a save work after everything.
- Mutation specs: `tests/mutations.json`, each killed by the test it names.

## Benchmarks

`kept_bench` measures what `kept` costs beside the medium: the devices are in memory, and
take no time. On 2026-12-25, preset linux-clang (Clang 20), a Ryzen 9 5950X (32 threads)
under WSL2, quiet at a load of 1.6 at most, `kept_bench --cpu 6`, the median of three runs:
0.75 us to load 64 bytes from blocks, 1.13 us to save them; 2.73 us and 4.26 us in flash.
