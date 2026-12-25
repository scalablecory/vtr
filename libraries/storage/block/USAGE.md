# block: a disk whose power fails when a test says so

Your program writes something that must survive a power cut. You test it: start it, kill
it, look at the file. It is always there. We did that 200 times with a program that never
flushes, and lost nothing, because the system still has the bytes when a program dies. A
power cut takes them away. This library is a disk in memory that has a write cache, as
real disks do, and loses it at the write that you name. The code under test also runs on a
file, a card or a drive, since all of them are the same `io::block_device`.

This is for code that writes to a disk itself, in blocks, with no file system. If your
program writes files, `fsync` and `rename` are what you need (and an `fsync` of the
directory), or a database such as SQLite. This library cannot test them. If one value is
all that you keep, [kept](../kept/USAGE.md) does it in a line. You could write such a disk
yourself, as an array and a list of writes. This one also tears blocks, and passes the
same tests as our real drives.

## A first program

A game saves its best score. This program plays ten rounds of it on a disk of 16 blocks.
The power fails at the first write, then at the second, and so on, each with a hundred
kinds of damage. It tries `save`, and then `store`, which does not flush:

<!-- example: examples/block_first.cpp -->
```cpp
// Ten rounds of a game, each of which saves the best score. The power goes during one of the
// writes, a thousand times, and then the game looks at what is left on the disk.
#include "scores.hpp"

#include <cstdio>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>

using disk_type = vtr::block::memory_device<>;
using save_function = vtr::task<void> (*)(disk_type&, std::uint32_t);

// `saved`: the last score that the game believes to be safe.
vtr::task<void> play(disk_type& disk, save_function save, std::uint32_t& saved) {
  try {
    for (std::uint32_t points = 100; points <= 1000; points += 100) {
      co_await save(disk, points);
      saved = points;
    }
  } catch (const vtr::io_failure&) { // the power is off
  }
}

vtr::task<void> look(disk_type& disk, scores::score& found) { found = co_await scores::load(disk); }

void run(disk_type& disk, vtr::task<void> work) {
  vtr::start_detached(std::move(work));
  while (disk.poll()) { // brings each answer of the disk to the task that waits for it
  }
}

void try_it(const char* name, save_function save) {
  int kept = 0, older = 0, none = 0;
  for (unsigned write = 1; write <= 10; ++write)
    for (unsigned seed = 0; seed < 100; ++seed) {
      std::vector<std::byte> media(16 * 512), cache(16 * 512), log(16 * 512);
      disk_type disk({}, media, cache, log); // 16 blocks, and a write cache as disks have
      run(disk, scores::prepare(disk));
      disk.cut_power_after_writes(write, {.seed = seed * 100 + write});

      std::uint32_t saved = 0;
      run(disk, play(disk, save, saved));
      disk.power_on();
      scores::score found;
      run(disk, look(disk, found));
      ++(found.points >= saved ? kept : found.points != 0 ? older : none);
    }
  std::printf("%-14s  the score is there %4d times, an older one %3d, none at all %3d\n", name,
              kept, older, none);
}

int main() {
  try_it("with flush", scores::save<disk_type>);
  try_it("without flush", scores::store<disk_type>);
}
```

The code under test is in `scores.hpp`, beside it, and does not know what kind of disk it
writes to:

<!-- example: examples/scores.hpp -->
```cpp
// A game's best score, kept on a disk that has no file system. Two blocks take turns, so that
// the score in force is never written over. Nothing here knows what kind of disk it is.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>

namespace scores {

struct score {
  std::uint32_t number = 0; // of the save that wrote it; 0: there is none
  std::uint32_t points = 0;
  std::uint32_t check = 0;
};

// FNV-1a of what `check` protects: a half written block does not have the right one.
inline std::uint32_t check_of(const score& s) {
  std::uint32_t hash = 2166136261u;
  for (const std::byte b : std::as_bytes(std::span(&s, 1)).first(offsetof(score, check)))
    hash = (hash ^ std::to_integer<std::uint32_t>(b)) * 16777619u;
  return hash;
}

// The newest score on blocks 0 and 1. A block that cannot be read throws: it may hold the
// newest one.
template <vtr::io::block_device Disk>
vtr::task<score> load(Disk& disk) {
  std::vector<std::byte> memory(disk.geometry().block_size);
  score newest;
  for (std::uint64_t block = 0; block < 2; ++block) {
    const auto read = co_await disk.read_blocks(block, 1, vtr::lease::borrow(memory));
    read.status.value();
    score found;
    std::memcpy(&found, read.buffer.bytes().data(), sizeof found);
    if (found.check == check_of(found) && found.number > newest.number)
      newest = found;
  }
  co_return newest;
}

template <vtr::io::block_device Disk>
vtr::task<void> put(Disk& disk, score what) {
  what.check = check_of(what);
  std::vector<std::byte> memory(disk.geometry().block_size);
  std::memcpy(memory.data(), &what, sizeof what);
  vtr::lease bytes = vtr::lease::borrow(memory);
  bytes.commit(static_cast<std::uint32_t>(memory.size()));
  const auto written = co_await disk.write_blocks(what.number % 2, std::move(bytes));
  written.status.value();
}

// Makes the two blocks the game's, whatever is on them: for a person to ask for, once.
template <vtr::io::block_device Disk>
vtr::task<void> prepare(Disk& disk) {
  co_await put(disk, {.number = 1});
  co_await put(disk, {.number = 2});
  const auto safe = co_await disk.flush();
  safe.value();
}

// Writes a score over the older of the two. Blocks without a score are somebody else's.
template <vtr::io::block_device Disk>
vtr::task<void> store(Disk& disk, std::uint32_t points) {
  const score in_force = co_await load(disk);
  if (in_force.number == 0)
    throw std::runtime_error("no score of this game is here, and something else may be");
  co_await put(disk, {.number = in_force.number + 1, .points = points});
}

// The same, and does not return before the score would survive a power cut. The first flush is
// for the score in force: a save that was broken off may have left it in the disk's cache.
template <vtr::io::block_device Disk>
vtr::task<void> save(Disk& disk, std::uint32_t points) {
  const auto old_one_safe = co_await disk.flush();
  old_one_safe.value();
  co_await store(disk, points);
  const auto new_one_safe = co_await disk.flush();
  new_one_safe.value();
}

// Call it at the start of the program, and before the next save when one has failed. A disk may
// go on showing a score that it lost, so the one in force is written once more, to its own block:
// the same bytes, which a power cut cannot make worse.
template <vtr::io::block_device Disk>
vtr::task<void> make_sure(Disk& disk) {
  const score in_force = co_await load(disk);
  if (in_force.number == 0)
    co_return;
  co_await put(disk, in_force);
  const auto safe = co_await disk.flush();
  safe.value();
}

} // namespace scores
```

Together they print:

<!-- output: examples/block_first.out -->
```text
with flush      the score is there 1000 times, an older one   0, none at all   0
without flush   the score is there  577 times, an older one 372, none at all  51
```

Without the flush, one game in two finds less than it had saved, and some find none of it.
The disk had said "written" each time, and that is all it had promised.

**Written is not safe; flushed is.** Until a `flush` returns, a disk may keep a write,
lose it, or write half of it, and in another order than yours. That is also why `save`
flushes before it writes. After a crash the score in force may be in the cache only, and
the new one goes over the other block.

The three pieces of memory belong to you and must outlive the disk: what is on it, its
cache, and a log of what was not flushed. The first two have the size of the disk. **Make
the log larger than all that a run writes between two flushes.** When it is full, or holds
64 writes, the disk makes all of it safe by itself, and a missing flush stays hidden.

Nothing comes by itself: a request is answered when `poll()` is called. Link `vtr::block`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Use the same code on a file, and on a part of a disk

The score is only two blocks. Here they are blocks 100 and 101 of a disk image, and
`block::slice` makes them a disk of their own:

<!-- example: examples/block_file.cpp#part -->
```cpp
auto file = vtr::uring::block_file::open(ring, argv[1]);
if (file.is_device() || file.geometry().block_count < 102) {
  std::puts("this needs a file of 52,224 bytes or more, and no real disk");
  return 1;
}
vtr::block::slice part(file, /*first=*/100, /*count=*/2); // its block 0 is the file's 100
vtr::exec::run(loop, is_new ? begin(part, status) : keep(part, points, status), ring);
```

<!-- output: examples/block_file.out -->
```text
$ block_file game.img 700
not saved: no score of this game is here, and something else may be
changed by that: False
$ block_file game.img --new
ready for a score
$ block_file game.img 700
the score was 0
$ block_file game.img 900
the score was 700
$ block_file game.img 1200
the score was 900
$ block_file small.img 5
this needs a file of 52,224 bytes or more, and no real disk
$ block_file nowhere.img 5
nowhere.img: I/O failure
blocks of game.img that changed: 100 101
```

`keep` calls `load` and `save` from above, unchanged. The game counts its blocks from 0,
and a request that leaves the slice is refused with `invalid_argument`. So a mistake in it
cannot reach the rest of the disk.

**A slice does not know what was in its blocks.** Give the program a photo, and blocks 100
and 101 are in the middle of the picture. So `store` writes only where it finds a score,
and `prepare` makes the first ones, whatever is there. Call it when a person asks for it,
as `--new` does here, and never because `load` found nothing. The program also refuses a
real disk. Where the slice comes from a partition table,
[partition](../partition/USAGE.md) finds it.

The slice has to fit: `first` plus `count` past the end of the disk is a panic, not an
error, so compare with `geometry()` first, as above. The disk must outlive the slice.

`uring::block_file` works on Linux. On other hardware the disk is
[virtio](../../../hal/virtio/README.md)'s, [nvme](../../../hal/nvme/README.md)'s or [an SD
card](../sd/USAGE.md).

### Code that runs on any disk

`scores.hpp` asks the disk for its block size, as every such code must: many drives
have blocks of 4096 bytes. `geometry()` also says how many blocks one request may have
(`max_transfer_blocks`), and at which multiple a buffer must start (`buffer_alignment`). A
`std::vector` starts at a multiple of 16 on a PC. That is enough for every disk of the
[contract](../../io/async-io/README.md) that asks for no more, and too little for one that
wants 512, as a file opened with `O_DIRECT` does.

A write takes its buffer as a `vtr::lease`: `borrow` names the memory, and `commit` says
how many of its bytes are filled. The memory stays yours, and the disk uses it until the
request is done. Do not destroy a task while it waits for the disk: the disk may still use
its memory. For a file, the memory would have to live as long as the ring.

Several tasks may ask at the same time. This disk takes 8 requests at once, and answers a
ninth with `no_buffer_space`. For more, say `vtr::block::memory_device<32>`.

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
disk.fail_next(1); // the next request, whatever it is
run(disk, look(disk));
run(disk, look(disk));

disk.fail_writes(1, 1); // from block 1 on, one block
run(disk, save(disk, 1200));
disk.fail_writes(0, 0); // none
run(disk, look(disk));

disk.flip_bit(0, 35); // in block 0, the newer one: bit 35 is in the points
run(disk, look(disk));

disk.stall = true;
run(disk, look(disk));
std::puts("(no answer)");
disk.stall = false;
while (disk.poll()) {
}
```

<!-- output: examples/block_trouble.out -->
```text
not saved: no score of this game is here, and something else may be
saved 700
saved 900
cannot look: I/O failure
the score is 900
not saved: I/O failure
the score is 900
the score is 700
(no answer)
the score is 700
not saved: read-only
```

- **`I/O failure`**: a block that cannot be read or written, or no power. `load` passes it
  on, on purpose. Had it skipped the block, it would have said 700, and the next save
  would have gone over the good 900.
- **A changed bit** is no failure: the disk does not know. The program finds it only
  because the score has a checksum. It then shows the older one and cannot say that there
  was a newer one.
- **No answer** at all: `stall` stops the disk, and the task waits. No request has a time
  limit, neither here nor on a file, a virtio disk or an NVMe drive. If you need one, your
  program must have it. The SD card's driver has one.
- **`read-only`** for a disk that is locked (the last line, from another disk).
- **`invalid argument`** for a block that is not there or a buffer that does not fit.

One result is returned, not thrown: `no_buffer_space`, for too many requests at once. Real
disks also say it when memory is short, so do not try again without end. It is in
`status`, and `.status.value()` turns it into an exception of the standard library, which
a `catch` for `vtr::failure` does not see. **An exception that leaves a task of
`start_detached` ends the program.** Where several tasks use the disk, look at `status`
first, or catch `std::exception`.

After a failed write, the block may be old, new or half of each. After a failed flush, the
same is true of every write since the last good one.

**After a failed flush, anything that you read may be gone**, until the disk is opened
anew or loses its power. Linux reports a failure once. The next flush may succeed though
the lost blocks never reached the disk, and reading still shows them. `save` alone would
then take such a score for a safe one, and write over the only one that is.

So write again before you go on: `make_sure` puts the score that it finds into the same
block once more. Call it after a `save` that failed, and at each start of the program,
since the one before may have ended with such a failure. The simulated disk loses blocks
in the same way: [`block_scores_test.cpp`](tests/block_scores_test.cpp) lets a flush fail,
saves again and cuts the power, with `make_sure` and without.

## Testing your program

The loop of the first program is the test: every write of a run, times enough seeds.
`cut_power_after_writes(n)` counts from the call. The disk takes the write number `n`, and
the power fails before it is done. `disk.stats().writes` says how many a run has: count
them in a run without a cut, since refused ones count too.

After each round, look whether it was one:

- `stats().power_cuts` is 1. With a number larger than the run has writes there is no cut,
  and `power_on()` still drops what was not flushed.
- `stats().destages`, how often the disk emptied its log, is no more than your flushes.
- Your task came to its end. `poll()` also says `false` when a task waits for something
  else.

A few things the loop does not do by itself:

- **Let the program run on after a crash.** The first flush in `save` is there for a disk
  that kept its power while the program died. Call `store` in place of `save` once, as if
  the program had died before its flush. Then call `save`, and cut the power.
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

- `vtr::lease bytes = vtr::lease::borrow(memory);` breaks 1: one block takes a vector, a
  lease and a count to write. Wanted: `co_await disk.write(block, next);`.
- `std::vector<std::byte> media(16 * 512), cache(16 * 512), log(16 * 512);` breaks 1: the
  disk's insides are the caller's to size. Wanted: `block::simulated_disk disk({.blocks =
  16});`.
- `written.status.value();` breaks 2: a write that found no room is a value, and dropping
  the result compiles without a word on it. Wanted: a queue that grows, and a result that
  the compiler does not let you drop.
- `while (disk.poll()) { // brings each answer of the disk to the task that waits for it`
  breaks 4: each program writes the loop that runs the disk. Wanted:
  `disk.run(play(disk))`.
- `for (unsigned write = 1; write <= 10; ++write)` breaks 4: the test has to know how many
  writes a run has. Wanted: `block::at_every_cut(play, look)`.
- `if (file.is_device() || file.geometry().block_count < 102) {` breaks 2: a slice that
  does not fit is a panic, so each caller compares. Wanted: `block::slice::of(file, 100,
  2)`, which throws.
- `throw std::runtime_error("no score of this game is here, and something else may be");`
  breaks 4: each program has to find out whether a place on a disk is its own. Wanted:
  `block::kept<score> best(file, 100, "game score");`, which does.
- "multiple queues, latency models" breaks 4: every request takes one `poll()`, so a
  program that is too slow on a disk is not found here. Wanted: a time for each request.
