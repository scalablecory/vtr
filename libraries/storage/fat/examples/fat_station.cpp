// A station keeps its settings and its log on a card, as files that a PC can read. The test
// cuts the power at each write, a hundred times each, and starts again.
#include <array>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vtr/block/at_every_cut.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>

using card_type = vtr::block::simulated_disk;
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
vtr::task<bool> right(card_type& card, int done) {
  drive_type drive(card, {.ours = settings});
  std::array<char, 64> memory;
  const std::optional<std::string_view> found = co_await drive.load(settings, memory);
  if (!found || (*found != "21 degrees\n" && (*found != "20 degrees\n" || done >= 2)))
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

vtr::task<void> one_start(card_type& card, int& done) {
  drive_type drive(card, {.ours = settings});
  done = 0;
  co_await work(drive, "21 degrees\n", done);
}

void cut_the_power(const card_type& prepared) {
  int done = 0;
  const auto tried = vtr::block::at_every_cut(
      prepared.visible(), [&](auto& card) { return one_start(card, done); },
      [&](auto& card) { return right(card, done); });
  std::printf("%d power cuts, something lost %d times\n", static_cast<int>(tried.cuts),
              static_cast<int>(tried.wrong));
}
// guide: end

// guide: look
// Lists the files with their sizes, shows the log piece by piece, whatever its length, and
// removes it when it is long.
vtr::task<void> make_room(drive_type& drive) {
  const vtr::drive::listing files = co_await drive.list("/");
  for (const vtr::drive::entry& file : files)
    std::printf("%8u %.*s\n", static_cast<unsigned>(file.size), static_cast<int>(file.name.size()),
                file.name.data());

  std::array<char, 4096> memory;
  std::uint64_t at = 0;
  while (const auto piece = co_await drive.read(log, at, memory)) { // nothing: no such file
    if (piece->empty())
      break; // its end
    std::fwrite(piece->data(), 1, piece->size(), stdout);
    at += piece->size();
  }
  if (at > 1'000'000)
    co_await drive.remove(log);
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
  card_type card({.blocks = 4096});
  drive_type drive(card, {.ours = settings});
  vtr::exec::run(prepare(drive), card);
  cut_the_power(card);

  int done = 0;
  vtr::exec::run(try_work(drive, "21 degrees\n", done), card);
  vtr::exec::run(make_room(drive), card);

  card.cut_power_after_writes(3, {.seed = 1});
  vtr::exec::run(try_work(drive, "22 degrees\n", done), card);
  card.power_on();
  vtr::exec::run(try_work(drive, "22 degrees\n", done), card);
  tell(drive);
}
