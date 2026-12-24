// Target program (decision 0245, proposed): it is not built, and `fat::drive` does not exist yet.
// With `vtr::exfat` in place of `vtr::fat` it is the same program.
//
// A station keeps its settings and its log on a card, as files that a PC can read. The test
// cuts the power at each write, a hundred times each, and starts again.
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

using card_type = vtr::block::memory_device<>;
using drive_type = vtr::fat::drive<card_type>;

constexpr const char* settings = "/settings.txt";
constexpr const char* log = "/log.txt";

// The card stays open from here on, so that a call does not look for it again.
vtr::task<void> work(drive_type& drive, std::string_view wanted) {
  co_await drive.open();
  co_await drive.append(log, "started\n");
  co_await drive.keep(settings, wanted); // the old settings or these, never a half
  co_await drive.append(log, "settings changed\n");
  co_await drive.close();
}

vtr::task<bool> try_work(drive_type& drive, std::string_view wanted) {
  try {
    co_await work(drive, wanted);
    co_return true;
  } catch (const vtr::failure&) { // the power is off
  }
  drive.forget(); // the mount, and nothing is written
  co_return false;
}

vtr::task<bool> as_wanted(drive_type& drive, std::string_view one, std::string_view other) {
  std::array<char, 64> memory;
  const std::optional<std::string_view> found = co_await drive.load(settings, memory);
  co_return found && (*found == one || *found == other);
}

vtr::task<void> prepare(drive_type& drive) {
  co_await drive.erase_and_format({.label = "STATION"});
  co_await drive.keep(settings, "20 degrees\n");
}

int main() {
  int cuts = 0, wrong = 0;
  bool finished = false;
  for (unsigned write = 1; !finished; ++write)
    for (unsigned seed = 0; seed < 100; ++seed) {
      std::vector<std::byte> media(4096 * 512), cache(4096 * 512), waiting(4096 * 512);
      card_type card({}, media, cache, waiting);
      drive_type drive(card, {.ours = settings});
      vtr::exec::run(prepare(drive), card);
      card.cut_power_after_writes(write, {.seed = seed});
      finished = vtr::exec::run(try_work(drive, "21 degrees\n"), card);
      card.power_on();
      cuts += !finished;
      wrong += !vtr::exec::run(as_wanted(drive, "20 degrees\n", "21 degrees\n"), card);
    }
  std::printf("%d power cuts, settings lost %d times\n", cuts, wrong);
}
