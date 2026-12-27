# block: a disk whose power fails when a test says so

Your program writes something that must survive a power cut. You test it: start it, kill
it, look at the file. It is always there. We did that 200 times with a program that never
flushes, and lost nothing, because the system still has the bytes when a program dies. A
power cut takes them away. This library is a disk in memory that has a write cache, as
real disks do, and loses it at each write of your program in turn. The code under test
also runs on a file, a card or a drive, since all of them are the same `io::block_device`,
and it writes to any of them in one line.

This is for code that writes to a disk itself, in blocks. If you only want to keep
something, there is less to write: [kept](../kept/USAGE.md) keeps one value in a line, and
[drive](../drive/README.md) reads and writes files on a card. On a PC, `fsync` and
`rename` are what a program needs that writes files (and an `fsync` of the directory), or
a database such as SQLite. This library cannot test those. You could write such a disk
yourself, as an array and a list of writes. This one also tears blocks, and passes the
same tests as our real drives.

## A first program

An installer writes a new system over the old one. A computer starts from a disk whose
first block says that it can. If the power fails, it must not find such a block with half
of a system behind it. This program tries that at each write, with flushes and without:

<!-- example: examples/block_first.cpp -->
```cpp
// A program writes a new system over the old one on a disk. The power goes at each point of that, a
// hundred times each, and once more right after its end. Then we look at what the computer would
// start from.
#include "write_image.hpp"

#include <cstdio>
#include <vtr/block/at_every_cut.hpp>

using bytes = std::span<const std::byte>;

// Right is the old system, the new one, or none that starts. After the program's end it is the new
// one.
vtr::task<bool> is_right(vtr::io::block_device auto& disk, bytes old_one, bytes new_one,
                         bool was_done) {
  const std::uint64_t is_old = co_await same_blocks(disk, old_one);
  const std::uint64_t is_new = co_await same_blocks(disk, new_one);
  if (was_done)
    co_return is_new == 8;
  co_return (is_old == 0 || is_old == 8) && (is_new == 0 || is_new == 8);
}

void try_it(const char* name, flushes how) {
  const std::vector<std::byte> old_one(8 * 512, std::byte{0x17}), new_one(8 * 512, std::byte{0x42});
  const auto tried = vtr::block::at_every_cut(
      old_one, [&](auto& disk) { return write_image(disk, new_one, how); },
      [&](auto& disk, bool was_done) { return is_right(disk, old_one, new_one, was_done); });
  std::printf("%-14s %llu power cuts, and the disk was wrong after %llu of them\n", name,
              static_cast<unsigned long long>(tried.cuts),
              static_cast<unsigned long long>(tried.wrong));
}

int main() {
  try_it("with flush", flushes::yes);
  try_it("without flush", flushes::no);
}
```

The code under test is in `write_image.hpp`, beside it, and does not know what kind of
disk it writes to:

<!-- example: examples/write_image.hpp -->
```cpp
// Writes the image of a system to a disk, and compares it afterwards. Nothing here knows what kind
// of disk it is.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>
#include <vtr/block/read_write.hpp>

enum class flushes { yes, no };

// A computer starts from a disk whose first block says so, and must not find half of a system
// behind it. So that block is emptied before the others change, and written when they are safe.
// When this returns, the power may go.
vtr::task<void> write_image(vtr::io::block_device auto& disk, std::span<const std::byte> image,
                            flushes how = flushes::yes) {
  namespace block = vtr::block;
  const vtr::io::block_geometry shape = disk.geometry();
  const std::size_t size = shape.block_size;
  if (image.empty() || image.size() % size != 0 || image.size() / size > shape.block_count)
    throw std::length_error("the image has no whole number of blocks, or more than the disk");
  const std::vector<std::byte> nothing(size);

  co_await block::write(disk, 0, nothing);
  if (how == flushes::yes)
    co_await block::flush(disk); // what was written before is safe when this returns
  co_await block::write(disk, 1, image.subspan(size));
  if (how == flushes::yes)
    co_await block::flush(disk);
  co_await block::write(disk, 0, image.first(size));
  if (how == flushes::yes)
    co_await block::flush(disk);
}

// How many blocks of the disk are as in `bytes`, from the first one until one that is not.
vtr::task<std::uint64_t> same_blocks(vtr::io::block_device auto& disk,
                                     std::span<const std::byte> bytes) {
  const std::size_t size = disk.geometry().block_size;
  std::vector<std::byte> now(bytes.size());
  co_await vtr::block::read(disk, 0, now);
  const auto differs = std::ranges::mismatch(now, bytes).in1 - now.begin();
  co_return static_cast<std::uint64_t>(differs) / size;
}
```

Together they print:

<!-- output: examples/block_first.out -->
```text
with flush     400 power cuts, and the disk was wrong after 0 of them
without flush  400 power cuts, and the disk was wrong after 155 of them
```

`at_every_cut` takes what the disk holds at first, your program, and a function that looks
at the disk when the power is back and says whether it is right. It runs the program once
and counts its writes: three here. Then it cuts the power within each of them, and once
more right after the program's end, a hundred times each with other damage: 400 cuts.
`was_done` is true for the last hundred. There, all that your program promises has to be
on the disk.

Your program throws when it fails, and does the same each time that it runs: one that
remembers its last run and then writes less gets a `no` from `ok()`.

Without the flushes the disk still said "written" each time, and that is all it had
promised.

**Written is not safe; flushed is.** Until a `flush` returns, a disk may keep a write,
lose it, or write half of it, and in another order than yours. So the order of your writes
means nothing without a flush between them.

After a cut with flushes the disk has the old system, the new one, or none that starts.
Then the installer has to run again. If the old one must go on working until the new one
is there, write the new one to another place, flush, and change last what points to it. A
value of [kept](../kept/USAGE.md) can be what points: it is the old one or the new one
after a cut, never a half. One thing is easy to miss: after a cut within its `save`, a
start can read the new value and the next start the old one. So an installer first saves
once more what it has read, and only then writes over the other place.

Link `vtr::block`. `at_every_cut` and the disk in memory are for tests on a PC;
`block::write`, `read` and `flush` run everywhere.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Use the same code on a file, and on a part of a disk

Here the image goes into a disk image, from a block on that the user names.
`block::slice_of` makes that part a disk of its own:

<!-- example: examples/block_file.cpp#part -->
```cpp
auto file = vtr::uring::block_file::open(ring, argv[1]);
if (file.is_device()) {
  std::puts("this is a real disk");
  return 1;
}
const std::uint64_t count = image.size() / file.geometry().block_size;
auto part = vtr::block::slice_of(file, first, count); // its block 0 is the file's `first`
return vtr::exec::run(loop, install(part, image), ring);
```

<!-- output: examples/block_file.out -->
```text
$ block_file disk.img 2045 system.img
disk.img: out of range
$ block_file disk.img 100 odd.img
not written: the image has no whole number of blocks, or more than the disk
$ block_file nowhere.img 100 system.img
nowhere.img: I/O failure
$ block_file disk.img 100 sytsem.img
sytsem.img: cannot be read, or is empty
changed by that: False
$ block_file disk.img 100 system.img
written, and 4 blocks are right
blocks of disk.img that changed: 100 101 102 103
```

`install` calls `write_image` and `same_blocks` from above, unchanged. They count their
blocks from 0, and a request that leaves the slice is refused with `invalid argument`. So
a mistake in them cannot reach the rest of the disk. `out of range` came from `slice_of`:
the image would have ended behind the disk.

**A slice does not know what was in its blocks.** Give the program a photo, and it writes
into the middle of the picture. Here a person has named the place. A program that chooses
one by itself has to find out first whether it is free: `kept` does that for its own.
This one also refuses a real disk. Where the place is a partition,
[partition](../partition/USAGE.md) finds it by its name and gives you the slice.

The disk must outlive the slice.

`uring::block_file` works on Linux. On other hardware the disk is
[virtio](../../../hal/virtio/README.md)'s, [nvme](../../../hal/nvme/README.md)'s or [an SD
card](../sd/USAGE.md).

### Code that runs on any disk

`write_image.hpp` asks the disk for its block size, as every such code must: many drives
have blocks of 4096 bytes, and a write is a whole number of them.

Everything else that a disk wants is seen to by `block::write` and `block::read`: how much
it takes at once, at which addresses, and who owns the memory. **The disk never gets your
bytes, but a copy.** They have to stay until the call returns, and a task may be destroyed
while it waits.

That is what the line costs: a copy of all bytes, and up to 64 KiB of memory while it runs
(as much as you write, or less when memory is short). In numbers, for 64 KiB on the disk in
memory, by Clang: 13,400 instructions, and 6,800 without the copy. For 4 KiB it is 1,800
against 1,100. For a card or a USB stick that is nothing. It also sends one request at a
time, and a fast NVMe drive could do dozens. When that matters to you, or when you have no
memory to spare, take the layer below:

- `disk.write_blocks(block, lease)` takes the memory itself, as a `vtr::lease`, and the
  disk uses it until the request is done. Then you have to know what the disk wants:
  `geometry()` says how many blocks one request may have (`max_transfer_blocks`), and at
  which multiple a buffer must start (`buffer_alignment`). A lease that borrows your bytes
  is only right when nobody destroys the task before the answer.
- The answer has a `status`, and many tasks may ask at the same time. A disk whose queue is
  full says `no_buffer_space` there.
- [async-io](../../io/async-io/README.md) has the contract.

**What was asked at the same time has no order.** Where one write must be safe before
another, wait for the first, then flush, wait for that, and only then ask for the second.
A flush covers only the writes that were done when you asked for it. This disk takes that
literally too: a write that was still on its way may be gone after the next power cut.

## When it goes wrong

Every failure is thrown, as a `vtr::failure` with a text. Your code sees this (`look` and
`save` call the functions above, and print what they catch):

<!-- example: examples/block_trouble.cpp#faults -->
```cpp
vtr::block::simulated_disk disk({.blocks = 16});
run(disk, save(disk, image));
disk.fail_next(1); // the next request, whatever it is
run(disk, look(disk, image));
run(disk, look(disk, image));

disk.fail_writes(5, 1); // from block 5 on, one block
run(disk, save(disk, image));
disk.fail_writes(0, 0); // none
run(disk, look(disk, image));
run(disk, save(disk, image));

disk.flip_bit(3, 35); // in block 3
run(disk, look(disk, image));

disk.stall = true;
run(disk, look(disk, image));
std::puts("(no answer)");
disk.stall = false;
while (disk.poll()) {
}

vtr::block::simulated_disk locked({.blocks = 16, .how = {.read_only = true}});
run(locked, save(locked, image));
```

<!-- output: examples/block_trouble.out -->
```text
written
cannot look: I/O failure
all as it should be
not written: I/O failure
block 0 is not as it should be
written
block 3 is not as it should be
(no answer)
block 3 is not as it should be
not written: read-only
```

- **`I/O failure`**: a block that cannot be read or written, or no power.
- **A changed bit** is no failure: the disk does not know. The program finds it only
  because it still has the image. If yours does not, give your data a checksum.
- **No answer** at all: `stall` stops the disk, and the task waits. No request has a time
  limit, neither here nor on a file, a virtio disk or an NVMe drive. If you need one, your
  program must have it. The SD card's driver has one.
- **`read-only`** for a disk that is locked (the last line, from another disk).
- **`invalid argument`** for a block that is not there, or bytes that are no whole number
  of blocks.
- **`no buffer space`** when there is no memory for one block, or a real disk's queue is
  full. Do not try again without end.

**An exception that leaves the task of `exec::run` or `start_detached` ends the program.**

After a failed write, the block may be old, new or half of each. After a failed flush, the
same is true of every write since the last good one.

**After a failed flush, anything that you read may be gone**, until the disk is opened
anew or loses its power. Linux reports a failure once. The next flush may succeed though
the lost blocks never reached the disk, and reading still shows them. So a second `flush`
proves nothing, and neither does `same_blocks`. Write all of it again, as a second call of
`write_image` does. The simulated disk loses blocks in the same way:
[`block_image_test.cpp`](tests/block_image_test.cpp) lets a flush fail, tries both, and
cuts the power.

## Testing your program

`return tried.ok() ? 0 : 1;` makes a test of the first program. `ok()` is also false when
your program wrote nothing at all. When a cut was wrong, `first_wrong` says which: give
`first_wrong.at_write` and `.damage` to `disk.cut_power_after_writes` on a disk of your
own, and you have it again in a debugger. (With `at_write` 0 it was the cut after the end:
`disk.power_cut(damage)`.)

What happens to the writes that were not flushed is drawn at random, the same in each run.
Each is kept, lost or torn, in any order, and the first try of each cut loses all of them.
With many writes between two flushes, a hundred tries see few of the arrangements. Say
`{.tries = 1000}` as the last argument.

A few things it does not do by itself. `block::simulated_disk disk({.blocks = 16});` has
them for a test of your own:

- **Let the program run on after a crash.** When a program dies and the disk keeps its
  power, what was not flushed is still in the cache, and the next start reads it as if it
  were safe. Stop your program before one of its flushes, start it again, and then cut
  the power.
- **Cut twice.** What a program does after a power cut is code too, and the power can fail
  there. Call `at_every_cut` within `look`, with what the disk then shows:
  `disk.visible()`.
- **Let a request fail** without a cut: `fail_next`, `fail_writes` and `fail_reads`, as
  above.

Many real disks cannot read a sector that a cut tore until it is written again. The last
argument `{.unreadable_sector = 1}` makes this one do the same: then `look` has to catch
the `vtr::io_failure`, as your program has to at its next start. Such a sector often has
4096 bytes, and a disk whose blocks have 512 loses eight of them together, also those that
your program did not write. `{.unreadable_sector = 8}` tries that. A log that puts a small
record behind the last one can lose seven old ones: give what you add a sector of its own.

This disk takes any number of requests at once, and never flushes by itself, which would
hide a flush that you forgot. For a target without `std::vector`, `block::memory_device`
is the same disk in memory that you give it.

A driver of your own is tested by the suite that all of ours pass,
`vtr/io/testing/block_contract.hpp` in [async-io](../../io/async-io/README.md).

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The disk with its faults carries the tests of two file systems, and found losses in both.
Two things it does not do. It takes no time, so a program that is too slow for a disk is
not found out: try that on the real one. And `block::write` sends one request at a time;
more is for the layer below.
