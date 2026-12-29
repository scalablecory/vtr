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
  std::size_t processors = 0; // that it was given
  std::vector<double> shares; // of their time, from 0 to 1, one for each run; none: not seen
  // Of the time in which its threads wanted a processor, the part in which another thread had it.
  double in_line = 0;
  double busiest = 0;      // of its threads, the part of the time in which it computed
  std::size_t hidden = 0;  // sockets that listen beside its own, of processes of other users
  bool too_little = false; // it computed less than so many requests can need: somebody else did
};

// Over this part of standing in line the server's times are not its own.
inline constexpr double much_in_line = 0.05;
// A thread that is busy for this part of the time can do no more.
inline constexpr double full_thread = 0.9;
// Under this share of its processors a server is not full.
inline constexpr double full_server = 0.85;
// Whether so much computing can have been all the work for these requests. Without a pipeline each
// costs the server at least a call to read and one to write, which are more than a microsecond.
[[nodiscard]] bool believable(vtr::time::duration computed, std::uint64_t requests,
                              std::size_t at_once) noexcept;
// Whether standing in line kept a server from this share: with the processors for which it stood
// there it would have come at least half-way from `share` to `wanted`. A server that computes next
// to nothing stands in line for a large part of that, and has lost nothing by it.
[[nodiscard]] bool line_is_why(double share, double in_line, double wanted) noexcept;
[[nodiscard]] std::string too_little_text();
// "27 %".
[[nodiscard]] std::string whole_percent(double share);
// "1 processor", "4 processors".
[[nodiscard]] std::string processors_text(std::size_t count);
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

// What makes the numbers of these runs less than they seem, in a few words each: "rate not held".
// Each is told whole in report().
[[nodiscard]] std::vector<std::string> flaws(const options& what, std::size_t threads,
                                             std::span<const tally> runs, const server_use& server);

// A set of runs at one share of the server's processors, or why there is none.
struct share_result {
  std::uint32_t asked = 0; // percent
  std::string missing;     // "full at 27 % of 4 processors"; then the rest is empty
  double share = 0;        // that was measured, the median of the runs
  std::vector<tally> runs;
  std::vector<std::string> flaws;
};
// The medians of several shares of so many processors under each other.
[[nodiscard]] std::string summary(const options& what, std::size_t processors,
                                  std::span<const share_result> all);

} // namespace load
