# flash: settings that are still there after the power went

A thermostat keeps its temperature in a flash chip. Flash cannot be written over: 4096
bytes are erased together, and only then written. If the power goes in between, the old
settings are gone and the new ones are not there yet. This library is what such code is
written against: one interface for flash chips, and a chip in memory whose power fails at
the step that you name.

If your chip's maker or your system gives you a store for settings, such as NVS in ESP-IDF
and Zephyr, use that. littlefs has files besides. Both have met more power cuts than the
page of code below. If one value is all that you keep, [kept](../kept/USAGE.md) does it in
a line, and holds through more cuts than this page's code, which two in a row can defeat.
Take this library when you have neither, or when you write such a store and want to test
it. For files there is nothing here. An SD card or a drive is no raw flash either, since
it can be written over: see [block](../block/USAGE.md).

## A first program

This program cuts the power at each of the four steps of a save, from 19 to 21 degrees,
and then looks at what is left:

<!-- example: examples/flash_first.cpp -->
```cpp
// A thermostat goes from 19 to 21 degrees, and the power goes at each point of the save. Then
// it starts again and looks at what its flash holds.
#include "settings.hpp"

#include <array>
#include <cstdio>
#include <exception>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/sim/world.hpp>

using vtr::flash::memory_device;

vtr::task<void> change(memory_device& flash, const char* when) {
  const auto erased = co_await flash.erase(0, flash.geometry().bytes); // as a new chip is
  erased.value();
  co_await thermostat::save(flash, 18);
  co_await thermostat::save(flash, 19);
  bool said_so = false;
  try {
    co_await thermostat::save(flash, 21); // the power goes in here
    said_so = true;
  } catch (const vtr::io_failure&) {
  }
  flash.power_on();
  const thermostat::settings kept = co_await thermostat::load(flash);
  std::printf("%-30s %d degrees%s\n", when, kept.celsius, said_so ? "" : ", not reported as saved");
}

vtr::task<void> use(memory_device& flash) {
  try {
    co_await thermostat::save(flash, 21);
  } catch (const std::exception& e) {
    std::printf("a chip that is in use: %s; units erased: %llu\n", e.what(),
                static_cast<unsigned long long>(flash.stats().units_erased));
  }
}

int main() {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  int step = 0;
  for (const char* when : {"cut while it erases:", "cut when that is done:",
                           "cut while it programs:", "cut when that is done:", "no cut:"}) {
    std::array<std::byte, 8192> cells{}; // two erase units of 4096 bytes
    std::array<vtr::flash::unit_state, cells.size()> states{};
    memory_device flash(loop, cells, states);
    // Before it come four steps to erase the chip, and two saves of four steps each.
    flash.cut_at(12 + static_cast<std::uint64_t>(step++));
    vtr::exec::run(loop, change(flash, when), world);
  }
  std::array<std::byte, 8192> cells{}; // never erased, so it reads as noise
  std::array<vtr::flash::unit_state, cells.size()> states{};
  memory_device flash(loop, cells, states);
  vtr::exec::run(loop, use(flash), world);
}
```

The settings are saved by `settings.hpp`, beside it. Two erase units take turns, so the
old ones stay until the new ones are complete:

<!-- example: examples/settings.hpp -->
```cpp
// A thermostat's settings, kept in raw flash. Two erase units take turns, so that the settings
// in force stay where they are until the new ones are complete.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/flash/flash.hpp>

namespace thermostat {

struct settings {
  std::uint32_t number = 0; // of the save that wrote them; 0: there are none
  std::int32_t celsius = 20;
  std::uint32_t check = 0;
};

// FNV-1a of what `check` protects. Erased flash, which is all ones, does not have the right one.
inline std::uint32_t check_of(const settings& s) {
  std::uint32_t hash = 2166136261u;
  for (const std::byte b : std::as_bytes(std::span(&s, 1)).first(offsetof(settings, check)))
    hash = (hash ^ std::to_integer<std::uint32_t>(b)) * 16777619u;
  return hash;
}

// What is at `offset`, or settings with the number 0 when that is not whole. Where the power
// went during a write, flash may give the right bytes now and others later, so only what is
// the same 16 times counts.
template <vtr::flash::device Flash>
vtr::task<settings> look(Flash& flash, std::uint64_t offset) {
  settings first;
  for (int reading = 0; reading < 16; ++reading) {
    settings found;
    const auto bytes = std::as_writable_bytes(std::span(&found, 1));
    const auto read = co_await flash.read(offset, sizeof found, vtr::lease::borrow(bytes));
    read.status.value();
    if (reading == 0)
      first = found;
    if (found.check != check_of(found) || found.number != first.number ||
        found.celsius != first.celsius)
      co_return settings{};
  }
  co_return first;
}

template <vtr::flash::device Flash>
vtr::task<settings> load(Flash& flash) {
  const settings one = co_await look(flash, 0);
  const settings other = co_await look(flash, flash.geometry().erase_unit);
  co_return one.number > other.number ? one : other;
}

// Whether the first two erase units read as a new chip does.
template <vtr::flash::device Flash>
vtr::task<bool> blank(Flash& flash) {
  const std::uint32_t unit = flash.geometry().erase_unit;
  std::vector<std::byte> memory(unit);
  for (std::uint64_t at = 0; at < 2ull * unit; at += unit) {
    const auto read = co_await flash.read(at, unit, vtr::lease::borrow(memory));
    read.status.value();
    if (std::ranges::any_of(memory, [](std::byte b) { return b != std::byte{0xff}; }))
      co_return false;
  }
  co_return true;
}

// When it returns, the chip has said that the settings are written. It uses the first two erase
// units of the flash, and throws when they hold something else. One save at a time, and no
// load() meanwhile.
template <vtr::flash::device Flash>
vtr::task<void> save(Flash& flash, std::int32_t celsius) {
  const vtr::flash::geometry size = flash.geometry();
  if (size.erase_unit < sizeof(settings) || size.bytes / size.erase_unit < 2)
    throw std::length_error("no room for the settings, or the chip is not open");
  const settings one = co_await look(flash, 0);
  const settings other = co_await look(flash, size.erase_unit);
  if (one.number == 0 && other.number == 0) {
    const bool unused = co_await blank(flash);
    if (!unused)
      throw std::runtime_error("no settings are here, and something else is");
  }
  settings next{.number = std::max(one.number, other.number) + 1, .celsius = celsius};
  next.check = check_of(next);

  const std::uint64_t place = one.number > other.number ? size.erase_unit : 0; // the older ones
  const auto erased = co_await flash.erase(place, size.erase_unit);
  erased.value();

  // Whole program units: as many bytes as the flash writes at once.
  const std::size_t units = (sizeof next + size.program_unit - 1) / size.program_unit;
  std::vector<std::byte> memory(units * size.program_unit);
  std::memcpy(memory.data(), &next, sizeof next);
  vtr::lease bytes = vtr::lease::borrow(memory);
  bytes.commit(static_cast<std::uint32_t>(memory.size()));
  const auto programmed = co_await flash.program(place, std::move(bytes));
  programmed.status.value();
}

} // namespace thermostat
```

Together they print:

<!-- output: examples/flash_first.out -->
```text
cut while it erases:           19 degrees, not reported as saved
cut when that is done:         19 degrees, not reported as saved
cut while it programs:         19 degrees, not reported as saved
cut when that is done:         21 degrees, not reported as saved
no cut:                        21 degrees
a chip that is in use: no settings are here, and something else is; units erased: 0
```

At no step are the settings lost. In the fourth line the new ones are complete, though the
program never heard of it: it must live with both.

**The first two units of the chip must be free.** If your board starts from this chip, its
program is probably there. `save` takes units that hold its settings or are blank, as on a
new chip, and throws when it finds something else (the last line). If that may go, erase
the two units yourself, once, when a person says so. It is the same when the power goes
during the very first save: `save` cannot tell what is left from somebody else's data. So
write the first settings where the device is made.

Settings and the log below cannot share a chip as they are. Give each of them a place of
its own, and add that to every offset.

The chip in memory has two erase units of 4096 bytes. `cells` is what it holds. `states`
is its notebook, with one entry for each program unit. Both must outlive it. `world` is a
clock whose time passes at once. Link `vtr::flash`, and `vtr::simulation` for that clock.

`borrow` lends your memory to the flash until the request is done, and `commit` says how
many of its bytes are filled.

### What a power cut leaves

Why does `look` read the same bytes 16 times? Because a cell that was half written or half
erased may read as a 1 now and as a 0 later. This is how flash surprises people:

- **It reads as erased, and is not.** All bytes 0xff do not mean that you may write. Only
  an `erase` that succeeded says that. So after a restart, erase before you write.
- **It reads right once.** Settings that the power broke off can have the right checksum
  the first time, and not the next. A program that trusted them then erases the older
  ones, and has nothing.

**Sixteen equal readings are no proof.** The chip in memory decides anew at each reading,
and there they are enough. A real cell may read the same all day and differ tomorrow. We
tried that too, with cells that change only at a restart, and then 126 of 4800 double cuts
lost everything. To try it yourself, give the chip
`.unspecified = vtr::flash::unspecified_reads::settle_at_start`. The opposite can happen
as well: one wrong reading makes good settings look broken. If you cannot live with that,
take three units in turn, so that a save never erases one of the two newest copies.

A save erases one of the two units, and a unit wears out. Look in your chip's data sheet
for how many erases it stands. With 100,000, for example, two units last for more than 20
years with a save every hour, and 139 days with one every minute.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Keep a log

When something is written often, use more units and erase less. A lift's black box writes
an entry of 12 bytes for each ride, one behind the other, and erases a unit only when it
comes to its beginning:

<!-- example: examples/flash_log.cpp#log -->
```cpp
struct entry {
  std::uint32_t number = 0; // 1, 2, 3 and on; 0: there is none
  std::uint32_t floor = 0;
  std::uint32_t check = 0;
  [[nodiscard]] std::uint32_t right_check() const { return ~(number * 2654435761u ^ floor); }
};

template <vtr::flash::device Flash>
class black_box {
public:
  explicit black_box(Flash& flash) : flash_(&flash), size_(flash.geometry()) {
    if (size_.erase_unit == 0 || size_.erase_unit < step() || size_.bytes / size_.erase_unit < 2)
      throw std::length_error("no room for the log, or the chip is not open");
  }

  // Finds the newest entry, and goes on in the erase unit after its own: behind that entry
  // there may be one that the power broke off, and only an erase makes its place usable.
  // The log takes the whole chip, so it throws when there is something else and no entry.
  vtr::task<void> start() {
    number_ = 0;
    next_ = 0;
    std::uint64_t newest_at = 0;
    for (std::uint64_t at = 0; at < size_.bytes; at = after(at)) {
      const entry found = co_await read(at);
      if (found.number > number_) {
        number_ = found.number;
        newest_at = at;
      }
    }
    if (number_ == 0) {
      const bool unused = co_await blank();
      if (!unused)
        throw std::runtime_error("no log is here, and something else is");
      co_return;
    }
    next_ = wrapped((newest_at / size_.erase_unit + 1) * size_.erase_unit);
    // Flash may show the broken entry now and hide it later, so its number is not used again.
    // The gap in the numbers says that the log was started anew there.
    ++number_;
  }

  // When it returns, the entry is written. After a throw, call start() again.
  vtr::task<void> add(std::uint32_t floor) {
    if (next_ % size_.erase_unit == 0) { // its oldest entries go
      const auto erased = co_await flash_->erase(next_, size_.erase_unit);
      erased.value();
    }
    entry next{.number = number_ + 1, .floor = floor};
    next.check = next.right_check();
    std::vector<std::byte> memory(step());
    std::memcpy(memory.data(), &next, sizeof next);
    vtr::lease bytes = vtr::lease::borrow(memory);
    bytes.commit(step());
    const auto written = co_await flash_->program(next_, std::move(bytes));
    written.status.value();
    number_ = next.number;
    next_ = wrapped(after(next_));
  }

  // What is at `at`, or an entry with the number 0.
  vtr::task<entry> read(std::uint64_t at) {
    entry found;
    const auto got = co_await flash_->read(
        at, sizeof found, vtr::lease::borrow(std::as_writable_bytes(std::span(&found, 1))));
    got.status.value();
    co_return found.check == found.right_check() ? found : entry{};
  }

  // The place of the entry after the one at `at`: the next in its erase unit, or the first of
  // the next unit.
  [[nodiscard]] std::uint64_t after(std::uint64_t at) const {
    const std::uint64_t unit = at / size_.erase_unit * size_.erase_unit;
    return at + 2 * step() <= unit + size_.erase_unit ? at + step() : unit + size_.erase_unit;
  }

private:
  // Whether the chip reads as a new one does.
  vtr::task<bool> blank() {
    std::vector<std::byte> memory(size_.erase_unit);
    for (std::uint64_t at = 0; at < size_.bytes; at += size_.erase_unit) {
      const auto got = co_await flash_->read(at, size_.erase_unit, vtr::lease::borrow(memory));
      got.status.value();
      if (std::ranges::any_of(memory, [](std::byte b) { return b != std::byte{0xff}; }))
        co_return false;
    }
    co_return true;
  }

  // An entry takes whole program units, since each is programmed once between two erases.
  [[nodiscard]] std::uint32_t step() const {
    return (std::uint32_t{sizeof(entry)} + size_.program_unit - 1) / size_.program_unit *
           size_.program_unit;
  }
  [[nodiscard]] std::uint64_t wrapped(std::uint64_t at) const { return at < size_.bytes ? at : 0; }

  Flash* flash_;
  vtr::flash::geometry size_;
  std::uint32_t number_ = 0; // the newest entry's
  std::uint64_t next_ = 0;
};
```

The log takes the whole chip, so `start` refuses one that has no entry and is not blank.
This chip is in use at first, and then the program erases it.

Four days, on a chip that writes 16 bytes at once. The first two and the last end in a
power cut. After that one write fails, and the box starts again and goes on:

<!-- output: examples/flash_log.out -->
```text
no log is here, and something else is; units erased: 0
 44 rides; the box has  44 entries, 1 to 44
 44 rides; the box has  89 entries, 1 to 91
300 rides; the box has 389 entries, 1 to 392
348 rides; the box has 648 entries, 93 to 741
  3 rides; the box has 351 entries, 394 to 747
places programmed without an erase: 0
```

After each restart the log goes on in the next unit and leaves the rest of the old one
empty. That is the price for not knowing what the cut left. It also skips a number, so the
gap in the numbers shows the restart.

**A device that restarts all the time loses its history.** When the chip is full, each
start with a ride after it erases the oldest unit, full of entries. The last line shows
it: three rides, two starts, and the entries went from 648 to 351. It also wears the flash
out.

`program` writes whole program units, and each of them once between two erases. How large
they are is in `geometry().program_unit`: 1 byte for many chips, 16 or 256 for others. The
log pads its entries to it. With [spi-nor](../spi-nor/USAGE.md#when-it-goes-wrong) this
number is what you told the driver, and 1 if you told it nothing: look for "ECC" in the
chip's data sheet.

**Entries that share a page can go together.** The power cut of some chips damages the
whole page that was being written, 256 bytes for most, and with it the entries before. If
yours may do that, give each entry a page.

## When it goes wrong

A failure is thrown, as a `vtr::failure` with a text:

- **`not connected`**: the power is off, or no chip answers.
- **`I/O failure`**: the chip says that an erase or a write failed.
- **`timed out`**: the chip stays busy for longer than it may. The next request waits for
  it again.
- **`read-only`**: the chip is protected.
- **`invalid argument`**: not on whole units, past the end, or no bytes. Nothing was
  changed.

After an erase or a write that ended with one of the first three, or was canceled, the
place may read as anything, and differently each time. Erase it before you write there
again.

Two results are returned in place of a throw: `canceled`, and `no_buffer_space` from a
driver without memory. `.value()` on them, as in the examples, throws
`std::bad_expected_access`, which a `catch` for `vtr::failure` does not see. A program
that cancels nothing and gives its driver a pool that grows meets neither.

What no error tells you:

- **A chip can say "done" and be wrong.** `save` does not look. Read back what matters, as
  `put` in the [spi-nor guide](../spi-nor/USAGE.md#write-and-check-a-new-program) does.
- **A chip that is not there reads as erased.** `load` then finds no settings, with the
  number 0, and the 20 degrees are what the code begins with. Look at `number`.

Requests may be under way at the same time, but have no order. Do not erase or write while
something reads or writes the same place, so no `load` during a `save` either: wait for
the one, then ask for the other.

## Testing your program

One power cut is not enough. The start after it is code too, and the power can go there.
This is the test of the settings above, and it is what found that one reading is too few:

<!-- example: examples/flash_power.cpp#test -->
```cpp
vtr::task<void> save_until_cut(memory_device& flash, int celsius) {
  try {
    co_await thermostat::save(flash, celsius);
  } catch (const vtr::io_failure&) { // the power is off
  }
}

vtr::task<void> two_cuts(memory_device& flash, unsigned first, unsigned second, int& lost) {
  const auto erased = co_await flash.erase(0, flash.geometry().bytes); // as a new chip is
  erased.value();
  co_await thermostat::save(flash, 18);
  co_await thermostat::save(flash, 19);
  flash.cut_at(first);
  co_await save_until_cut(flash, 21);
  flash.power_on();
  flash.cut_at(second);
  co_await save_until_cut(flash, 22);
  flash.power_on();
  const thermostat::settings kept = co_await thermostat::load(flash);
  const thermostat::settings later = co_await thermostat::load(flash);
  if (kept.number == 0 || kept.celsius < 19 || later.celsius != kept.celsius)
    ++lost;
}

void sweep(vtr::exec::executor& loop, vtr::sim::world& world, std::uint32_t program_unit) {
  int cuts = 0, lost = 0;
  for (std::uint64_t seed = 0; seed < 300; ++seed)
    for (unsigned first = 0; first < 4; ++first) // a save has four steps
      for (unsigned second = 0; second < 4; ++second, ++cuts) {
        std::array<std::byte, 8192> cells{};
        std::array<vtr::flash::unit_state, cells.size()> states{};
        const auto used = std::span(states).first(cells.size() / program_unit);
        memory_device flash(loop, cells, used, {.program_unit = program_unit, .seed = seed});
        vtr::exec::run(loop, two_cuts(flash, first, second, lost), world);
      }
  std::printf("programmed by %3u bytes: %d times two cuts, settings lost %d times\n", program_unit,
              cuts, lost);
}
```

<!-- output: examples/flash_power.out -->
```text
programmed by   1 bytes: 4800 times two cuts, settings lost 0 times
programmed by  16 bytes: 4800 times two cuts, settings lost 0 times
programmed by 256 bytes: 4800 times two cuts, settings lost 0 times
```

`cut_at(n)` counts steps from the call, beginning with 0. Erasing a unit is two steps:
`cut_at` can hit it while it works, or right after. Writing a page of 256 bytes is two,
too. Reading is none. `power_on()` gives the power back. Try every step, a few hundred
values of `seed`, and each program unit that your chips have.

Two counters in `stats()` find what a real chip would let pass without a word:
`unerased_programs`, for writes to a place that was not erased, and `forbidden_overlaps`,
for requests that got in each other's way. Both should be 0 at the end of a test.
`fail_next()` makes the next request fail, a read too, and `stick()` makes the chip stay
busy.

`{.damage = vtr::flash::cut_damage::whole_page}` is the chip that damages what stood in
the page before. The settings above pass it, and the log does not.

A driver of your own is tested by `vtr/flash/testing/contract.hpp`. It cuts the power at
each step as well, if you tell it how. It erases the chip that you give it.

## Where it works today

| Your flash | |
|---|---|
| A chip in memory, for tests | yes |
| A chip on SPI, such as Winbond's W25Q | through [spi-nor](../spi-nor/USAGE.md): tried on a chip of ISSI in QEMU, not yet on a real one |
| The flash inside a microcontroller | no: nobody has written that driver yet |
| NAND flash | no: it has bad blocks, which this interface does not know |

The code on this page takes any `flash::device`, so it is the same for all of them. Open
the chip first, if its driver has an `open`: before that it has no size, and `save` throws
`std::length_error`.

A request costs one coroutine frame from the heap, and what the driver needs besides:
[spi-nor's numbers](../spi-nor/USAGE.md#what-it-costs).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The interface and the chip in memory are good for finding what a power cut does to your
code. But each program still has to invent its own store.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::task<settings> look(Flash& flash, std::uint64_t offset) {` breaks 4: a store of
  settings that survives two cuts is a page of code, and easy to get wrong. Wanted:
  `flash::settings<thermostat> kept(flash); co_await kept.save(next);`.
- `class black_box {` breaks 4: so is a log. Wanted: `flash::log<entry> box(flash);`.
- `vtr::task<bool> blank(Flash& flash) {` breaks 4: each store has to find out whether its
  place on the chip is free. Wanted: that the two above do, and say what they found.
- `std::vector<std::byte> memory(units * size.program_unit);` breaks 1: the caller pads to
  whole program units. Wanted: `co_await flash.program(place, next)`, which does.
- `vtr::lease bytes = vtr::lease::borrow(memory);` breaks 1: one write takes a vector, a
  lease and a count. Wanted: the same line as above.
- `programmed.status.value();` breaks 2: a request without memory comes back as a value,
  and a program that drops the result goes on as if it had been written. Wanted: a result
  that the compiler does not let you drop.
- `std::array<vtr::flash::unit_state, cells.size()> states{};` breaks 1: the chip in
  memory asks its user for its notebook, in the right size. Wanted:
  `flash::simulated_chip chip({.units = 2});`.
- "A filesystem, wear levelling" breaks 4: a unit that is written most wears out first.
  Wanted: a store that spreads the erases.
