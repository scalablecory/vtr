// A station keeps its settings and its log on a card, as files that a PC can read. The test
// cuts the power at each write, a hundred times each, and starts again.
#include <array>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

using card_type = vtr::block::memory_device<>;
using drive_type = vtr::fat::drive<card_type>;

// guide: station
// Names that only this program gives. The drive has the first one in `.ours`: by it, it knows
// the station's card.
constexpr const char* settings = "/cellar-station.txt";
constexpr const char* log = "/cellar-log.txt";

// The card stays open from here on, so that a call does not look for it again. `done` counts
// the calls that have returned.
vtr::task<void> work(drive_type& drive, std::string_view wanted, int& done) {
  co_await drive.open();
  co_await drive.append(log, "started\n");
  ++done;
  co_await drive.keep(settings, wanted); // the old settings or these, never a half
  ++done;
  co_await drive.append(log, "settings changed\n");
  ++done;
  co_await drive.close();
}
// guide: end

vtr::task<bool> try_work(drive_type& drive, std::string_view wanted, int& done) {
  try {
    co_await work(drive, wanted, done);
    co_return true;
  } catch (const vtr::failure&) { // the power is off
  }
  drive.forget(); // the mount, and nothing is written
  co_return false;
}

// guide: test
// What a call has written is there once the call has returned, and until then the old is.
vtr::task<bool> right(drive_type& drive, std::string_view before, std::string_view wanted,
                      int done) {
  std::array<char, 64> memory;
  const std::optional<std::string_view> found = co_await drive.load(settings, memory);
  if (!found || (*found != wanted && (*found != before || done >= 2)))
    co_return false;
  const std::string_view lines = (co_await drive.load(log, memory)).value_or("");
  const std::string_view safe = done == 0  ? ""
                                : done < 3 ? "started\n"
                                           : "started\nsettings changed\n";
  co_return lines.starts_with(safe);
}

vtr::task<void> prepare(drive_type& drive) {
  co_await drive.erase_and_format({.label = "STATION"});
  co_await drive.keep(settings, "20 degrees\n");
}

// `media`: a card, `cache`: what it shows, `waiting`: what it has not saved yet.
void cut_the_power(std::span<std::byte> media, std::span<std::byte> cache,
                   std::span<std::byte> waiting) {
  int cuts = 0, wrong = 0;
  bool finished = false;
  for (unsigned write = 1; !finished; ++write)    // the power goes during this write
    for (unsigned seed = 0; seed < 100; ++seed) { // and this decides what it leaves
      card_type card({}, media, cache, waiting);
      drive_type drive(card, {.ours = settings});
      vtr::exec::run(prepare(drive), card);
      card.cut_power_after_writes(write, {.seed = seed});
      int done = 0;
      finished = vtr::exec::run(try_work(drive, "21 degrees\n", done), card);
      card.power_on();
      cuts += !finished;
      wrong += !vtr::exec::run(right(drive, "20 degrees\n", "21 degrees\n", done), card);
    }
  std::printf("%d power cuts, something lost %d times\n", cuts, wrong);
}
// guide: end

// guide: volume
// Lists the files with their sizes, shows the log piece by piece, whatever its length, and
// removes it when it is long. An open drive gives its volume for that.
vtr::task<void> make_room(drive_type& drive) {
  co_await drive.open();
  auto& volume = drive.volume(); // until close()
  auto place = volume.list(volume.root());
  while (const auto entry = co_await volume.next(place))
    std::printf("%8u %s\n", entry->size, std::string(entry->name_view()).c_str());

  auto file = (co_await volume.open(log, {.write = false})).value();
  std::array<std::byte, 4096> piece;
  for (std::uint64_t at = 0;;) {
    const auto [read, bytes] = co_await volume.read(file, at, vtr::lease::borrow(piece));
    if (read.value() == 0)
      break;
    std::fwrite(piece.data(), 1, *read, stdout);
    at += *read;
  }
  if (file.size > 1'000'000)
    (co_await volume.remove(log)).value();
  co_await drive.close();
}
// guide: end

// guide: repaired
// Call it after a call that wrote: the drive tells of a repair once.
void tell(drive_type& drive) {
  const auto repaired = drive.last_repair();
  if (!repaired)
    return;
  std::puts("the power went while something was written, and the card is repaired");
  if (repaired->tails != 0)
    std::printf("files that may have lost their last lines: %u\n", repaired->tails);
}
// guide: end

int main() {
  std::vector<std::byte> media(4096 * 512), cache(4096 * 512), waiting(4096 * 512);
  cut_the_power(media, cache, waiting);

  card_type card({}, media, cache, waiting); // as the last run left it
  drive_type drive(card, {.ours = settings});
  vtr::exec::run(make_room(drive), card);

  int done = 0;
  card.cut_power_after_writes(3, {.seed = 1});
  vtr::exec::run(try_work(drive, "22 degrees\n", done), card);
  card.power_on();
  vtr::exec::run(try_work(drive, "22 degrees\n", done), card);
  tell(drive);
}
