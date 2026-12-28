// A trail camera keeps its settings and a log beside its clips. The test cuts the power at each
// write.
#include <array>
#include <cstdio>
#include <optional>
#include <string_view>
#include <vtr/block/at_every_cut.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exfat/drive.hpp>

using card_type = vtr::block::simulated_disk;
using drive_type = vtr::exfat::drive<card_type>;

// guide: camera
// Names that only this program gives. By the first one, in `.ours`, the drive knows the camera's
// own card.
constexpr const char* settings = "/foxcam-settings.txt";
constexpr const char* log = "/foxcam-log.txt";

// `done` counts the calls that have returned.
vtr::task<void> night(card_type& card, std::string_view wanted, int& done) {
  drive_type drive(card, {.ours = settings});
  done = 0;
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

// Whether the next start finds what the night had written when `done` of its calls had returned.
vtr::task<bool> right(card_type& card, std::string_view wanted, int done) {
  drive_type drive(card, {.ours = settings});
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

vtr::task<void> prepare(card_type& card) {
  drive_type drive(card, {.ours = settings});
  co_await drive.erase_and_format({.label = "FOXCAM"});
  co_await drive.keep(settings, "wide\n");
}

int main() {
  card_type prepared({.blocks = 2048});
  vtr::exec::run(prepare(prepared), prepared);
  int done = 0;
  const auto tried = vtr::block::at_every_cut(
      prepared.visible(), [&](auto& card) { return night(card, "close\n", done); },
      [&](auto& card) { return right(card, "close\n", done); });
  std::printf("%d power cuts, something lost %d times\n", static_cast<int>(tried.cuts),
              static_cast<int>(tried.wrong));
}
