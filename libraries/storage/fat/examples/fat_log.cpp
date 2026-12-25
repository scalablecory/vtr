// The log of a station that starts again and again: each start goes on with the same card, gets
// a new file, and makes its lines safe ten at a time. A full card loses its oldest file. Then a
// test cuts its power.
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

namespace fat = vtr::fat;
using card_type = vtr::block::memory_device<>;

// guide: begin
using drive_type = fat::drive<card_type>;
using volume_type = drive_type::volume_type;

// An empty file that only this station gives a card. By it the drive knows the card again.
constexpr const char* mark = "/cellar-log.id";

vtr::task<void> begin(drive_type& drive) {
  drive.set_time({.year = 2026, .month = 12, .day = 24}); // from your clock
  co_await drive.open();                                  // until close()
  co_await drive.append(mark, "");
  const auto made = co_await drive.volume().mkdir("/log");
  if (!made && made.error() != fat::error::exists)
    made.value(); // throws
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

vtr::task<void> add(drive_type& drive, std::uint32_t number, std::string_view text) {
  for (;;) {
    try {
      co_await drive.append(path_of(number), text); // safe when it returns
      co_return;
    } catch (const vtr::out_of_space& e) { // then nothing was added
      if (!e.is(fat::error::no_space))
        throw; // it is the memory
    }
    co_await make_room(drive.volume(), number);
  }
}
// guide: end

std::string line_of(int line) { return std::to_string(line) + ",21.5\n"; }
constexpr int lines_a_start = 45;

// guide: station
vtr::task<void> station(drive_type& drive, int& safe) {
  co_await begin(drive);
  const std::uint32_t number = (co_await look_around(drive.volume())).newest + 1;
  std::string text; // what the card does not have yet
  for (int line = 1; line <= lines_a_start; ++line) {
    text += line_of(line);
    if (line % 10 != 0 && line != lines_a_start)
      continue;
    co_await add(drive, number, std::exchange(text, {}));
    safe = line;
  }
  co_await drive.close();
}
// guide: end

// guide: erase
// ERASES THE CARD. Call it when a person has said so, and never because of a failure.
vtr::task<void> erase(drive_type& drive) { co_await drive.erase_and_format({.label = "WEATHER"}); }
// guide: end

// Whether the file has the station's first `lines` lines, whatever comes after them.
vtr::task<bool> has_lines(drive_type& drive, std::uint32_t number, int lines) {
  std::string want;
  for (int line = 1; line <= lines; ++line)
    want += line_of(line);
  std::array<char, 1024> memory;
  const auto text = co_await drive.load(path_of(number), memory);
  co_return lines == 0 || (text && text->starts_with(want));
}

vtr::task<void> show(drive_type& drive) {
  co_await drive.open();
  const log_files all = co_await look_around(drive.volume());
  const auto last = (co_await drive.volume().stat(path_of(all.newest))).value();
  std::printf("files %u to %u, the last of %d-%d-%d with %u bytes\n", all.oldest, all.newest,
              1980 + (last.write_date >> 9), last.write_date >> 5 & 15, last.write_date & 31,
              last.size);
  co_await drive.close();
}

struct test_card {
  explicit test_card(std::vector<std::byte> content) : memory(std::move(content)) {}
  std::vector<std::byte> memory;
  std::vector<std::byte> cache = std::vector<std::byte>(memory.size());
  std::vector<std::byte> log = std::vector<std::byte>(65536);
  card_type card{{}, memory, cache, log};
  drive_type drive{card, {.ours = mark}};
};

// False when it threw, as when the power goes.
vtr::task<bool> worked(vtr::task<void> work, bool say) {
  try {
    co_await std::move(work);
    co_return true;
  } catch (const std::exception& e) {
    if (say)
      std::printf("%s\n", e.what());
  }
  co_return false;
}
bool run(test_card& on, vtr::task<void> work, bool say = false) {
  const bool good = vtr::exec::run(worked(std::move(work), say), on.card);
  if (!good)
    on.drive.forget(); // a station that starts again begins with nothing
  return good;
}

bool cut_the_power(const std::vector<std::byte>& after_one_start) {
  int cuts = 0, missing = 0;
  for (unsigned write = 1;; ++write)
    for (unsigned seed = 0; seed < 20; ++seed) {
      test_card test(after_one_start);
      test.card.cut_power_after_writes(write, {.seed = seed * 1000 + write});
      int safe = 0;
      run(test, station(test.drive, safe));
      if (test.card.powered()) { // the second start was over before that
        std::printf("%d power cuts: lines were missing after %d\n", cuts, missing);
        return true;
      }
      test.card.power_on();
      ++cuts;
      const bool first = vtr::exec::run(has_lines(test.drive, 1, lines_a_start), test.card);
      const bool second = vtr::exec::run(has_lines(test.drive, 2, safe), test.card);
      if (!first || !second)
        ++missing;
      if (!run(test, station(test.drive, safe)) || safe != lines_a_start) {
        std::puts("the station did not start again");
        return false;
      }
    }
}

int main() {
  int safe = 0;
  test_card card(std::vector<std::byte>(1 << 20)); // nobody has formatted it
  if (!run(card, station(card.drive, safe), true))
    std::puts("To erase it and use it for the log, press the button for ten seconds.");
  if (!run(card, erase(card.drive)) || !run(card, station(card.drive, safe)))
    return 1;
  if (!cut_the_power(card.memory))
    return 1;

  test_card small(std::vector<std::byte>(64 << 10));
  if (!run(small, erase(small.drive)))
    return 1;
  for (int start = 1; start <= 200; ++start)
    if (!run(small, station(small.drive, safe), true))
      return 1;
  std::printf("a card of 64 KB after 200 starts: ");
  return run(small, show(small.drive), true) ? 0 : 1;
}
