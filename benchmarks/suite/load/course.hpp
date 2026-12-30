// How a long run went from its beginning to its end. A server that keeps a little of each request
// answers as well as any other in ten seconds, and is out of memory or slow after hours. So the
// measured time of a long run is cut into pieces, and what goes one way all through them is named
// (trend.hpp), with how little of it would have gone unseen.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "options.hpp"
#include "server_process.hpp"
#include "tally.hpp"

namespace load {

// Into how many pieces a run of so many seconds is cut: a multiple of 10, or 0, as of a run that
// is too short to say how it went.
[[nodiscard]] std::size_t pieces_of(std::uint32_t seconds) noexcept;
// When so many of all `pieces` are over, in seconds. The last one ends with the run, exactly.
[[nodiscard]] double end_of_piece(std::uint32_t seconds, std::size_t pieces,
                                  std::size_t number) noexcept;

// What was seen of the server at the end of a piece, and what it used in it.
struct course_look {
  double processors = 0; // that were busy with it
  // Of the time in which threads wanted a processor, how much they stood in line for one: the
  // server's, which also wait for each other, and this program's.
  double in_line = 0, tool_in_line = 0;
  holding holds;
  std::size_t threads = 0;
  double databases = 0; // processors that were busy with the shop's databases
  std::uint64_t databases_memory = 0;
};
// Of one run. Its requests are in tally::pieces.
struct course {
  bool server = false, databases = false; // whether they were seen, else their numbers are 0
  bool lines = false;                     // whether in_line and tool_in_line are known, else 0
  course_look first;                      // when the measured time began; it has used nothing
  std::vector<course_look> looks;         // one for each piece
};

// What a server held at the end of a run, where the last look says less than several: one that
// collects its garbage has now much and now little. So the memory is the median of the last
// quarter. `last` is what a single look at the end saw, and the answer without a course.
[[nodiscard]] holding held_at_the_end(const course& its, const holding& last);

// Of a run of this many seconds or longer, a server that still grows is a doubt. In a shorter one
// it is only told.
inline constexpr double long_enough_for_growth = 600;

// A table of so many seconds in ten lines or little more, and under it the piece with the fewest
// answers, what went one way, and what may have done so unseen; all empty without pieces.
[[nodiscard]] std::string course_text(double seconds, const tally& seen, const course& its);
// The doubts of it in a few words each, as flaws() has them.
[[nodiscard]] std::vector<std::string> course_flaws(double seconds, const tally& seen,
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
// For a server that was there at the first of these moments, in seconds of the measured time, and
// not at the second. Both are 0 when it ended before that began.
[[nodiscard]] std::string ended_text(double there, double gone, const course& its);

// "84.2 MB", of a million bytes each.
[[nodiscard]] std::string size_text(double bytes);

} // namespace load
