// What the looks at a server have shown, and what follows from them when it did not get to a share.
#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>

#include "options.hpp"
#include "report.hpp"
#include "run_watch.hpp"

namespace load {

// The right answers of a look, for each second of it.
[[nodiscard]] inline double a_second(const outcome& seen) {
  return static_cast<double>(seen.seen.done_in_time) / seen.seconds;
}

// The server without a set rate, looked at for some seconds, once or twice, and a machine for
// longer before anybody says what stops it.
struct full_looks {
  options look;
  outcome best;
  bool machine = false;    // bench::machine
  std::size_t threads = 1; // that make the load
  bool twice = false;
  std::size_t tried = look.connections; // look has the number of the best one, if more were tried
  // The connections with which it did the most requests a second, and how many these were.
  std::size_t quickest = look.connections;
  double most = 0;
  bool judged = false; // the longer look was made, and nothing has been learned since
  // Of all looks, also those at a set rate: the largest share, and why the first of them that shows
  // nothing sure does not (unsound()); empty: each can be believed.
  double largest = 0;
  std::string unsure = {};

  [[nodiscard]] double rate() const { return a_second(best); }
  void note(std::size_t connections, const outcome& seen) {
    if (a_second(seen) <= most)
      return;
    most = a_second(seen);
    judged = judged && connections == quickest;
    quickest = connections;
  }
  // Each look comes here, whatever becomes of it.
  void saw(std::size_t connections, const outcome& seen) {
    if (seen.share)
      largest = std::max(largest, *seen.share);
    if (!unsure.empty())
      return;
    if (!seen.dropped.empty())
      unsure = seen.dropped;
    else if (seen.share)
      unsure = unsound(seen.seen, connections);
    else
      unsure = seen.no_share.empty() ? "how much it computed is not known" : seen.no_share;
  }
  // The largest share that was seen of a server whose looks end with `at_end`.
  [[nodiscard]] double at_most(const outcome& at_end) const {
    return machine ? largest : *at_end.share;
  }

  // The part of the time for which this program's threads were busy.
  [[nodiscard]] double tool_busy(const outcome& seen) const {
    return static_cast<double>(seen.seen.used.computed.ns) /
           (1e9 * seen.seconds * static_cast<double>(threads));
  }
  // The same of the busiest of them. For a program 0: there their mean alone counts.
  [[nodiscard]] double tool_thread(const outcome& seen) const {
    return machine ? static_cast<double>(seen.seen.busiest_thread.ns) / (1e9 * seen.seconds) : 0;
  }

  // The look with the largest share, of those that led to a share: for a machine the longer one, of
  // which one on Hyper-V showed why. It did 112,845 requests a second in one short look, with a
  // core at 88.8 %, and 130,488 in the next, with that core at 88.0 %.
  [[nodiscard]] const outcome& the_most(const outcome& seen) const { return judged ? best : seen; }

  // What kept the server from the share. `last` is the look that did not get there, and `seen` the
  // one with the largest share. For a machine it is a result only when every look can be believed.
  [[nodiscard]] limit what_stopped(double wanted, const outcome& last, const outcome& seen) const {
    if (machine && !unsure.empty())
      return limit::unsure;
    const auto look_of = [](const outcome& one) {
      return server_look{*one.share, one.work.busiest, one.work.in_line};
    };
    const outcome& at_end = the_most(seen);
    return what_stops(wanted, look_of(last), look_of(at_end), tool_busy(last), last.way,
                      tool_thread(last), at_most(at_end));
  }
};

} // namespace load
