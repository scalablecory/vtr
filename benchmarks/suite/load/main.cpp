// load ADDRESS [options]: how many requests a second a web server answers, and how long they take.
#include "options.hpp"
#include "probe.hpp"
#include "report.hpp"
#include "server_process.hpp"
#include "share.hpp"
#include "system.hpp"
#include "worker.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

// Where the threads wait until the connections of all are open.
struct start_line {
  std::atomic<std::size_t> missing;
  std::atomic<std::int64_t> start{0}; // on the clock of all threads; 0: not yet known
};

template <class Net>
task<time::instant> everybody_ready(Net& net, start_line& line) {
  if (line.missing.fetch_sub(1) == 1)
    line.start.store((net.loop().now() + 10_ms).ns);
  while (line.start.load() == 0)
    (void)co_await net.loop().sleep_for(1_ms);
  co_return time::instant{line.start.load()};
}

template <class Net>
task<load::tally> one_part(Net& net, const load::part& mine, start_line& line) {
  load::worker<Net> work(net, mine);
  auto ready = [&] { return everybody_ready(net, line); };
  co_return co_await work.run(ready);
}

// The server that is measured, and what measures it.
struct bench {
  load::found server;
  std::optional<load::server_process> process; // when this computer shows it
  std::size_t processors = 0;                  // most that the process could keep busy so far
  std::size_t threads = 1;                     // that make the load
};

struct outcome {
  load::tally seen;
  std::optional<double> share; // of the server's processors, in the measured time
  double in_line = 0;          // load::server_use's
};

// Watches the process from `start` on for `measured`, in which this thread sleeps, and notes what
// it used. One that has ended has no share.
void watch(bench& on, std::int64_t start, std::chrono::seconds measured, outcome& out) {
  using clock = std::chrono::steady_clock; // the one of net::run's loops
  std::this_thread::sleep_until(clock::time_point(std::chrono::nanoseconds(start)));
  const auto from = clock::now();
  const auto before = on.process->until_now();
  std::this_thread::sleep_until(from + measured);
  const auto after = on.process->until_now();
  const std::chrono::duration<double, std::nano> took = clock::now() - from;
  on.processors = std::max(on.processors, on.process->processors());
  if (!before || !after || on.processors == 0)
    return;
  const auto computed = static_cast<double>((after->computed - before->computed).ns);
  // A thread that has ended took its waits with it.
  const double waited = std::max(0.0, static_cast<double>((after->waited - before->waited).ns));
  out.share = computed / (took.count() * static_cast<double>(on.processors));
  if (waited > 0)
    out.in_line = waited / (waited + computed);
}

// One run of all threads. Throws: what a thread threw; std::system_error for a thread that the
// system does not give.
outcome one_run(const load::options& what, bench& on, std::uint64_t seed) {
  const load::found& server = on.server;
  const std::size_t threads = on.threads;
  std::vector<load::part> parts(threads);
  std::vector<load::tally> seen(threads);
  std::vector<std::exception_ptr> failed(threads);
  start_line line{threads};
  std::optional<load::arrivals> due;
  if (what.rate > 0)
    due.emplace(what.rate, seed, threads);
  constexpr std::int64_t failed_start = 1; // long ago, so nobody waits
  outcome all;
  for (std::size_t i = 0; i < threads; ++i) {
    load::part& mine = parts[i];
    mine.to = server.at;
    mine.request = what.to.request();
    mine.right = &server.right;
    mine.connections = what.connections / threads + (i < what.connections % threads ? 1 : 0);
    mine.at_once = what.at_once;
    mine.due = due ? &*due : nullptr;
    mine.thread = i;
    mine.warm_up = time::seconds(what.warm_up);
    mine.measured = time::seconds(what.seconds);
    mine.thread_until_now = &load::thread_until_now;
  }
  {
    std::vector<std::jthread> running;
    for (std::size_t i = 0; i < threads; ++i)
      running.emplace_back([&, i] {
        load::wake_on_time();
        try {
          seen[i] = net::run([&](auto& net) { return one_part(net, parts[i], line); });
        } catch (...) {
          failed[i] = std::current_exception();
          // The others do not wait for this one.
          if (line.missing.fetch_sub(1) == 1)
            line.start.store(failed_start);
        }
      });
    if (on.process) {
      while (line.start.load() == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (line.start.load() != failed_start)
        watch(on, line.start.load() + time::seconds(what.warm_up).ns,
              std::chrono::seconds(what.seconds), all);
    }
  }
  for (std::size_t i = 0; i < threads; ++i) {
    if (failed[i])
      std::rethrow_exception(failed[i]);
    all.seen.add(seen[i]);
  }
  all.seen.settle();
  return all;
}

void say(std::string_view text) {
  std::fwrite(text.data(), 1, text.size(), stdout);
  std::fflush(stdout);
}

void complain(const std::string& text) { std::fprintf(stderr, "load: %s\n", text.c_str()); }

std::string percent(double share) {
  std::array<char, 32> text;
  std::snprintf(text.data(), text.size(), "%.0f %%", share * 100);
  return text.data();
}

// All runs of one load, and their table. Nothing when no right answer came.
std::optional<load::share_result> measure_runs(const load::options& what, bench& on) {
  std::vector<load::tally> runs;
  load::server_use use;
  bool any = false;
  for (std::uint32_t number = 1; number <= what.runs; ++number) {
    outcome one = one_run(what, on, number);
    any = any || one.seen.right != 0;
    if (one.share)
      use.shares.push_back(*one.share);
    use.in_line = std::max(use.in_line, one.in_line);
    if (what.runs > 1)
      say(load::run_line(what, number, one.seen));
    runs.push_back(std::move(one.seen));
  }
  if (use.shares.size() != runs.size())
    use.shares.clear(); // the server has ended, or was started again
  if (on.process)
    use.name = on.process->name();
  use.processors = on.processors;
  say(load::report(what, on.threads, on.server.right.same_content, runs, use));
  if (!any)
    return std::nullopt;
  return load::share_result{use.shares.empty() ? 0 : load::median(use.shares), std::move(runs)};
}

// How long the server is looked at for each rate that is tried, when a run is not shorter.
constexpr std::uint32_t look_seconds = 2;

// Why the server did not get to the share, as far as the last look tells.
std::string why_too_little(const load::options& look, const bench& on, const outcome& last) {
  const double busy = static_cast<double>(last.seen.used.computed.ns) /
                      (1e9 * look.seconds * static_cast<double>(on.threads));
  if (last.in_line > load::much_in_line)
    return load::in_line_text(last.in_line) +
           ". Stop other programs, or give the server processors of its own with taskset";
  if (busy > 0.7)
    return "The tool's own threads were busy for " + percent(busy) +
           " of the time: give it more --threads, or processors that the server does not use";
  return "It waited for something else than its processors: a disk, a database, a lock, or more "
         "--connections or --at-once";
}

// The rate at which the server uses `wanted` percent of its processors; nothing, and why on the
// error output, when there is none.
std::optional<double> rate_for(std::uint32_t wanted, const load::options& what, bench& on,
                               const outcome& full) {
  load::options look = what;
  look.warm_up = std::min(1U, what.warm_up);
  look.seconds = std::min(look_seconds, what.seconds);
  load::share_search search(wanted / 100.0,
                            static_cast<double>(full.seen.done_in_time) / look.seconds, // as long
                            *full.share);
  using state = load::share_search::state;
  outcome last = full;
  double most = *full.share;
  for (std::uint64_t seed = 1001; search.now() == state::looking; ++seed) {
    look.rate = search.rate();
    last = one_run(look, on, seed);
    if (!last.share) {
      complain("the server has ended");
      return std::nullopt;
    }
    say("  " + load::with_commas(static_cast<std::uint64_t>(look.rate)) +
        " requests a second: " + percent(*last.share) + "\n");
    most = std::max(most, *last.share);
    // A server that refuses many is at its end, though it answers all at once.
    search.looked(*last.share,
                  load::held(last.seen) && last.seen.went_wrong() * 50 <= last.seen.asked);
  }
  const std::string share = std::to_string(wanted) + " %";
  switch (search.now()) {
  case state::too_little:
    complain("the server does not stay at " + share + " of its " + std::to_string(on.processors) +
             (on.processors == 1 ? " processor" : " processors") + ", the most was " +
             percent(most) + ". " + why_too_little(look, on, last));
    return std::nullopt;
  case state::too_much:
    complain("the server uses more than " + share +
             " of its processors with hardly a request: it does something else as well");
    return std::nullopt;
  case state::unsettled:
    say("  The share does not settle: this is the nearest rate.\n");
    break;
  default:
    break;
  }
  return std::max(1.0, std::round(search.rate()));
}

// The load at each share that was asked for.
int measure_shares(const load::options& what, bench& on) {
  load::options most = what;
  // The warm-up is the whole one: a server may compile its code in it.
  most.seconds = std::min(look_seconds, what.seconds);
  say("Looking for the rates. The server is " + on.process->name() + ".\n");
  const outcome full = one_run(most, on, 1000);
  if (full.seen.done_in_time == 0 || !full.share) {
    complain("no right answer came, so there is no rate to find");
    return 1;
  }
  say("  as many requests as are answered, " +
      load::with_commas(full.seen.done_in_time / most.seconds) +
      " a second: " + percent(*full.share) + " of " + std::to_string(on.processors) +
      (on.processors == 1 ? " processor\n" : " processors\n"));
  std::vector<load::share_result> all;
  for (const std::uint32_t wanted : what.server_cpu) {
    const auto rate = rate_for(wanted, what, on, full);
    if (!rate)
      continue;
    load::options at = what;
    at.rate = *rate;
    at.server_cpu = {wanted};
    if (auto done = measure_runs(at, on))
      all.push_back(std::move(*done));
  }
  if (all.size() > 1)
    say(load::summary(what, all));
  return all.size() == what.server_cpu.size() ? 0 : 1;
}

int measure(const load::options& what) {
  const std::size_t room = load::most_connections();
  if (what.connections > room) {
    std::fprintf(stderr,
                 "load: this computer can hold %zu connections to one server, not %zu: more need "
                 "more ports or open files\n",
                 room, what.connections);
    return 2;
  }
  const std::size_t threads = load::threads_for(what, load::processors());
  const auto server = net::run([&](auto& net) { return load::look(net, what); });
  if (!server) {
    std::fprintf(stderr, "load: %s\n", server.error().c_str());
    return 1;
  }
  if (server->right.status >= 300)
    say("The server answers with status " + std::to_string(server->right.status) +
        ". Is it the right page?\n");
  bench on{.server = *server, .process = std::nullopt, .threads = threads};
  auto process = load::server_process::behind(server->at);
  if (process) {
    on.process = std::move(*process);
  } else if (!what.server_cpu.empty()) {
    complain(process.error());
    return 1;
  }
  if (!what.server_cpu.empty())
    return measure_shares(what, on);
  return measure_runs(what, on) ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) try {
  const auto what = load::read_options({argv + 1, static_cast<std::size_t>(argc - 1)});
  if (!what) {
    std::fprintf(stderr, "load: %s\n", what.error().c_str());
    return 2;
  }
  if (what->help) {
    say(load::help_text());
    return 0;
  }
  return measure(*what);
} catch (const std::exception& e) { // this system gives no sockets, no thread or no memory
  std::fprintf(stderr, "load: %s\n", e.what());
  return 1;
}
