// What the person who runs the tool reads: a table of the runs, and under it what makes its
// numbers less than they seem.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "histogram.hpp"
#include "options.hpp"
#include "tally.hpp"

namespace load {

// "812,345".
[[nodiscard]] std::string with_commas(std::uint64_t value);
// A time with three digits that count, "7.42 ms"; "> 2.10 s" when the true one may be longer.
[[nodiscard]] std::string time_text(histogram::reading read);

// The run's line while others are still to come: "run 1 of 3: ...".
[[nodiscard]] std::string run_line(const options& what, std::size_t number, const tally& seen);

// What the server computed in the measured time of the runs, when the tool can see it.
struct server_use {
  std::string name;           // the program's
  std::size_t processors = 0; // that it can keep busy
  std::vector<double> shares; // of their time, from 0 to 1, one for each run; none: not seen
  // Of the time in which its threads wanted a processor, the part in which another thread had it.
  double in_line = 0;
};

// Over this part of standing in line the server's times are not its own.
inline constexpr double much_in_line = 0.05;
// "Its threads stood in line for a processor for 19 % of the time that they wanted one", without
// a stop.
[[nodiscard]] std::string in_line_text(double part);

// Whether as many requests ended in the measured time of these runs together as were due in it, in
// whatever way they ended. If not, more and more of them wait.
[[nodiscard]] bool held(const tally& all) noexcept;

// The middle one, or the mean of the two in the middle. There is at least one.
[[nodiscard]] double median(std::vector<double> values);

// The table of all runs, one tally for each. `threads` is what made the load, and
// `same_content` whether the answers' content was compared. With one value in what.server_cpu,
// what.rate was found for that share.
[[nodiscard]] std::string report(const options& what, std::size_t threads, bool same_content,
                                 std::span<const tally> runs, const server_use& server);

// A set of runs at one share of the server's processors.
struct share_result {
  double share; // that was measured, the median of the runs
  std::vector<tally> runs;
};
// The medians of several shares under each other.
[[nodiscard]] std::string summary(const options& what, std::span<const share_result> all);

} // namespace load
