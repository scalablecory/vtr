// The rate for a share of a server whose share moves by itself, as that of a runtime does which
// collects garbage and compiles while it runs: from all looks together, since each single one is
// off, and how long a run has to be for its own share to say something.
//
// The looks near the rate that was found (share.hpp) lie around a line. How far they lie from it
// says how much the share moves from one second to the next. A mean over n seconds moves by the
// root of n less, when the seconds are independent; a slower movement is not seen by this, and is
// in the way of a run of any length.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include <vtr/core/panic.hpp>

namespace load {

// What a server used in one look at a rate that it held; the share is from 0 to 1.
struct share_look {
  double rate = 0, share = 0;
  std::uint32_t seconds = 1;
};

struct steady_rate {
  double rate = 0;
  double spread = 0;         // the standard deviation of the shares of single seconds, from 0 to 1
  std::uint32_t seconds = 0; // how long a run at the rate has to be
};

// So many looks near the rate say how much the share moves (MORE_LOOKS in ../suite_check.py: change
// both). With fewer, chance does.
inline constexpr std::size_t enough_looks = 8;
// Then so many longer ones at most, for the rate (LONGER_LOOKS there).
inline constexpr std::size_t longer_looks = 5;

// Whether a look is near enough to `rate` for a line: over a longer way the share is a curve.
[[nodiscard]] constexpr bool near_rate(const share_look& one, double rate) noexcept {
  return one.rate >= 0.6 * rate && one.rate <= 1.4 * rate;
}

// How far the share of the runs may be from the one that the rate was found for. ../share_cell.py
// has this and seconds_for() too: change both.
[[nodiscard]] constexpr double share_may_move(double wanted) noexcept {
  return std::clamp(0.1 * wanted, 0.01, 0.05);
}

// The seconds after which a run's share moves by a third of what it may (one standard deviation),
// but for `least` and `most`.
[[nodiscard]] inline std::uint32_t seconds_for(double spread, double wanted, std::uint32_t least,
                                               std::uint32_t most) noexcept {
  const double roots = 3 * spread / share_may_move(wanted);
  const double seconds = std::ceil(roots * roots);
  return std::max(least, seconds < most ? static_cast<std::uint32_t>(seconds) : most);
}

// By the looks near `found`, a longer one counting for more; none when there are under
// enough_looks. The rate is never outside those of the looks. A run takes from `least` to `most`
// seconds.
[[nodiscard]] inline std::optional<steady_rate> by_all_looks(std::span<const share_look> looks,
                                                             double wanted, double found,
                                                             std::uint32_t least,
                                                             std::uint32_t most) noexcept {
  VTR_ASSERT(wanted > 0 && wanted < 1 && found > 0);
  std::size_t count = 0;
  double all = 0, rate = 0, share = 0, lowest = found, highest = found;
  for (const share_look& each : looks)
    if (near_rate(each, found)) {
      ++count;
      all += each.seconds;
      rate += each.seconds * each.rate;
      share += each.seconds * each.share;
      lowest = std::min(lowest, each.rate);
      highest = std::max(highest, each.rate);
    }
  if (count < enough_looks || share <= 0)
    return std::nullopt;
  rate /= all;
  share /= all;
  double across = 0, along = 0;
  for (const share_look& each : looks)
    if (near_rate(each, found)) {
      along += each.seconds * (each.rate - rate) * (each.rate - rate);
      across += each.seconds * (each.rate - rate) * (each.share - share);
    }
  // Looks at nearly one rate say nothing of the slope, and uneven ones little. So it is not far
  // from that of a server which computes for its requests alone.
  const double plain = share / rate;
  const double slope =
      along > 0.01 * all * rate * rate ? std::clamp(across / along, plain / 3, plain * 3) : plain;
  double squares = 0;
  for (const share_look& each : looks)
    if (near_rate(each, found)) {
      const double off = each.share - share - slope * (each.rate - rate);
      squares += each.seconds * off * off;
    }
  const double spread = std::sqrt(squares / static_cast<double>(count - 2));
  return steady_rate{std::clamp(rate + (wanted - share) / slope, lowest, highest), spread,
                     seconds_for(spread, wanted, least, most)};
}

// The same, after more looks at `found`: until there are enough_looks near it, and then until they
// lasted twice as long as the run is to, since the rate is no more exact than they are. `more`
// takes the looks and whether this one is to be longer, adds it when the server held the rate, and
// returns false when there can be no other.
template <class More>
[[nodiscard]] std::optional<steady_rate>
after_more_looks(std::vector<share_look> looks, double wanted, double found, std::uint32_t least,
                 std::uint32_t most, More more) {
  const auto near = [&] {
    return static_cast<std::size_t>(std::count_if(
        looks.begin(), looks.end(), [&](const share_look& one) { return near_rate(one, found); }));
  };
  const auto lasted = [&] {
    std::uint32_t seconds = 0;
    for (const share_look& each : looks)
      seconds += near_rate(each, found) ? each.seconds : 0;
    return seconds;
  };
  // Neither goes on for ever with a server that does not hold the rate any more.
  for (std::size_t i = 0; i < enough_looks && near() < enough_looks; ++i)
    if (!more(looks, false))
      return std::nullopt;
  auto out = by_all_looks(looks, wanted, found, least, most);
  for (std::size_t i = 0; out && i < longer_looks && lasted() / 2 < out->seconds; ++i) {
    if (!more(looks, true))
      return std::nullopt;
    out = by_all_looks(looks, wanted, found, least, most);
  }
  return out;
}

} // namespace load
