// What is measured and by what, and the thread that watches a run while others make its load: it
// looks at the server and at the shop's databases, and ends a long run that cannot go on.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "course.hpp"
#include "options.hpp"
#include "probe.hpp"
#include "report.hpp"
#include "result.hpp"
#include "secure.hpp"
#include "server_process.hpp"
#include "tally.hpp"
#include "worker.hpp"

namespace load {

// To the person who waits, at once.
void say(std::string_view text);

// The server that is measured, and what measures it.
struct bench {
  found server;
  belief whom;                                   // for https
  std::optional<server_process> process;         // when this computer shows it
  bool machine = false;                          // else: it has no system, and says it itself
  std::optional<server_process> databases = {};  // the shop's, when they are the same user's
  std::size_t databases_processors = 0;          // on which those may run
  std::size_t processors = 0;                    // that the server was given, from the start on
  std::size_t threads = 1;                       // that make the load
  warmth before = {};                            // how the warm-up went, before all runs and looks
  std::vector<kept::load_runs>* loads = nullptr; // for --result
  // Of the last load, warm-up or run: tally::left_open. Only the thread of main() uses it.
  mutable std::uint64_t left_open = 0;

  // "vtr-shop (process 4711)"; empty: nobody knows who serves.
  [[nodiscard]] std::string name() const;
  // What the server computed so far. Nothing: it has ended, or nobody knows.
  [[nodiscard]] std::optional<server_times> until_now(const options& what) const;
};

// What the threads of a long run tell while they work, what ends it before its time, and in every
// run whether the server has been looked at, so that the connections may end.
struct signals {
  explicit signals(std::size_t threads) : pulses(threads) {}
  std::vector<pulse> pulses;
  std::atomic<bool> enough{false};
  std::atomic<bool> looked{false};

  // The answers so far, and their times together.
  [[nodiscard]] std::pair<std::uint64_t, std::int64_t> sum() const noexcept {
    std::pair<std::uint64_t, std::int64_t> all{0, 0};
    for (const pulse& each : pulses) {
      all.first += each.answers.load(std::memory_order_relaxed);
      all.second += each.waited_ns.load(std::memory_order_relaxed);
    }
    return all;
  }
};

struct outcome {
  tally seen;
  std::uint32_t seconds = 0;    // that were measured; one_look() alone says it
  std::optional<holding> holds; // of the server, at the end
  course its_course;            // of a long run
  // Why a long run ended before its time. Then `seen` has nothing but the pieces that were over,
  // `looked_at` of them in the first `lasted` seconds.
  std::string broken_off;
  std::size_t looked_at = 0;
  double lasted = 0;
  std::optional<double> share; // of the server's processors, in the measured time
  server_work work;            // when there is a share
  bool said_late = false;      // there is none, since a machine told its work too late, or never
  std::string no_share;        // why there is none, of a server that is seen
  std::string dropped;         // of the tries that one_look() made again: why one is unsound()
  // Of the databases' processors, the same, and of their threads the busiest, as of one processor.
  std::optional<double> databases_share;
  double databases_busiest = 0;
  std::optional<std::uint64_t> datagrams_lost; // as server_use's
  std::optional<device_look> way; // to a machine, in the measured time; none: nobody told it
};

// The course of a run that ended before its time, of this number, and that it is in no number
// above.
[[nodiscard]] std::string broken_text(const outcome& run, std::size_t number);

// While there is one, Ctrl+C is a wish that watch() sees; the second one ends the program, as
// without it. Only the thread of main() has one, and one at a time.
class end_on_request {
public:
  end_on_request();
  end_on_request(const end_on_request&) = delete;
  end_on_request& operator=(const end_on_request&) = delete;
  ~end_on_request();
  [[nodiscard]] static bool asked() noexcept;

private:
  void (*before_)(int);
};

// Watches the server from `start` on, on the clock of net::run's loops, for the measured time, in
// which this thread sleeps, and notes what it used and lost. One that has ended has no share. A
// long run is told as it goes, and ends early when the server has ended, the person wants it or
// the cold sessions are used up; for that last one there is no word in `out`.
void watch(const options& what, const bench& on, std::int64_t start, signals& threads,
           outcome& out);

} // namespace load
