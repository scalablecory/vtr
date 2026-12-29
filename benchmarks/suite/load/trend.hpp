// Whether the values of a long run's pieces, one after the other, went up all through the run, and
// how small a rise would have gone unseen by how much they vary.
//
// The first quarter of a run counts for nothing here: a server goes on filling its pools and
// caches after a warm-up. Through the other three goes the line of Theil and Sen: its slope is the
// median of the slopes between every two pieces, so that one piece in four may be anything, as the
// one in which a database writes its pages out. The error of the slope is Kendall's, wider where
// neighbours are alike, since they say less than so many pieces that know nothing of each other.
#pragma once

#include <cstddef>
#include <optional>
#include <span>

namespace load {

// With fewer pieces nothing is said.
inline constexpr std::size_t least_pieces = 12;

struct change {
  double before = 0, after = 0;
  // By the line: its values at the beginning and at the end of the whole run. Else the medians of
  // the second quarter and of the last.
  bool by_line = true;
};

struct trend {
  std::optional<change> up;
  // A steady rise of less than this over the whole run would mostly go unnamed: a part of the
  // value for rose(), and the value's own unit for grows(). 0: nothing can be said.
  double unseen = 0;
  // For grows(): it rose by more than that, and less and less, so it may come to a stop.
  bool fades = false;
  // Without `up`: it rose by more than that near the end of the run, which then ended too early to
  // say whether it goes on.
  std::optional<change> late;
};

// The parts of itself by which a value may rise, all through a run and in its last quarter.
struct allowed_rise {
  double steady = 0, late = 0;
};
// Of values that are to stay the same: they rose by more than that. For a late rise the median of
// the last quarter has to lie beyond every piece of the second one too: what goes up and down does
// not get there by chance. For `late` each of the last pieces, a tenth of all, lies beyond every
// one before them but the first quarter.
[[nodiscard]] trend rose(std::span<const double> each, const allowed_rise& may);

// Of something that is held, as memory. Looked at are the lowest values of nine groups of pieces,
// which leaves out what a program holds until it collects its garbage. It grew by more than `least`
// and this part of itself, and as much in the later half as in the earlier one or nearly: one step
// is no growth, and pools that fill come to a stop. `late` is any other rise to the last group from
// the highest of the first five, one step in the later half too.
[[nodiscard]] trend grows(std::span<const double> each, double least, double part);

} // namespace load
