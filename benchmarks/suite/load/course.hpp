// How a long run went from its beginning to its end. A server that keeps a little of each request
// answers as well as any other in ten seconds, and is out of memory or slow after hours. So the
// measured time of a long run is cut into pieces, and what is so at the end is held against what
// was so before.
//
// The first quarter of a run counts for nothing here: a server goes on filling its pools and
// caches after a warm-up. The last quarter is compared with the second, by their medians, and a
// difference counts when the median of the last lies beyond every piece of the second: what goes
// up and down, as the memory of a program that collects its garbage, does not get there by chance.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "options.hpp"
#include "server_process.hpp"
#include "tally.hpp"

namespace load {

// Into how many pieces a run of so many seconds is cut: a multiple of 10, or 0, as of a run that
// is too short to say how it went.
[[nodiscard]] std::size_t pieces_of(std::uint32_t seconds) noexcept;

// What was seen of the server at the end of a piece, and what it used in it.
struct course_look {
  double processors = 0; // that were busy with it
  holding holds;
  std::size_t threads = 0;
  double databases = 0; // processors that were busy with the shop's databases
  std::uint64_t databases_memory = 0;
};
// Of one run. Its requests are in tally::pieces.
struct course {
  bool server = false, databases = false; // whether they were seen, else their numbers are 0
  course_look first;                      // when the measured time began; it has used nothing
  std::vector<course_look> looks;         // one for each piece
};

// The medians of the second quarter and of the last.
struct change {
  double before = 0, after = 0;
};
// Of values that are to stay the same, one for each piece: they rose by more than this part.
[[nodiscard]] std::optional<change> rose(std::span<const double> each, double by);
// Of something that is held: it grew by more than `least`, and had not stopped to, since from the
// third quarter to the last it grew at least half as much as from the second to the third.
[[nodiscard]] std::optional<change> grows(std::span<const double> each, double least);

// Of a run of this many seconds or longer, a server that still grows is a doubt. In a shorter one
// it is only told.
inline constexpr std::uint32_t long_enough_for_growth = 600;

// A table of the run in ten lines, and under it what was not the same at its end; both empty
// without pieces.
[[nodiscard]] std::string course_text(const options& what, const tally& seen, const course& its);
// The same doubts in a few words each, as flaws() has them.
[[nodiscard]] std::vector<std::string> course_flaws(const options& what, const tally& seen,
                                                    const course& its);

// What came of all requests in a part of a run, for the person who waits for its end.
struct progress {
  double until = 0;           // seconds of the measured time that are over
  double part = 0;            // and those since the last line, in which came
  std::uint64_t answers = 0;  // so many answers,
  std::int64_t waited_ns = 0; // that took so long together
};
// "  120 of 1,200 s: 12,345 requests a second, 1.23 ms on average, and the server holds 84.2 MB".
[[nodiscard]] std::string progress_text(const options& what, const progress& now,
                                        const course& its);
// For a server that ended so many seconds after the measured time had begun.
[[nodiscard]] std::string ended_text(double seconds, const course& its);

// "84.2 MB", of a million bytes each.
[[nodiscard]] std::string size_text(double bytes);

} // namespace load
