// The log of a station that starts again and again: each start goes on with the same card, gets
// a new file, and makes its lines safe ten at a time. Then a test cuts its power.
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>

namespace fat = vtr::fat;
using card_type = vtr::block::legacy::memory_device<>;
using volume_type = fat::volume<card_type>;

// guide: begin
// Whether nothing was ever written to the card. One with a partition table, another file system
// or a damaged one is not blank.
vtr::task<bool> is_blank(card_type& card) {
  std::vector<std::byte> first(card.geometry().block_size);
  const auto read = co_await card.read_blocks(0, 1, vtr::lease::borrow(first));
  if (!read.status)
    co_return false;
  const bool all_the_same = std::ranges::all_of(first, [&](std::byte b) { return b == first[0]; });
  co_return all_the_same && (first[0] == std::byte{0} || first[0] == std::byte{0xff});
}

// Makes a card ready for the log, whatever happened to it before.
vtr::task<void> begin(volume_type& volume, card_type& card, std::span<std::byte> sectors) {
  auto mounted = co_await volume.mount(card, sectors);
  if (!mounted && mounted.error() == fat::error::not_fat && co_await is_blank(card)) {
    (co_await fat::format(card, sectors, {.label = "WEATHER"})).value();
    mounted = co_await volume.mount(card, sectors);
  }
  mounted.value();
  if (volume.needs_repair()) { // the power went while the card was in use
    std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(volume.geometry()));
    (co_await fat::repair(volume, bitmap)).value();
  }
  const auto made = co_await volume.mkdir("/log");
  if (!made && made.error() != fat::error::exists)
    made.value(); // throws
}
// guide: end

// guide: entries
vtr::task<std::vector<fat::entry_info>> entries(volume_type& volume, const char* path) {
  const fat::file directory = (co_await volume.open(path, {.write = false})).value();
  std::vector<fat::entry_info> all;
  fat::dir_cursor place = volume.list(directory);
  for (;;) {
    auto entry = co_await volume.next(place);
    if (!entry && entry.error() == fat::error::not_found)
      co_return all; // that was the last one
    all.push_back(std::move(entry).value());
  }
}
// guide: end

// guide: record
// The files are called 1.csv, 2.csv and so on.
vtr::task<std::string> next_name(volume_type& volume) {
  std::uint32_t last = 0;
  for (const fat::entry_info& entry : co_await entries(volume, "/log")) {
    const std::string name(entry.name_view());
    std::uint32_t number = 0; // stays 0 when the name begins with something else
    std::from_chars(name.data(), name.data() + name.size(), number);
    last = std::max(last, number);
  }
  co_return "/log/" + std::to_string(last + 1) + ".csv";
}

void set_day(volume_type& volume, std::chrono::year_month_day day) {
  const int years = static_cast<int>(day.year()) - 1980;
  volume.set_time(static_cast<std::uint16_t>(static_cast<unsigned>(years) << 9 |
                                             static_cast<unsigned>(day.month()) << 5 |
                                             static_cast<unsigned>(day.day())),
                  0);
}

vtr::task<void> record(volume_type& volume, int lines, int& safe) {
  const std::string name = co_await next_name(volume);
  auto file = (co_await volume.open(name, {.create = true, .exclusive = true})).value();
  std::string text; // what the card does not have yet
  for (int line = 1; line <= lines; ++line) {
    text += std::to_string(line) + ",21.5\n";
    if (line % 10 != 0 && line != lines)
      continue;
    vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(text)));
    bytes.commit(static_cast<std::uint32_t>(text.size()));
    (co_await volume.write(file, file.size, std::move(bytes))).first.value();
    (co_await volume.sync()).value();
    safe = line;
    text.clear();
  }
}
// guide: end

vtr::task<void> station(card_type& card, int& safe) {
  using namespace std::chrono_literals;
  std::vector<std::byte> sectors(8 * card.geometry().block_size);
  volume_type volume;
  co_await begin(volume, card, sectors);
  set_day(volume, 2026y / 12 / 24);
  co_await record(volume, 45, safe);
  (co_await volume.unmount()).value();
}

// Counts the lines of a file, a piece at a time.
vtr::task<void> count_lines(card_type& card, const char* path, int& lines) {
  std::vector<std::byte> sectors(8 * card.geometry().block_size), piece(100);
  volume_type volume;
  co_await begin(volume, card, sectors);
  fat::file file = (co_await volume.open(path, {.write = false})).value();
  for (std::uint64_t at = 0; at < file.size;) {
    const auto count = (co_await volume.read(file, at, vtr::lease::borrow(piece))).first.value();
    lines += static_cast<int>(std::ranges::count(std::span(piece).first(count), std::byte{'\n'}));
    at += count;
  }
  (co_await volume.unmount()).value();
}

vtr::task<void> show(card_type& card) {
  std::vector<std::byte> sectors(8 * card.geometry().block_size);
  volume_type volume;
  (co_await volume.mount(card, sectors, {.read_only = true})).value();
  for (const fat::entry_info& entry : co_await entries(volume, "/log"))
    std::printf("%4u bytes, %d-%d-%d  %s\n", entry.size, 1980 + (entry.write_date >> 9),
                entry.write_date >> 5 & 15, entry.write_date & 31,
                std::string(entry.name_view()).c_str());
  (co_await volume.unmount()).value();
}

struct test_card {
  explicit test_card(std::vector<std::byte> content) : memory(std::move(content)) {}
  std::vector<std::byte> memory;
  std::vector<std::byte> cache = std::vector<std::byte>(memory.size());
  std::vector<std::byte> log = std::vector<std::byte>(65536);
  card_type card{{}, memory, cache, log};
};

vtr::task<void> note_success(vtr::task<void> work, bool& worked) {
  try {
    co_await std::move(work);
    worked = true;
  } catch (const std::bad_expected_access<fat::error>&) { // as when the power goes
  }
}

bool run(card_type& card, vtr::task<void> work) {
  bool worked = false;
  vtr::start_detached(note_success(std::move(work), worked));
  while (card.poll()) {
  }
  return worked;
}

int main() {
  int safe = 0;
  test_card first(std::vector<std::byte>(1 << 20));
  if (!run(first.card, station(first.card, safe)))
    return 1;

  int cuts = 0, missing = 0;
  for (unsigned write = 1; write <= 1000; ++write)
    for (unsigned seed = 0; seed < 20; ++seed) {
      test_card test(first.memory);
      test.card.cut_power_after_writes(write, {.seed = seed * 1000 + write});
      safe = 0;
      run(test.card, station(test.card, safe));
      if (test.card.powered()) { // the second start was over before that
        test.card.power_on();    // calls the cut off
        const bool third = run(test.card, station(test.card, safe));
        if (!third || !run(test.card, show(test.card)))
          return 1;
        std::printf("%d power cuts: synced lines were missing after %d\n", cuts, missing);
        return 0;
      }
      test.card.power_on();
      ++cuts;
      int lines = 0;
      const bool read = run(test.card, count_lines(test.card, "/log/2.csv", lines));
      if (safe > 0 && (!read || lines < safe))
        ++missing;
      if (!run(test.card, station(test.card, safe))) {
        std::puts("the station did not start again");
        return 1;
      }
    }
}
