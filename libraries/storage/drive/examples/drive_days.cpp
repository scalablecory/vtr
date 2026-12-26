// A weather station writes a file a day, removes the oldest ones when the card gets full, and shows
// the newest, whatever its length. The card is a small piece of memory, and the days are short.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

// guide: days
constexpr const char* directory = "/weather";

// Files from other people can lie there too: ours have such names.
bool is_a_day(const vtr::drive::entry& file) {
  return !file.is_directory && file.name.size() == 14 && file.name.ends_with(".csv") &&
         file.name[4] == '-' && file.name[7] == '-';
}

// Removes the oldest days until `bytes` are free, but not the last one.
vtr::task<void> make_room(auto& drive, std::uint64_t bytes) {
  vtr::drive::listing files = co_await drive.list(directory); // empty when it is not there
  std::ranges::sort(files, {}, &vtr::drive::entry::name);
  auto days = std::ranges::count_if(files, is_a_day);
  for (const vtr::drive::entry& file : files) {
    if (!is_a_day(file))
      continue;
    if (days-- <= 1 || co_await drive.free_bytes() >= bytes)
      co_return;
    co_await drive.remove(std::string(directory) + "/" + std::string(file.name));
    std::printf("removed %.*s\n", static_cast<int>(file.name.size()), file.name.data());
  }
}

vtr::task<void> write_down(auto& drive, const std::string& day, const std::string& line) {
  co_await make_room(drive, 100'000);
  co_await drive.make_directory(directory); // does nothing when it is there
  co_await drive.append(std::string(directory) + "/" + day + ".csv", line);
}

// Shows a file of any length, in pieces of the memory's size.
vtr::task<void> show(auto& drive, const std::string& path) {
  std::array<char, 512> memory;
  std::uint64_t at = 0;
  while (const auto piece = co_await drive.read(path, at, memory)) { // nothing: no such file
    if (piece->empty())
      break; // its end
    std::printf("%.*s", static_cast<int>(piece->size()), piece->data());
    at += piece->size();
  }
}
// guide: end

using card_type = vtr::block::memory_device<>;

// The station's time. On a board it is the clock that somebody has set.
struct station_clock {
  std::uint64_t ms = 1'798'264'800'000; // 26 December 2026, 06:00 UTC
  std::uint64_t unix_ms() const noexcept { return ms; }
};

vtr::task<void> station(auto& drive, station_clock& clock) {
  try {
    co_await drive.erase_and_format(); // as a card comes from the shop
    std::string newest;
    for (int day = 26; day <= 31; ++day, clock.ms += 86'400'000) {
      newest = "2026-12-" + std::to_string(day);
      co_await write_down(drive, newest, std::string(60'000, '.') + "\n06:00,-2.5 C\n");
    }
    const auto files = co_await drive.list(directory);
    for (const vtr::drive::entry& file : files)
      std::printf("%.*s %llu bytes, changed on %d-%02u-%02u\n", static_cast<int>(file.name.size()),
                  file.name.data(), static_cast<unsigned long long>(file.size), file.changed.year,
                  file.changed.month, file.changed.day);
    co_await drive.append("/weather/today.txt", "-2.5 C at six\n");
    co_await show(drive, "/weather/today.txt");
  } catch (const vtr::failure& e) {
    std::printf("%s\n", e.what());
  }
}

int main() {
  std::vector<std::byte> memory(400'000 / 512 * 512);
  card_type card({.volatile_cache = false}, memory, {}, {});
  station_clock clock;
  // guide: clock
  vtr::fat::drive drive(card, clock, {.ours = "/weather-station.txt", .minutes_east = 60});
  // guide: end
  vtr::exec::run(station(drive, clock), card);
}
