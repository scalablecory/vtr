// The log of a station that starts again and again: each start goes on with the same card, gets
// a new file, and makes its lines safe ten at a time. A full card loses its oldest file. Then a
// test cuts its power.
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/block/slice.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/partition/partition.hpp>

namespace fat = vtr::fat;
namespace partition = vtr::partition;
using card_type = vtr::block::legacy::memory_device<>;

// guide: begin
using part_type = vtr::block::slice<card_type>;
using volume_type = fat::volume<part_type>;

struct storage {
  card_type& card;
  std::span<std::byte> sectors;  // some blocks of memory, aligned as the card wants it
  std::optional<part_type> part; // where the file system is
  volume_type volume;
};

// Mounts the FAT file system in this part of the card, if there is one.
vtr::task<bool> try_part(storage& on, std::uint64_t first, std::uint64_t count) {
  on.part.emplace(on.card, first, count);
  const auto mounted = co_await on.volume.mount(*on.part, on.sectors);
  if (!mounted && mounted.error() == fat::error::not_fat)
    co_return false;
  mounted.value(); // throws when the card does not answer
  co_return true;
}

// Mounts the first FAT file system of the card, which may be one as a whole or have partitions.
vtr::task<bool> find_volume(storage& on) {
  const vtr::io::block_geometry shape = on.card.geometry();
  vtr::lease block = vtr::lease::borrow(on.sectors.first(shape.block_size));
  const auto table = co_await partition::read_table(on.card, block);
  if (!table && table.error() == partition::error::io)
    throw std::runtime_error("the card cannot be read");
  if (!table)
    co_return false;
  if (table->k == partition::kind::none)
    co_return co_await try_part(on, 0, shape.block_count);
  for (const partition::partition_info& part : table->partitions()) {
    const bool found = co_await try_part(on, part.first, part.count);
    if (found)
      co_return true;
  }
  co_return false;
}

// Makes a card ready for the log. False: it has no FAT file system, and nothing was written.
vtr::task<bool> begin(storage& on) {
  const bool found = co_await find_volume(on);
  if (!found)
    co_return false;
  if (on.volume.needs_repair()) { // the power went while the card was in use
    std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(on.volume.geometry()));
    (co_await fat::repair(on.volume, bitmap, {.on_shared = fat::shared_clusters::copy})).value();
  }
  const auto made = co_await on.volume.mkdir("/log");
  if (!made && made.error() != fat::error::exists)
    made.value(); // throws
  co_return true;
}
// guide: end

// guide: erase
// ERASES THE CARD. Call it when a person has said so, and never because begin() said false.
vtr::task<void> erase(card_type& card, std::span<std::byte> sectors) {
  (co_await fat::format(card, sectors, {.label = "WEATHER"})).value();
}
// guide: end

// guide: numbers
// The files are called 1.csv, 2.csv and so on. 0: this is not one of them.
std::uint32_t number_of(const fat::entry_info& entry) {
  const std::string name(entry.name_view());
  std::uint32_t number = 0;
  std::from_chars(name.data(), name.data() + name.size(), number);
  const bool ours = !entry.is_dir() && number < 1'000'000'000 && // room to count on
                    name == std::to_string(number) + ".csv";
  return ours ? number : 0;
}

std::string path_of(std::uint32_t number) { return "/log/" + std::to_string(number) + ".csv"; }

struct log_files {
  std::uint32_t oldest = 0, newest = 0; // 0: there are none
};

vtr::task<log_files> look_around(volume_type& volume) {
  const fat::file directory = (co_await volume.open("/log", {.write = false})).value();
  log_files all;
  fat::dir_cursor place = volume.list(directory);
  for (;;) {
    const auto entry = co_await volume.next(place);
    if (!entry && entry.error() == fat::error::not_found)
      co_return all; // that was the last one
    const std::uint32_t number = number_of(entry.value());
    if (number == 0)
      continue;
    all.oldest = all.oldest == 0 ? number : std::min(all.oldest, number);
    all.newest = std::max(all.newest, number);
  }
}
// guide: end

// guide: room
// Removes the oldest file but `current`, the one being written. Throws when there is none.
vtr::task<void> make_room(volume_type& volume, std::uint32_t current) {
  const log_files all = co_await look_around(volume);
  if (all.oldest == 0 || all.oldest == current)
    throw std::runtime_error("the card is full, and not of this log");
  (co_await volume.remove(path_of(all.oldest))).value();
}

vtr::task<fat::file> new_file(volume_type& volume, std::uint32_t& number) {
  number = (co_await look_around(volume)).newest + 1;
  for (;;) {
    const auto file = co_await volume.open(path_of(number), {.create = true, .exclusive = true});
    if (!file && file.error() == fat::error::no_space)
      co_await make_room(volume, number);
    else if (!file && file.error() == fat::error::exists)
      ++number; // somebody else's
    else
      co_return file.value();
  }
}

vtr::task<void> add(volume_type& volume, fat::file& file, std::uint32_t number, std::string text) {
  for (;;) {
    vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(text)));
    bytes.commit(static_cast<std::uint32_t>(text.size()));
    const auto written = (co_await volume.write(file, file.size, std::move(bytes))).first;
    if (written || written.error() != fat::error::no_space) {
      written.value();
      co_return;
    }
    co_await make_room(volume, number); // a write that finds no room changes nothing
  }
}
// guide: end

std::string line_of(int line) { return std::to_string(line) + ",21.5\n"; }

// guide: record
vtr::task<void> record(volume_type& volume, int lines, int& safe) {
  std::uint32_t number = 0;
  fat::file file = co_await new_file(volume, number);
  std::string text; // what the card does not have yet
  for (int line = 1; line <= lines; ++line) {
    text += line_of(line);
    if (line % 10 != 0 && line != lines)
      continue;
    co_await add(volume, file, number, std::exchange(text, {}));
    (co_await volume.sync()).value();
    safe = line;
  }
}
// guide: end

constexpr int lines_a_start = 45;

// guide: station
vtr::task<void> station(card_type& card, int& safe) {
  alignas(4096) static std::array<std::byte, 8 * 512> sectors;
  storage on{.card = card, .sectors = sectors, .part = {}, .volume = {}};
  on.volume.set_time({.year = 2026, .month = 12, .day = 24}); // from your clock
  const bool ready = co_await begin(on);
  if (!ready) {
    std::puts("This card has no FAT file system. It may hold something else.");
    std::puts("To erase it and use it for the log, press the button for ten seconds.");
    co_return;
  }
  co_await record(on.volume, lines_a_start, safe);
  (co_await on.volume.unmount()).value();
}
// guide: end

// Whether the file has the station's first `lines` lines, whatever comes after them.
vtr::task<void> check_lines(card_type& card, std::uint32_t number, int lines, bool& good) {
  alignas(4096) static std::array<std::byte, 8 * 512> sectors;
  storage on{.card = card, .sectors = sectors, .part = {}, .volume = {}};
  std::string want;
  for (int line = 1; line <= lines; ++line)
    want += line_of(line);
  const bool ready = co_await begin(on);
  auto file = co_await on.volume.open(path_of(number), {.write = false});
  std::string text(file ? file->size : 0, ' ');
  if (!text.empty())
    (co_await on.volume.read(*file, 0, vtr::lease::borrow(std::as_writable_bytes(std::span(text)))))
        .first.value();
  good = ready && text.starts_with(want);
  (co_await on.volume.unmount()).value();
}

vtr::task<void> show(card_type& card) {
  alignas(4096) static std::array<std::byte, 8 * 512> sectors;
  storage on{.card = card, .sectors = sectors, .part = {}, .volume = {}};
  const bool ready = co_await begin(on);
  if (!ready)
    co_return;
  const log_files all = co_await look_around(on.volume);
  const auto last = (co_await on.volume.stat(path_of(all.newest))).value();
  std::printf("files %u to %u, the last of %d-%d-%d with %u bytes\n", all.oldest, all.newest,
              1980 + (last.write_date >> 9), last.write_date >> 5 & 15, last.write_date & 31,
              last.size);
  (co_await on.volume.unmount()).value();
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
  } catch (const std::runtime_error&) {
  }
}

bool run(card_type& card, vtr::task<void> work) {
  bool worked = false;
  vtr::start_detached(note_success(std::move(work), worked));
  while (card.poll()) {
  }
  return worked;
}

bool has_lines(card_type& card, std::uint32_t number, int lines) {
  bool good = false;
  return run(card, check_lines(card, number, lines, good)) && good;
}

vtr::task<void> new_card(card_type& card) {
  std::vector<std::byte> sectors(8 * 512);
  co_await erase(card, sectors);
}

bool cut_the_power(const std::vector<std::byte>& after_one_start) {
  int cuts = 0, missing = 0;
  for (unsigned write = 1;; ++write)
    for (unsigned seed = 0; seed < 20; ++seed) {
      test_card test(after_one_start);
      test.card.cut_power_after_writes(write, {.seed = seed * 1000 + write});
      int safe = 0;
      run(test.card, station(test.card, safe));
      if (test.card.powered()) { // the second start was over before that
        std::printf("%d power cuts: synced lines were missing after %d\n", cuts, missing);
        return true;
      }
      test.card.power_on();
      ++cuts;
      const bool first = has_lines(test.card, 1, lines_a_start);
      const bool second = safe == 0 || has_lines(test.card, 2, safe);
      if (!first || !second)
        ++missing;
      if (!run(test.card, station(test.card, safe)) || safe != lines_a_start) {
        std::puts("the station did not start again");
        return false;
      }
    }
}

int main() {
  int safe = 0;
  test_card card(std::vector<std::byte>(1 << 20)); // nobody has formatted it
  if (!run(card.card, station(card.card, safe)) || !run(card.card, new_card(card.card)) ||
      !run(card.card, station(card.card, safe)))
    return 1;
  if (!cut_the_power(card.memory))
    return 1;

  test_card small(std::vector<std::byte>(64 << 10));
  if (!run(small.card, new_card(small.card)))
    return 1;
  for (int start = 1; start <= 200; ++start)
    if (!run(small.card, station(small.card, safe)))
      return 1;
  std::printf("a card of 64 KB after 200 starts: ");
  return run(small.card, show(small.card)) ? 0 : 1;
}
