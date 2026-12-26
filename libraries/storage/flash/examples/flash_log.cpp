// A lift's black box: what happened, one entry after the other, in a few erase units used in
// turn. The oldest entries make room for new ones.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/sim/world.hpp>

using vtr::flash::memory_device;

// guide: log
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
// guide: end

// The chip reads as noise at first. Then somebody says that it may go.
vtr::task<void> prepare(memory_device& flash) {
  try {
    co_await black_box(flash).start();
  } catch (const std::exception& e) {
    std::printf("%s; units erased: %llu\n", e.what(),
                static_cast<unsigned long long>(flash.stats().units_erased));
  }
  co_await black_box(flash).create();
}

// The power goes at a step of the first two rides, and again at one of the first ride after it.
vtr::task<void> first_rides(memory_device& flash, std::uint32_t cut, bool& starts_again) {
  black_box box(flash);
  co_await box.create();
  for (const std::uint32_t rides : {2u, 1u}) {
    flash.cut_at(cut);
    try {
      co_await box.start();
      for (std::uint32_t i = 0; i < rides; ++i)
        co_await box.add(i);
    } catch (const vtr::io_failure&) { // the power is off
    }
    flash.power_on();
  }
  try {
    co_await box.start();
    co_await box.add(3);
    starts_again = true;
  } catch (const std::exception&) {
    starts_again = false;
  }
}

vtr::task<void> a_day(memory_device& flash, std::uint32_t rides) {
  black_box box(flash);
  co_await box.start();
  std::uint32_t added = 0;
  try {
    for (; added < rides; ++added)
      co_await box.add(added % 7);
  } catch (const vtr::io_failure&) { // the power is off
  }
  std::printf("%3u rides", added);
}

// The power stays, and one write fails after two rides. A third follows.
vtr::task<void> a_bad_write(memory_device& flash) {
  black_box box(flash);
  co_await box.start();
  co_await box.add(1);
  co_await box.add(2);
  flash.fail_next();
  bool failed = false;
  try {
    co_await box.add(3);
  } catch (const vtr::io_failure&) {
    failed = true;
  }
  if (failed) {
    co_await box.start();
    co_await box.add(3);
  }
  std::printf("  3 rides");
}

vtr::task<void> count(memory_device& flash) {
  black_box box(flash);
  std::vector<std::uint32_t> numbers;
  for (std::uint64_t at = 0; at < flash.geometry().bytes; at = box.after(at))
    if (const entry found = co_await box.read(at); found.number != 0)
      numbers.push_back(found.number);
  std::ranges::sort(numbers);
  const bool twice = std::ranges::adjacent_find(numbers) != numbers.end();
  std::printf("; the box has %3zu entries, %u to %u%s\n", numbers.size(), numbers.front(),
              numbers.back(), twice ? ", and a number twice" : "");
}

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  static std::array<std::byte, 16384> cells{}; // 4 erase units
  static std::array<vtr::flash::unit_state, cells.size() / 16> states{};
  memory_device flash(loop, cells, states, {.program_unit = 16});
  vtr::exec::run(loop, prepare(flash), world);
  int times = 0;
  int started = 0;
  for (std::uint32_t cut = 0; cut < 10; ++cut, ++times) {
    bool again = false;
    vtr::exec::run(loop, first_rides(flash, cut, again), world);
    started += again;
  }
  std::printf("the power gone in the first rides, twice: started again %d times of %d\n", started,
              times);
  vtr::exec::run(loop, prepare(flash), world);
  // Each ride takes two steps, and an erase two more.
  for (const auto& [rides, cut] :
       {std::pair{200u, 90u}, {200u, 91u}, {300u, 9999u}, {600u, 700u}}) {
    flash.cut_at(cut);
    vtr::exec::run(loop, a_day(flash, rides), world);
    flash.power_on();
    vtr::exec::run(loop, count(flash), world);
  }
  vtr::exec::run(loop, a_bad_write(flash), world);
  vtr::exec::run(loop, count(flash), world);
  std::printf("places programmed without an erase: %llu\n",
              static_cast<unsigned long long>(flash.stats().unerased_programs));
}
