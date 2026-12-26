# flash: what your flash chip holds after the power went

A thermostat keeps its temperature in a flash chip. Flash cannot be written over: 4096
bytes are erased together, and only then written. If the power goes in between, the old
settings are gone and the new ones are not there yet. This library is what code for such
chips is written against: one interface for all of them, and a chip in memory whose power
fails at the step that you name.

To keep one value, take [kept](../kept/USAGE.md), which is written on this interface. If
your chip's maker or your system gives you a store for settings, such as NVS in ESP-IDF
and Zephyr, that is good too. littlefs has files besides, and there is nothing here for
files. Take this library itself for what these do not do, such as the log below, and for
the chip in memory, to test your program on. An SD card or a drive is no raw flash, since
it can be written over: see [block](../block/USAGE.md).

## A first program

This program sets the temperature from 19 to 21 degrees, first in the obvious way and then
with `kept`. It cuts the power at every step of that, with a hundred kinds of damage each,
and looks at what is left:

<!-- example: examples/flash_first.cpp -->
```cpp
// A thermostat goes from 19 to 21 degrees, and the power goes at each point of the save, with a
// hundred kinds of damage each. Then it starts again and looks at what its flash holds.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/sim/world.hpp>

using vtr::flash::memory_device;

struct settings {
  std::int32_t celsius = 20;
};

// The obvious way: erase the place, and write the new settings there.
vtr::task<void> overwrite(memory_device& flash, settings next) {
  const auto erased = co_await flash.erase(0, flash.geometry().erase_unit);
  erased.value();
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(&next, 1)));
  bytes.commit(sizeof next);
  const auto written = co_await flash.program(0, std::move(bytes));
  written.status.value();
}
vtr::task<settings> read_back(memory_device& flash) {
  settings found;
  const auto bytes = std::as_writable_bytes(std::span(&found, 1));
  const auto read = co_await flash.read(0, sizeof found, vtr::lease::borrow(bytes));
  read.status.value();
  co_return found;
}

// With vtr::kept: two copies take turns, and it knows which one is whole.
vtr::task<void> keep(memory_device& flash, settings next) {
  auto kept = vtr::kept::value<settings>(flash, {.name = "thermostat"});
  co_await kept.save(next);
}
vtr::task<settings> load(memory_device& flash) {
  auto kept = vtr::kept::value<settings>(flash, {.name = "thermostat"});
  const settings now = co_await kept.load_or({});
  co_return now;
}

// False: the power went.
vtr::task<bool> finished(vtr::task<void> work) {
  try {
    co_await std::move(work);
    co_return true;
  } catch (const vtr::io_failure&) {
  }
  co_return false;
}

void try_it(const char* name, auto save, auto look) {
  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  int cuts = 0, old = 0, wanted = 0;
  for (std::uint64_t seed = 0; seed < 100; ++seed)
    for (unsigned step = 0;; ++step) {
      std::vector<std::byte> cells(8192, std::byte{0xff}); // two erase units, as a new chip is
      std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);
      memory_device flash(loop, cells, states, {.seed = seed});
      vtr::exec::run(loop, save(flash, {19}), world);
      flash.cut_at(step);
      if (vtr::exec::run(loop, finished(save(flash, {21})), world))
        break; // it has no step of this number
      flash.power_on();
      const settings found = vtr::exec::run(loop, look(flash), world);
      ++cuts;
      old += found.celsius == 19;
      wanted += found.celsius == 21;
    }
  std::printf("%s %4d power cuts, then 19 degrees %3d times, 21 degrees %3d, neither %3d\n", name,
              cuts, old, wanted, cuts - old - wanted);
}

int main() {
  try_it("written over:", overwrite, read_back);
  try_it("with kept:   ", keep, load);
}
```

It prints:

<!-- output: examples/flash_first.out -->
```text
written over:  400 power cuts, then 19 degrees   1 times, 21 degrees 101, neither 298
with kept:    1000 power cuts, then 19 degrees 900 times, 21 degrees 100, neither   0
```

Written over, three cuts in four leave neither the old settings nor the new ones. `kept`
has two copies in two erase units and never touches the only good one. Where 21 degrees
are found, the save was complete, though the program never heard of it: it must live with
both.

Look at the 19 degrees in the first line, too. Once in 400 the broken erase left the old
bytes readable. A test that cuts the power once can find just that, and pass.

The chip in memory has two erase units of 4096 bytes. `cells` is what it holds. `states`
is its notebook, with one entry for each program unit. Both must outlive it. `world` is a
clock whose time passes at once. Link `vtr::flash` and `vtr::kept`, and `vtr::simulation`
for that clock.

`borrow` lends your memory to the flash until the request is done, and `commit` says how
many of its bytes are filled.

### What a power cut leaves

A cell that was half written or half erased may read as a 1 now and as a 0 later. This is
how flash surprises people:

- **It reads as erased, and is not.** All bytes 0xff do not mean that you may write. Only
  an `erase` that succeeded says that. So after a restart, erase before you write.
- **It reads right once.** Data that the power broke off can have the right checksum the
  first time, and not the next. A program that trusted them then erases the older ones,
  and has nothing.

**Many equal readings are no proof.** The chip in memory decides anew at each reading. A
real cell may read the same all day and differ tomorrow. For that kind, give the chip
`.unspecified = vtr::flash::unspecified_reads::settle_at_start`: its cells then change
only at a restart. An earlier program on this page read its settings 16 times, and passed
every test on the first kind. On the second, 126 of 4800 double cuts lost everything.
What helps is to write something more, once the data are complete, before you rely on them.
`kept` does that, and its [README](../kept/README.md) says how.

A unit wears out with each erase. Look in your chip's data sheet for how many it stands.
With 100,000, for example, the two units of the settings last for more than 20 years with
a save every hour, and 139 days with one every minute.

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
  // The log takes the whole chip, so it throws when there is no entry: something else may be.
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
    if (number_ == 0)
      throw std::runtime_error("no log is here");
    next_ = wrapped((newest_at / size_.erase_unit + 1) * size_.erase_unit);
    // Flash may show the broken entry now and hide it later, so its number is not used again.
    // The gap in the numbers says that the log was started anew there.
    ++number_;
  }

  // Makes the chip a log's, whatever is on it: once, where the device is made. When it returns,
  // the first entry is there, and from then on there is always one. If the power goes before,
  // start() finds no log, and somebody calls this again.
  vtr::task<void> create() {
    const auto erased = co_await flash_->erase(0, size_.bytes);
    erased.value();
    number_ = 0;
    next_ = 0;
    co_await add(0);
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

**The log takes the whole chip**, and erases it once, in `create`: call that where the
device is made, or behind a button, never because `start` failed. `start` refuses a chip
without an entry, a new one too. A blank chip is no better sign: if the power went in the
very first entry, the chip would be neither blank nor a log. If your board starts from the
chip, or settings are on it, give the log a place of its own, and add that to every
offset.

The power goes at each step of the first rides, twice in a row. Then four days, on a chip
that writes 16 bytes at once. The first two and the last end in a power cut. After that
one write fails, and the box starts again and goes on:

<!-- output: examples/flash_log.out -->
```text
no log is here; units erased: 0
the power gone in the first rides, twice: started again 10 times of 10
 44 rides; the box has  46 entries, 1 to 47
 44 rides; the box has  90 entries, 1 to 92
300 rides; the box has 390 entries, 3 to 393
348 rides; the box has 648 entries, 94 to 742
  3 rides; the box has 351 entries, 395 to 748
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

- **A chip can say "done" and be wrong.** Read back what matters, as `put` in the
  [spi-nor guide](../spi-nor/USAGE.md#write-and-check-a-new-program) does.
- **A chip that is not there reads as erased.** The log above then says that no log is
  here; a program that takes a blank chip for a new one goes on.

Requests may be under way at the same time, but have no order. Do not erase or write while
something reads or writes the same place: wait for the one, then ask for the other.

## Testing your program

One power cut is not enough. The start after it is code too, and the power can go there.
This test cuts it at every pair of steps. The chip is of the worse kind in two ways: its
cells keep a wrong value until the next start, and a cut damages what stood in the page
before:

<!-- example: examples/flash_power.cpp#test -->
```cpp
// Each start of the program is new: it knows nothing of the one before. False: it was cut.
vtr::task<bool> set(memory_device& flash, std::int32_t celsius) {
  auto kept = place_of(flash);
  try {
    co_await kept.save({celsius});
    co_return true;
  } catch (const vtr::io_failure&) { // the power is off
  }
  co_return false;
}
vtr::task<std::int32_t> read(memory_device& flash) {
  auto kept = place_of(flash);
  const settings now = co_await kept.load_or(settings{.celsius = 0});
  co_return now.celsius;
}

struct count {
  int cuts = 0, lost = 0;
};
// 19 degrees are saved. Then two saves are cut, the second one after a new start.
void two_cuts(vtr::exec::executor& loop, vtr::sim::world& world, std::uint32_t program_unit,
              count& all) {
  for (std::uint64_t seed = 0; seed < 20; ++seed)
    for (unsigned first = 0, second = 0;;) {
      std::vector<std::byte> cells(8192, std::byte{0xff}); // two erase units, as a new chip is
      std::vector<vtr::flash::unit_state> states(cells.size() / program_unit,
                                                 vtr::flash::unit_state::erased);
      memory_device flash(loop, cells, states,
                          {.program_unit = program_unit,
                           .damage = vtr::flash::cut_damage::whole_page,
                           .unspecified = vtr::flash::unspecified_reads::settle_at_start,
                           .seed = seed});
      vtr::exec::run(loop, set(flash, 19), world);
      flash.cut_at(first);
      if (vtr::exec::run(loop, set(flash, 21), world))
        break; // it has no step number `first`
      flash.power_on();
      flash.cut_at(second);
      const bool saved = vtr::exec::run(loop, set(flash, 22), world);
      flash.power_on();
      const std::int32_t found = vtr::exec::run(loop, read(flash), world);
      all.cuts += saved ? 1 : 2;
      all.lost += saved ? found != 22 : found != 19 && found != 21 && found != 22;
      first += saved ? 1 : 0; // the next pair of steps
      second = saved ? 0 : second + 1;
    }
}
```

<!-- output: examples/flash_power.out -->
```text
programmed by   1 bytes:  4200 power cuts, settings lost 0 times
programmed by  16 bytes:  4200 power cuts, settings lost 0 times
programmed by 256 bytes:  4200 power cuts, settings lost 0 times
```

Put your own code in `set` and `read`. `lost` counts each start that found something which
nobody had saved, or an older value than the last one that was reported as saved.

`cut_at(n)` counts steps from the call, beginning with 0. Erasing a unit is two steps:
`cut_at` can hit it while it works, or right after. Writing a page of 256 bytes is two,
too. Reading is none. `power_on()` gives the power back. Try every step, many values of
`seed`, and each program unit that your chips have. The log above does not pass on a chip
with `whole_page`, for the reason it gives.

Two counters in `stats()` find what a real chip would let pass without a word:
`unerased_programs`, for writes to a place that was not erased, and `forbidden_overlaps`,
for requests that got in each other's way. Both should be 0 at the end of a test.
`fail_next()` makes the next request fail, a read too, and `stick()` makes the chip stay
busy.

A driver of your own is tested by `vtr/flash/testing/contract.hpp`. It cuts the power at
each step as well, if you tell it how. It erases the chip that you give it.

## Where it works today

| Your flash | |
|---|---|
| A chip in memory, for tests | yes |
| A chip on SPI, such as Winbond's W25Q | through [spi-nor](../spi-nor/USAGE.md): tried on a chip of ISSI in QEMU, not yet on a real one |
| The flash inside a microcontroller | no: nobody has written that driver yet |
| NAND flash | no: it has bad blocks, which this interface does not know |

The code on this page is the same for each `flash::device`: write `vtr::flash::device
auto&` where it names the one in memory. Open the chip first, if its driver has an `open`:
before that it has no size.

A request costs one coroutine frame from the heap, and what the driver needs besides:
[spi-nor's numbers](../spi-nor/USAGE.md#what-it-costs).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The interface and the chip in memory are good for finding what a power cut does to your
code. One value has its store, and everything else that a program keeps is still written
by hand.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `class black_box {` breaks 4: a log is a page of code, and easy to get wrong. Wanted:
  `kept::log<entry> box(flash, {.name = "rides"});`.
- `vtr::task<void> create() {` breaks 4: the log takes the whole chip, and somebody has to
  make it one. Wanted: that `kept::log` shares it, in a place that it is given.
- `std::vector<std::byte> memory(step());` breaks 1: the caller pads to whole program
  units. Wanted: `co_await flash.program(place, next)`, which does.
- `vtr::lease bytes = vtr::lease::borrow(memory);` breaks 1: one write takes a vector, a
  lease and a count. Wanted: the same line as above.
- `written.status.value();` breaks 2: a request without memory comes back as a value, and
  a program that drops the result goes on as if it had been written. Wanted: a result that
  the compiler does not let you drop.
- `std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);`
  breaks 1: the chip in memory asks its user for its notebook, in the right size. Wanted:
  `flash::simulated_chip chip({.units = 2});`.
- `break; // it has no step of this number` breaks 4: each test has its own loop over the
  steps. Wanted: `flash::at_every_cut(save, look)`.
- "A filesystem, wear levelling" breaks 4: a unit that is written most wears out first.
  Wanted: a store that spreads the erases.
