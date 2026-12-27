# kept: one value that a power cut cannot take away

A thermostat keeps its temperature in a flash chip, a game its best score on a card. The
write is one line. But the power can go in the middle of it, and then the old settings are
gone and the new ones are not there. Or the chip was somebody else's, and now their data
are gone. This library keeps one value and takes care of both.

If your chip's maker or your system gives you a store for settings, such as NVS in ESP-IDF
and Zephyr, use that: it has met more power cuts than this one, and holds many keys. On a
card that a person puts into a PC, a file is better, which they can read. On a system with
files, write a new file and rename it. Take this library when you have a chip or a disk
and nothing on it. Two copies in turn, each with a number and a checksum, are quickly
written by hand; ours of that kind lost everything in 126 of 4800 tries with two power
cuts, on a model of a chip.

## A first program

The thermostat goes from 19 to 21 degrees, and the power goes while it writes. It starts
again, and at the end it gets somebody else's chip:

<!-- example: examples/kept_first.cpp -->
```cpp
// A thermostat keeps its settings in raw flash. The power goes during a save, and then the
// thermostat starts again.
#include <cstdint>
#include <cstdio>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/sim/world.hpp>

struct settings {
  std::int32_t celsius = 20;
  std::uint32_t night_from = 22;
};

// The same for each vtr::flash::device: this one in memory, or a chip on SPI.
vtr::task<void> thermostat(vtr::flash::device auto& chip, std::int32_t wanted) {
  auto kept = vtr::kept::value<settings>(chip, {.name = "thermostat"});
  try {
    settings now = co_await kept.load_or(settings{});
    std::printf("it was set to %d degrees\n", now.celsius);
    now.celsius = wanted;
    co_await kept.save(now); // when it returns, a power cut cannot take them away
    std::printf("saved: %d degrees\n", now.celsius);
  } catch (const vtr::failure& e) {
    std::printf("not saved: %s\n", e.what());
  }
}

int main() {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  std::vector<std::byte> cells(8192, std::byte{0xff}); // two erase units, as a new chip is
  std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);
  vtr::flash::memory_device chip(loop, cells, states);

  vtr::exec::run(loop, thermostat(chip, 19), world);
  chip.cut_at(4); // in the middle of the next save
  vtr::exec::run(loop, thermostat(chip, 21), world);
  chip.power_on();
  vtr::exec::run(loop, thermostat(chip, 22), world);

  cells.assign(cells.size(), std::byte{0x5a}); // now somebody else's chip
  states.assign(states.size(), vtr::flash::unit_state::programmed);
  vtr::exec::run(loop, thermostat(chip, 23), world);
}
```

It prints:

<!-- output: examples/kept_first.out -->
```text
it was set to 20 degrees
saved: 19 degrees
it was set to 19 degrees
not saved: not connected
it was set to 19 degrees
saved: 22 degrees
not saved: something else is kept in this place: nothing was changed
```

`value` says what is kept, where, and under which name. It touches nothing yet. `load_or`
gives what is there, or its argument on a chip where nothing was saved. When `save`
returns, the new settings are on the chip and stay there. When it throws, the old ones are
there or the new ones. Load and save as often as you like through one `kept`, one call at
a time: a second one during the first panics.

**The name is what makes the place yours.** It is written beside the settings, at most 32
bytes. Pick one that only your program has, and another one for each value. When its place
in flash reads as on a new chip, the first save takes it. Without that name anything else
is refused and left alone, as in the last line.

The value takes the first two erase units of the chip. A second value needs two of its
own, so `.at = 2` and not 1. If your board starts from this chip, its program is probably
there: `.at = 510` takes the last two of a chip with 512, behind the largest program that
you will ever have. The place can never move, or the settings are lost to the program.

A settings type is a plain struct with a default for each member: no pointers, no
`std::string`. The compiler refuses one with unused bytes in it and says what to do.

The chip in memory and its clock are for trying things out; `thermostat` takes a real one
in the same way. Link `vtr::kept`, and for the chip in memory `vtr::flash` and
`vtr::simulation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Keep it on a card or in a disk image

On a disk nothing looks new: a block of zeros can be part of somebody's file. So a person
has to say once that the place may be used, and `claim` is the call for it:

<!-- example: examples/kept_score.cpp -->
```cpp
// Keeps a game's best score in a file or a disk image, on its blocks 104 to 135:
//   kept_score game.img --new     makes these blocks the game's, whatever is on them
//   kept_score game.img 700       shows the best score, and saves this one if it is better
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/uring/block.hpp>

struct score {
  std::uint32_t points = 0;
};

// The same for each vtr::io::block_device: a file, a card, a drive.
vtr::task<int> play(vtr::io::block_device auto& disk, std::string_view what) {
  auto best = vtr::kept::value<score>(disk, {.at = 104, .name = "game score"});
  try {
    if (what == "--new") {
      co_await best.claim();
      std::puts("ready for a score");
      co_return 0;
    }
    score now;
    const auto read = std::from_chars(what.data(), what.data() + what.size(), now.points);
    if (what.empty() || read.ec != std::errc{} || read.ptr != what.data() + what.size()) {
      std::puts("usage: kept_score FILE POINTS\n       kept_score FILE --new");
      co_return 2;
    }
    const score before = co_await best.load_or(score{});
    if (best.may_be_older())
      std::puts("the disk has lost a score: this may be the one before the last");
    if (now.points > before.points)
      co_await best.save(now);
    std::printf("the best score was %u\n", before.points);
    co_return 0;
  } catch (const vtr::failure& e) {
    std::printf("not saved: %s\n", e.what());
  }
  co_return 1;
}

int main(int argc, char** argv) try {
  vtr::uring::ring ring;
  if (argc != 3 || !ring.init()) {
    std::puts("usage: kept_score FILE POINTS, on a Linux with io_uring");
    return 2;
  }
  vtr::uring::monotonic_clock clock;
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  auto file = vtr::uring::block_file::open(ring, argv[1]);
  return vtr::exec::run(loop, play(file, argv[2]), ring);
} catch (const vtr::failure& e) {
  std::printf("%s: %s\n", argv[1], e.what());
  return 1;
}
```

A test runs it on an image that is full of something else:

<!-- output: examples/kept_score.out -->
```text
$ kept_score game.img 700
not saved: something else is kept in this place: nothing was changed
changed by that: False
$ kept_score game.img --new
ready for a score
$ kept_score game.img 700
the best score was 0
$ kept_score game.img 900
the best score was 700
$ kept_score game.img 300
the best score was 900
$ kept_score game.img 1200
the best score was 900
$ kept_score small.img 5
not saved: this place does not fit on the device, or the device is not open
$ kept_score nowhere.img 5
nowhere.img: I/O failure
blocks of game.img that changed: 104 112 120 128
```

`.at` is a block's number and has no default, since block 0 of a disk is where its
partitions are listed. The place is 16 KiB from there on, so blocks 104 to 135 here. It
has to begin at a multiple of 4096 bytes, because a cut can damage that much around the
block that was being written. With blocks of 512 bytes, as here and on most cards, `.at`
is therefore a multiple of 8; on a disk with blocks of 4096 it is any number and counts
those, and the place is 4 of them. Another one is refused. **Those blocks must be free**:
on a card with files they are not, whatever is in them today. Use a disk of your own, or a
partition of your own: [partition](../partition/USAGE.md) makes one by its name on a new
card, with this library's settings in it from the first moment.

Call `claim` where a person has asked for it, as `--new` does here, and never because
`save` threw: that would wipe the very thing that `save` spared.

The first `save` after a start always writes, also the value that is there: only so is it
sure that the value outlasts the next cut. This program saves only a better score, and one
that saves its settings at every start should compare them first, too.

**A cut in the middle of a write can leave a part of the disk that cannot be read.** Then
`load_or` gives the other copy, which is the right one, and the next `save` mends the
disk. But a disk can also go bad by itself, and then the score that you get is the one
before the last. `may_be_older()` is true in that case, and the program above tells its
user.

## Add a setting in the next version

The struct gets a new member, and the chips out there hold the old one. Give the new
struct a new version, `{.name = "thermostat", .version = 2}`; without that it is 1. Keep
the old struct in the program, and read it when the new one is not there:

<!-- example: examples/kept_versions.cpp#part -->
```cpp
// What this version saved, or the older one, or nobody.
vtr::task<settings> load(auto& kept) {
  try {
    const settings now = co_await kept.load_or(settings{});
    co_return now;
  } catch (const vtr::state_conflict& e) {
    if (!e.is(vtr::kept::error::other_version))
      throw;
  }
  const std::optional<settings_1> old = co_await kept.template load_as<settings_1>(1);
  co_return settings{.celsius = old ? old->celsius : 20};
}
```

The older program saves first; then the newer one starts twice, and in between the older
one is put back:

<!-- output: examples/kept_versions.out -->
```text
version 1 saved 19 degrees
version 2 found 19 degrees, night from 22
version 2 found 19 degrees, night from 23
version 1: what is kept here is of another version of the program, or its type was changed: nothing was changed
version 2 found 19 degrees, night from 23
```

A program that has read the older settings may write over them, by the same `kept` that
read them. One that has not is refused, so an older program that is put back does not wipe
the newer one's settings.

**Change the version by hand whenever the struct changes.** If you forget it and the size
has changed, you get the same refusal. But when two members of one size change places, or
degrees become tenths of degrees, nobody can see it.

## When it goes wrong

A failure is thrown, as a `vtr::failure` with a text. These are `kept`'s own; `e.is(...)`
tells them apart, as in the example above:

- **`something else is kept in this place: nothing was changed`** (`foreign`). Another
  program's data, a wrong `.at`, or a disk that nobody has claimed. Ask a person before
  you `claim`.
- **`what is kept here is of another version of the program, or its type was changed: ...`**
  (`other_version`). When it is an older one that you know, read it with `load_as`.
- **`what was kept here is damaged, and cannot be read any more`** (`damaged`). `claim`
  starts anew, with nothing saved.
- **`this place does not fit on the device, or the device is not open`** (`no_room`). Open
  the chip or the card first, if its driver has an `open`. Or the value is too large for
  the place.
- **`this place has to begin at a multiple of 4096 bytes: ...`** (`not_aligned`). Take the
  next `.at` that is a multiple of 8.
- **`a power cut can damage a larger piece of this chip than `page` says: ...`**
  (`small_page`). Leave out `.page`, or give the page of the chip's data sheet.

These come again when you try again. The device's own failures come as it throws them,
`not connected` or `I/O failure`, and `out_of_space` when there is no memory for the call.
A result such as `canceled`, which the device returns, is thrown here too. After one of
these a second try can help. Do not try for ever: in flash each save that fails counts as
broken, and wears the chip.

When every call says `I/O failure`, no copy can be read, or the only one there was. Then
`claim` helps, which empties the place, if the disk itself still works.

What no error tells you:

- **In flash, four broken saves in a row can lose the settings.** Three do not: after a
  cut during a save, and during the two after it, the settings are there. We tried every
  order of those, on a model of the cells. No real chip has been cut yet. A save that
  returns starts the count again. On blocks no number of them does; we broke up to three
  in a row, on a model of a disk, and lost nothing.
- **A save that was cut may have worked.** The next start can find the new settings,
  though the program never heard of it, or the old ones. It can even find the new ones
  once and the old ones at the start after that. For a temperature that is no harm. Where
  a number must never come twice, save the next one, and use it when `save` has returned.
- **The very first save has nothing to fall back on.** If the power goes in it, the next
  start may find a place that looks like somebody else's, and it takes a `claim` to go on.
  So save once where the device is made.
- **Some chips damage the whole page of 256 bytes that they were writing.** This library
  counts on it. If your chip lives inside a microcontroller and its erase units are
  smaller than 4096 bytes, nothing fits. `.page = 32`, beside `.name`, makes room, if the
  data sheet says that a cut damages only what was being written.
- **The medium can lose a copy.** There are two, of the last two saves. If the newer one
  goes bad, `load` gives the older one, and if there was only one, nothing.
  `may_be_older()` says so, on a disk and in flash. Write it to your log, and ask the user
  to look at the settings.
- **What you load is as good as the medium.** The checksum finds accidents, and nobody who
  writes to the card on purpose. Check that a number is in its range before you turn a
  motor by it.

## What it costs

A save in flash erases one of the two units, and a unit wears out. Look in the chip's data
sheet for how many erases it stands. If it is 100,000, the two last for 200,000 saves:
more than 20 years with one every hour, and 139 days with one every minute. Saving the
value that is there already costs nothing, but for the first save after a start, which
always writes. So a sensor that wakes, saves and sleeps should compare first with what it
loaded, and save only what is new.

In flash with erase units of 4096 bytes a value has at most 1728 bytes, or 3744 with
`.page = 32`. On blocks it has at most 4032, or more with a larger `.room`. A save there
is two writes, each waiting until the disk has it.

Each call takes 4096 bytes from the page heap, or what a larger value needs, and gives
them back when it ends. A `save` in the first program has a coroutine frame of 3432 bytes
with Clang, and with GCC a chain of up to six whose largest is 368 bytes. The device's own
come on top. Nothing is held between two calls.

## Testing your program

The chip in the first program is for that. `chip.cut_at(n)` cuts the power after `n` more
steps. Each page written and each unit erased is two, for a cut while it runs and one
right after it, and a read is none. Try each `n` from 0 on until `chip.powered()` is still
true after the save; `chip.power_on()` starts again. With
`{.damage = vtr::flash::cut_damage::whole_page, .unspecified = vtr::flash::unspecified_reads::settle_at_start}`
as the last argument of the chip, a cut does the worst that we know of. For blocks there
is `vtr::block::memory_device`, whose power can go at each write, and whose torn blocks
fail their reads after `torn_blocks_fail`. Make a new `value` after each start, as your
program would.

Neither chip nor disk forgets, so run your test on a used one as well.

## Where it works today

| Your medium | |
|---|---|
| A chip or a disk in memory, for tests | yes |
| A file or a disk image on Linux | yes, by [uring](../../../hal/linux/uring/README.md) |
| A chip on SPI, such as Winbond's W25Q | through [spi-nor](../spi-nor/USAGE.md); not tried together yet |
| An SD card or an NVMe drive | each is a block device; not tried together yet |
| The flash inside a microcontroller | no: nobody has written that driver yet |

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The calls are the ones that we want. What is missing is around them.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);`
  breaks 1: the chip in memory asks its user for its notebook, in the right size. Wanted:
  `flash::simulated_chip chip({.units = 2});`.
- "Many keys, a log" breaks 4: a black box that writes an entry for each ride needs a log.
  Wanted: `kept::log<entry> box(chip, {.name = "rides"});`.
