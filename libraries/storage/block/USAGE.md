# block: a disk whose power fails when a test says so

Your program writes something that must survive a power cut. You test it: start it, kill
it, look at the file. It is always there. We did that 200 times with a program that never
flushes, and lost nothing, because the system still has the bytes when a program dies. A
power cut takes them away. This library is a disk in memory that has a write cache, as
real disks do, and loses it at the write that you name. The code under test also runs on a
file, a card or a drive, since all of them are the same `io::block_device`.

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
of a system behind it. This program cuts the power at each write, with a hundred kinds of
damage each, and once right after "done". It does it all with flushes, and then without:

<!-- example: examples/block_first.cpp -->
```cpp
// A program writes a new system over the old one on a disk, and says "done". The power goes at
// each point of that, a hundred times each. Then we look at what the computer would start from.
#include "write_image.hpp"

#include <cstdio>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>

using disk_type = vtr::block::memory_device<>;

// Whether it came to its end.
vtr::task<bool> write(disk_type& disk, std::span<std::byte> image, flushes how) {
  try {
    co_await write_image(disk, image, how);
    co_return true;
  } catch (const vtr::io_failure&) { // the power is off
  }
  co_return false;
}

void try_it(const char* name, flushes how) {
  const std::vector<std::byte> old_one(8 * 512, std::byte{0x17});
  std::vector<std::byte> new_one(8 * 512, std::byte{0x42});
  int cuts = 0, half = 0, said = 0, gone = 0;
  for (unsigned seed = 0; seed < 100; ++seed)
    for (unsigned number = 1; number <= 10; ++number, ++cuts) { // it writes 9 times
      std::vector<std::byte> media = old_one, cache(8 * 512), log(16 * 512);
      disk_type disk({}, media, cache, log); // 8 blocks, and a write cache as disks have
      disk.cut_power_after_writes(number, {.seed = seed * 10 + number});
      const bool done = vtr::exec::run(write(disk, new_one, how), disk);
      if (done)
        disk.power_cut({.seed = seed}); // right after it said "done"
      disk.power_on();
      // From the first block on, so many blocks are the old system's, or the new one's.
      const std::uint64_t is_old = vtr::exec::run(same_blocks(disk, 0, old_one), disk);
      const std::uint64_t is_new = vtr::exec::run(same_blocks(disk, 0, new_one), disk);
      half += (is_old != 0 && is_old != 8) || (is_new != 0 && is_new != 8);
      said += done;
      gone += done && is_new != 8;
    }
  std::printf("%-14s %d power cuts; it starts, and half of it is missing: %3d\n"
              "               it said \"done\" %d times, and was not: %3d\n",
              name, cuts, half, said, gone);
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
// Writes the image of a system to a disk, block by block, and compares it afterwards. Nothing here
// knows what kind of disk it is.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>

template <vtr::io::block_device Disk>
vtr::task<void> put(Disk& disk, std::uint64_t block, std::span<std::byte> bytes) {
  vtr::lease data = vtr::lease::borrow(bytes);
  data.commit(static_cast<std::uint32_t>(bytes.size()));
  const auto written = co_await disk.write_blocks(block, std::move(data));
  written.status.value();
}

enum class flushes { yes, no };

// What was written before is safe when this returns.
template <vtr::io::block_device Disk>
vtr::task<void> make_safe(Disk& disk, flushes how) {
  if (how == flushes::no)
    co_return;
  const auto safe = co_await disk.flush();
  safe.value();
}

// A computer starts from a disk whose first block says so, and must not find half of a system
// behind it. So that block is emptied before the others change, and written when they are safe.
// When this returns, the power may go.
template <vtr::io::block_device Disk>
vtr::task<void> write_image(Disk& disk, std::span<std::byte> image, flushes how = flushes::yes) {
  const vtr::io::block_geometry shape = disk.geometry();
  const std::uint32_t size = shape.block_size;
  if (image.empty() || image.size() % size != 0 || image.size() / size > shape.block_count)
    throw std::length_error("the image has no whole number of blocks, or more than the disk");
  std::vector<std::byte> nothing(size);
  co_await put(disk, 0, nothing);
  co_await make_safe(disk, how);
  for (std::uint64_t block = 1; block < image.size() / size; ++block)
    co_await put(disk, block, image.subspan(block * size, size));
  co_await make_safe(disk, how);
  co_await put(disk, 0, image.first(size));
  co_await make_safe(disk, how);
}

// How many blocks from `block` on are as in `bytes`, until the first that is not.
template <vtr::io::block_device Disk>
vtr::task<std::uint64_t> same_blocks(Disk& disk, std::uint64_t block,
                                     std::span<const std::byte> bytes) {
  const std::uint32_t size = disk.geometry().block_size;
  std::vector<std::byte> memory(size);
  std::uint64_t same = 0;
  for (; same < bytes.size() / size; ++same) {
    const auto read = co_await disk.read_blocks(block + same, 1, vtr::lease::borrow(memory));
    read.status.value();
    if (!std::ranges::equal(memory, bytes.subspan(same * size, size)))
      break;
  }
  co_return same;
}
```

Together they print:

<!-- output: examples/block_first.out -->
```text
with flush     1000 power cuts; it starts, and half of it is missing:   0
               it said "done" 100 times, and was not:   0
without flush  1000 power cuts; it starts, and half of it is missing: 404
               it said "done" 100 times, and was not: 100
```

Without the flushes the disk still said "written" each time, and that is all it had
promised. No image was whole after "done", and many disks would have started into half of
a system.

**Written is not safe; flushed is.** Until a `flush` returns, a disk may keep a write,
lose it, or write half of it, and in another order than yours. So the order of your writes
means nothing without a flush between them.

After a cut with flushes the disk has the old system, the new one, or none that starts.
Then the installer has to run again. If the old one must go on working until the new one
is there, write the new one to another place, and change last what points to it.

The three pieces of memory belong to you and must outlive the disk: what is on it, its
cache, and a log of what was not flushed. The first two have the size of the disk. **Make
the log larger than all that a run writes between two flushes.** When it is full, or holds
64 writes, the disk makes all of it safe by itself, and a missing flush stays hidden.

`vtr::exec::run(task, disk)` lets the disk answer until the task is done. Link
`vtr::block` and `vtr::executor`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Use the same code on a file, and on a part of a disk

Here the image goes into a disk image, from a block on that the user names.
`block::slice` makes that part a disk of its own:

<!-- example: examples/block_file.cpp#part -->
```cpp
auto file = vtr::uring::block_file::open(ring, argv[1]);
const std::uint64_t blocks = file.geometry().block_count;
const std::uint64_t count = image.size() / file.geometry().block_size;
if (file.is_device() || first > blocks || count > blocks - first || count == 0) {
  std::puts("the image does not fit there, or this is a real disk");
  return 1;
}
vtr::block::slice part(file, first, count); // its block 0 is the file's `first`
return vtr::exec::run(loop, install(part, image), ring);
```

<!-- output: examples/block_file.out -->
```text
$ block_file disk.img 2045 system.img
the image does not fit there, or this is a real disk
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
blocks from 0, and a request that leaves the slice is refused with `invalid_argument`. So
a mistake in them cannot reach the rest of the disk.

**A slice does not know what was in its blocks.** Give the program a photo, and it writes
into the middle of the picture. Here a person has named the place. A program that chooses
one by itself has to find out first whether it is free: `kept` does that for its own.
This one also refuses a real disk. Where the slice comes from a partition table,
[partition](../partition/USAGE.md) finds it.

The slice has to fit: `first` plus `count` past the end of the disk is a panic, not an
error, so compare with `geometry()` first, as above. The disk must outlive the slice.

`uring::block_file` works on Linux. On other hardware the disk is
[virtio](../../../hal/virtio/README.md)'s, [nvme](../../../hal/nvme/README.md)'s or [an SD
card](../sd/USAGE.md).

### Code that runs on any disk

`write_image.hpp` asks the disk for its block size, as every such code must: many drives
have blocks of 4096 bytes. `geometry()` also says how many blocks one request may have
(`max_transfer_blocks`), and at which multiple a buffer must start (`buffer_alignment`). A
`std::vector` starts at a multiple of 16 on a PC. That is enough for every disk of the
[contract](../../io/async-io/README.md) that asks for no more, and too little for one that
wants 512, as a file opened with `O_DIRECT` does.

A write takes its buffer as a `vtr::lease`: `borrow` names the memory, and `commit` says
how many of its bytes are filled. The memory stays yours, and the disk uses it until the
request is done. Do not destroy a task while it waits for the disk: the disk may still use
its memory. For a file, the memory would have to live as long as the ring.

One block at a time, as here, is simple and slow. Several tasks may ask at the same time.
This disk takes 8 requests at once, and answers a ninth with `no_buffer_space`. For more,
say `vtr::block::memory_device<32>`.

**What was asked at the same time has no order.** Where one write must be safe before
another, wait for the first, then flush, wait for that, and only then ask for the second.
A flush covers only the writes that were done when you asked for it. This disk takes that
literally too: a write that was still on its way may be gone after the next power cut.

A request to this disk allocates nothing. Your task's own frame comes from the heap.

## When it goes wrong

Failures of the disk are thrown, as a `vtr::failure` with a text. Then your code sees this
(`look` and `save` call the functions above, and print what they catch):

<!-- example: examples/block_trouble.cpp#faults -->
```cpp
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
- **`invalid argument`** for a block that is not there or a buffer that does not fit.

One result is returned, not thrown: `no_buffer_space`, for too many requests at once. Real
disks also say it when memory is short, so do not try again without end. It is in
`status`, and `.status.value()` turns it into an exception of the standard library, which
a `catch` for `vtr::failure` does not see. **An exception that leaves the task of
`exec::run` or `start_detached` ends the program.** Where several tasks use the disk, look
at `status` first, or catch `std::exception`.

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

The loop of the first program is the test: every write of a run, times enough seeds.
`cut_power_after_writes(n)` counts from the call. The disk takes the write number `n`, and
the power fails before it is done. `disk.stats().writes` says how many a run has: count
them in a run without a cut, since refused ones count too. With a number larger than that
there is no cut, so `power_cut` is called right after "done", when it hurts the most.

After each round, look whether it was one:

- `stats().power_cuts` is 1.
- `stats().destages`, how often the disk emptied its log, is no more than your flushes.
- Your task came to its end. `exec::run` panics when it cannot. If you call `poll()`
  yourself, `false` can also mean that a task waits for something else.

A few things the loop does not do by itself:

- **Let the program run on after a crash.** When a program dies and the disk keeps its
  power, what was not flushed is still in the cache, and the next start reads it as if it
  were safe. Stop your program before one of its flushes, start it again, and then cut
  the power.
- **Cut twice.** What a program does after a power cut is code too, and the power can fail
  there. Ask for the second cut after `power_on()`, which forgets the first.
- **Lose all of it.** A cut picks from what a disk may do. With `{.keep = false, .tear =
  false}` everything that is still in the log is gone, which finds a missing flush sooner.
- **Keep the write cache.** A disk can be made without one (`{.volatile_cache = false}`).
  A power cut then damages only the write on its way, and a missing flush stays hidden.
- **Blocks may be torn** at any byte: old at the beginning and new at the end, or the
  other way. Most disks do not do that. With `{.torn_blocks = false}` each block is old or
  new, and a write of several blocks can still be half done.

A driver of your own is tested by the suite that all of ours pass,
`vtr/io/testing/block_contract.hpp` in [async-io](../../io/async-io/README.md).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The disk with its faults carries the tests of two file systems, and found losses in both.
What stands between a program and its first block is too much: buffers, leases, and three
pieces of memory.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::lease data = vtr::lease::borrow(bytes);` breaks 1: one block takes a lease and a
  count to write. Wanted: `co_await disk.write(block, bytes);`.
- `std::vector<std::byte> media = old_one, cache(8 * 512), log(16 * 512);` breaks 1: the
  disk's insides are the caller's to size. Wanted: `block::simulated_disk
  disk({.blocks = 8});`.
- `written.status.value();` breaks 2: a write that found no room is a value, and dropping
  the result compiles without a word on it. Wanted: a queue that grows, and a result that
  the compiler does not let you drop.
- `for (unsigned number = 1; number <= 10; ++number, ++cuts) { // it writes 9 times`
  breaks 4: the test has to know how many writes a run has. Wanted:
  `block::at_every_cut(write, look)`.
- `if (file.is_device() || first > blocks || count > blocks - first || count == 0) {`
  breaks 2: a slice that does not fit is a panic, so each caller compares. Wanted:
  `block::slice::of(file, first, count)`, which throws.
- "multiple queues, latency models" breaks 4: every request takes one `poll()`, so a
  program that is too slow on a disk is not found here. Wanted: a time for each request.
