// A trail camera keeps its settings and a log beside its clips. The test cuts the power at each
// write, and then lets each request to the card fail once.
#include <array>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exfat/drive.hpp>

using card_type = vtr::block::memory_device<>;
using drive_type = vtr::exfat::drive<card_type>;

// guide: camera
// Names that only this program gives. By the first one, in `.ours`, the drive knows the camera's
// own card.
constexpr const char* settings = "/foxcam-settings.txt";
constexpr const char* log = "/foxcam-log.txt";

// `done` counts the calls that have returned.
vtr::task<void> night(drive_type& drive, std::string_view wanted, int& done) {
  co_await drive.open(); // until close(); it repairs the card if the power went the last time
  co_await drive.append(log, "19:02 armed\n");
  ++done;
  co_await drive.keep(settings, wanted); // the old settings or these, never a half
  ++done;
  co_await drive.append(log, "02:41 fox\n");
  ++done;
  co_await drive.close();
}
// guide: end

vtr::task<bool> try_night(drive_type& drive, std::string_view wanted, int& done) {
  try {
    co_await night(drive, wanted, done);
    co_return true;
  } catch (const vtr::failure&) { // the power is off, or the card does not save any more
  }
  drive.forget();
  co_return false;
}

// Whether the next start finds what the night had written when `done` of its calls had returned.
vtr::task<bool> right(drive_type& drive, std::string_view wanted, int done) {
  co_await drive.open();
  std::array<char, 8192> memory;
  const std::optional<std::string_view> now = co_await drive.load(settings, memory);
  const bool kept = now && (*now == wanted || (*now == "wide\n" && done < 2));
  const std::string_view lines = (co_await drive.load(log, memory)).value_or("");
  const std::string_view safe = done == 0  ? ""
                                : done < 3 ? "19:02 armed\n"
                                           : "19:02 armed\n02:41 fox\n";
  co_await drive.close();
  co_return kept ? lines.starts_with(safe) : false;
}

vtr::task<void> prepare(drive_type& drive) {
  co_await drive.erase_and_format({.label = "FOXCAM"});
  co_await drive.keep(settings, "wide\n");
}

int main() {
  std::vector<std::byte> media(1 << 20), cache(media.size()), waiting(media.size());
  int cuts = 0, wrong = 0;
  bool finished = false;
  for (unsigned write = 1; !finished; ++write)    // the power goes during this write
    for (unsigned seed = 0; seed < 100; ++seed) { // and this decides what it leaves
      card_type card({}, media, cache, waiting);
      drive_type drive(card, {.ours = settings});
      vtr::exec::run(prepare(drive), card);
      card.cut_power_after_writes(write, {.seed = seed});
      int done = 0;
      finished = vtr::exec::run(try_night(drive, "close\n", done), card);
      card.power_on();
      cuts += !finished;
      wrong += !vtr::exec::run(right(drive, "close\n", done), card);
    }
  std::printf("%d power cuts, something lost %d times\n", cuts, wrong);

  // The next request fails, whichever it is, and the card loses what it had not saved.
  int failures = 0;
  wrong = 0;
  for (unsigned seed = 0; seed < 100; ++seed) {
    card_type card({.seed = seed}, media, cache, waiting);
    drive_type drive(card, {.ours = settings});
    vtr::exec::run(prepare(drive), card);
    vtr::exec::run(drive.open(), card);
    card.fail_next(1);
    int done = 0;
    if (!vtr::exec::run(try_night(drive, "close\n", done), card))
      ++failures;
    card.power_cut(vtr::block::lose_every_unflushed_write);
    card.power_on();
    wrong += !vtr::exec::run(right(drive, "close\n", done), card);
  }
  std::printf("100 failed requests: %d calls failed, something lost %d times\n", failures, wrong);
}
