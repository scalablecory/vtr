#include "runs.hpp"
#include "arrivals.hpp"
#include "course.hpp"
#include "http1.hpp"
#include "http2.hpp"
#include "http3.hpp"
#include "quic_way.hpp"
#include "result.hpp"
#include "secure.hpp"
#include "server_process.hpp"
#include "system.hpp"
#include "worker.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/net/run.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace load {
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

template <class Wire, class Net>
task<load::tally> one_part(Net& net, const load::part& mine, start_line& line) {
  load::worker<Net, Wire> work(net, mine);
  auto ready = [&] { return everybody_ready(net, line); };
  co_return co_await work.run(ready);
}
template <class Wire, class Net>
task<load::tally> one_secure_part(Net& net, const load::part& mine, const load::belief& whom,
                                  start_line& line) {
  load::secure_network<Net> safe(net, mine.page.host, whom, Wire::speaks);
  co_return co_await one_part<Wire>(safe, mine, line);
}
template <class Net>
task<load::tally> one_quic_part(Net& net, const load::part& mine, const load::belief& whom,
                                start_line& line) {
  load::quic_network<Net> safe(net, mine.page.host, whom, mine.at_once,
                               load::http3::common::most_of_one(mine.page, mine.right->of));
  co_return co_await one_part<load::http3>(safe, mine, line);
}
template <class Wire, class Net>
task<load::tally> part_by(Net& net, const load::part& mine, const load::belief& whom,
                          start_line& line) {
  return mine.page.secure ? one_secure_part<Wire>(net, mine, whom, line)
                          : one_part<Wire>(net, mine, line);
}

// What each thread does of this load. `seed` is another one for each run.
std::vector<load::part> parts_of(const load::options& what, const bench& on, load::arrivals* due,
                                 std::uint64_t seed) {
  std::vector<load::part> parts(on.threads);
  for (std::size_t i = 0; i < parts.size(); ++i) {
    load::part& mine = parts[i];
    mine.to = on.server.at;
    mine.addresses = what.addresses;
    mine.page = what.to;
    mine.right = &on.server.right;
    mine.seed = seed * 1024 + i; // --threads takes no more
    mine.connections = what.connections / on.threads + (i < what.connections % on.threads ? 1 : 0);
    mine.at_once = what.at_once;
    mine.due = due;
    mine.thread = i;
    mine.thread_until_now = &load::thread_until_now;
  }
  return parts;
}

// Makes the load with a thread for each part, and calls `meanwhile` with the moment at which all
// begin. Throws: what a thread threw; std::system_error for a thread that the system does not
// give.
template <class Meanwhile>
load::tally together(const load::options& what, const bench& on,
                     const std::vector<load::part>& parts, Meanwhile meanwhile) {
  const std::size_t threads = parts.size();
  std::vector<load::tally> seen(threads);
  std::vector<std::exception_ptr> failed(threads);
  start_line line{threads};
  constexpr std::int64_t failed_start = 1; // long ago, so nobody waits
  {
    std::vector<std::jthread> running;
    for (std::size_t i = 0; i < threads; ++i)
      running.emplace_back([&, i] {
        load::wake_on_time();
        try {
          seen[i] = net::run([&](auto& net) {
            switch (what.speaks) {
            case load::protocol::http3:
              return one_quic_part(net, parts[i], on.whom, line);
            case load::protocol::http2:
              return part_by<load::http2>(net, parts[i], on.whom, line);
            default:
              return part_by<load::http1>(net, parts[i], on.whom, line);
            }
          });
        } catch (...) {
          failed[i] = std::current_exception();
          // The others do not wait for this one.
          if (line.missing.fetch_sub(1) == 1)
            line.start.store(failed_start);
        }
      });
    while (line.start.load() == 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (line.start.load() != failed_start)
      meanwhile(line.start.load());
  }
  load::tally all;
  for (std::size_t i = 0; i < threads; ++i) {
    if (failed[i])
      std::rethrow_exception(failed[i]);
    all.add(seen[i]);
  }
  on.left_open = all.left_open();
  return all;
}

// The sessions of the shop that no cache can have are used once each. Throws: std::runtime_error,
// with a line for the person, when a run asked for more than there are: it was another load then.
void need_cold(const bench& on) {
  const load::scenario* const mix = on.server.right.of;
  if (mix != nullptr && mix->cold() && mix->cold()->too_few)
    throw std::runtime_error(
        "the shop's " + load::with_commas(mix->cold()->last) +
        " sessions that no cache has were used up, so the rest of the run was an easier load and "
        "is not told. Start the databases anew with more of them, as in benchmarks/suite/"
        "database.py --sessions " +
        std::to_string(std::uint64_t{mix->cold()->last} * 5));
}

// One run of all threads, measured after so many seconds of the same load: its connections are
// new, and the server that warmed up has to get used to them. A long one can end before its time
// (outcome::broken_off). Throws: as together() and need_cold().
outcome one_run(const load::options& what, const bench& on, std::uint64_t seed,
                std::uint32_t settles) {
  std::optional<load::arrivals> due;
  if (what.rate > 0)
    due.emplace(what.rate, seed, on.threads);
  std::vector<load::part> parts = parts_of(what, on, due ? &*due : nullptr, seed);
  signals threads(on.threads);
  const std::size_t pieces = load::pieces_of(what.seconds);
  for (std::size_t i = 0; i < parts.size(); ++i) {
    parts[i].settles = time::seconds(settles);
    parts[i].measured = time::seconds(what.seconds);
    parts[i].pieces = pieces;
    parts[i].looked = &threads.looked;
    if (pieces != 0) {
      parts[i].beats = &threads.pulses[i];
      parts[i].enough = &threads.enough;
    }
  }
  outcome all;
  if (on.process)
    on.process->look_up();
  if (on.databases)
    on.databases->look_up();
  all.seen = together(what, on, parts, [&](std::int64_t start) {
    watch(what, on, start + time::seconds(settles).ns, threads, all);
    threads.looked.store(true);
  });
  if (on.process && on.process->look_up()) {
    all.share.reset();
    all.holds.reset();
    all.its_course = {};
    all.no_share =
        "a process of the server began or ended in the run, so its work was not seen whole";
  } else if (!all.share && on.machine) {
    all.no_share = load::said_late_text(what.seconds);
  } else if (!all.share && on.process) {
    all.no_share = "the server has ended, or this program was not let see all of its work";
  }
  if (on.databases && on.databases->look_up())
    all.databases_share.reset(); // of not all of them
  if (!all.broken_off.empty()) {
    all.seen.pieces.resize(all.looked_at);
    return all;
  }
  need_cold(on);
  all.seen.settle();
  return all;
}

// One run, as one_run(), with what the shop's databases say of it added to `use`.
outcome one_counted_run(const load::options& what, const bench& on, std::uint32_t number,
                        load::server_use& use) {
  const std::uint32_t settles = load::settles(on.before, what.warm_up);
  const load::scenario* const mix = on.server.right.of;
  if (mix == nullptr || !mix->cold())
    return one_run(what, on, number, settles);
  const load::shop_counts before = counts();
  const std::uint64_t left_open = on.left_open;
  outcome out = one_run(what, on, number, settles);
  if (!out.broken_off.empty())
    return out;
  const load::shop_counts after = counts();
  for (std::string& each : load::not_kept(*mix, out.seen, before, after, left_open))
    use.not_kept.push_back((what.runs > 1 ? "after run " + std::to_string(number) + ": " : "") +
                           std::move(each));
  use.cache.push_back(load::use_of_cache(*mix, out.seen, before, after, left_open,
                                         what.connections * what.at_once));
  if (load::pieces_of(what.seconds) != 0)
    use.growth_text += (use.growth_text.empty() ? "" : "\n") +
                       (what.runs > 1 ? "Run " + std::to_string(number) + ": " : std::string()) +
                       load::growth_text(before, after);
  use.cache_text = load::cache_text(use.cache);
  use.cache_doubt = load::cache_doubt(use.cache, settles + what.seconds + 3);
  return out;
}

} // namespace

void complain(const std::string& text) { std::fprintf(stderr, "load: %s\n", text.c_str()); }

outcome one_look(const load::options& look, const bench& on, std::uint64_t seed,
                 std::uint32_t settles) {
  outcome out = one_run(look, on, seed, settles);
  std::string dropped;
  for (int more = 2; out.said_late && more != 0; --more) {
    if (dropped.empty())
      dropped = load::unsound(out.seen, look.connections);
    out = one_run(look, on, seed, settles);
  }
  out.dropped = std::move(dropped);
  out.seconds = look.seconds;
  return out;
}

load::warmth warm(const load::options& what, const bench& on) {
  if (what.warm_up == 0)
    return {};
  say("Warming the server up for " + std::to_string(what.warm_up) +
      " s, and for longer while its last seconds still differ from those before them.\n");
  load::warm_up judge(what.warm_up);
  std::optional<load::arrivals> due;
  if (what.rate > 0)
    due.emplace(what.rate, 999, on.threads);
  signals threads(on.threads);
  std::vector<load::part> parts = parts_of(what, on, due ? &*due : nullptr, 999);
  for (std::size_t i = 0; i < parts.size(); ++i) {
    parts[i].measured = time::seconds(86'400); // it ends when it is enough
    parts[i].warms = true;
    parts[i].beats = &threads.pulses[i];
    parts[i].enough = &threads.enough;
  }
  (void)together(what, on, parts, [&](std::int64_t start) {
    std::uint64_t answers = 0;
    std::int64_t waited = 0;
    for (std::chrono::steady_clock::time_point until{std::chrono::nanoseconds(start)};
         !judge.over();) {
      until += std::chrono::seconds(1);
      std::this_thread::sleep_until(until);
      const auto [all_answers, all_waited] = threads.sum();
      judge.second(all_answers - std::exchange(answers, all_answers),
                   all_waited - std::exchange(waited, all_waited));
    }
    threads.enough.store(true);
  });
  return judge.so_far();
}

bool believable(const load::options& what, const outcome& one) {
  return load::believable(one.work.computed, one.seen.done_in_time, what.at_once);
}

std::string odd_processors(const load::options& what, const bench& on) {
  if (what.server_processors != 0 || !on.process)
    return "";
  const load::allowance now = on.process->processors();
  if (now.all == 0 || (now.threads_agree && now.all == on.processors))
    return "";
  return load::odd_processors_text(on.process->name(), on.processors, now.all);
}

load::shop_counts counts() {
  auto now = load::count_shop();
  if (!now)
    throw std::runtime_error(now.error());
  return *std::move(now);
}

std::string too_few_cold(const load::options& what, const load::scenario* mix, double rate,
                         std::uint32_t warms) {
  if (mix == nullptr || !mix->cold() || what.mix.name == "login")
    return "";
  const load::scenario::cold_use has = *mix->cold();
  const std::uint32_t left = has.last + 1 - has.next;
  const bool all = what.mix.name == "logout";
  const std::uint64_t seconds =
      std::uint64_t{what.seconds + load::settles({}, what.warm_up)} * what.runs + (all ? warms : 0);
  const double needs = std::max(
      1.0, std::ceil(rate * (all ? 1 : load::cold_in_100 / 100.0) * static_cast<double>(seconds)));
  if (needs <= left)
    return "";
  const auto count = static_cast<std::uint64_t>(needs);
  return "this needs " + load::with_commas(count) +
         " sessions of the shop that no cache has, and of " + load::with_commas(has.last) +
         " there are " + load::with_commas(left) +
         " left. Start the databases anew, with more of them if you need them: "
         "benchmarks/suite/database.py --sessions " +
         std::to_string(std::max<std::uint64_t>(count + count / 5, load::cold_line().last));
}

std::optional<load::share_result> measure_runs(const load::options& what, const bench& on) {
  // Told now, and not when a long run has used up what there was.
  if (const std::string why =
          too_few_cold(what, on.server.right.of, what.rate > 0 ? what.rate : on.before.a_second, 0);
      !why.empty())
    throw std::runtime_error(why);
  std::vector<load::tally> runs;
  load::server_use use;
  use.datagrams_lost = 0;
  bool any = false;
  std::optional<load::end_on_request> until_asked;
  if (load::pieces_of(what.seconds) != 0)
    until_asked.emplace();
  std::optional<outcome> broken;
  for (std::uint32_t number = 1; number <= what.runs; ++number) {
    outcome one = one_counted_run(what, on, number, use);
    if (!one.broken_off.empty()) {
      broken = std::move(one);
      break;
    }
    any = any || one.seen.right != 0;
    if (one.share) {
      use.shares.push_back(*one.share);
      use.busiest.push_back(one.work.busiest);
      if (on.machine)
        use.cores.push_back(std::move(one.work.threads));
      if (one.work.machine)
        use.did.emplace_back(one.work.seconds, std::move(*one.work.machine));
      if (!believable(what, one))
        use.unknown = load::too_little_text();
    }
    if (one.way)
      use.ways.push_back(*one.way);
    if (!one.no_share.empty())
      use.unknown = one.no_share;
    if (use.unknown.empty()) // a thread may have come with the load
      use.unknown = odd_processors(what, on);
    use.in_line = std::max(use.in_line, one.work.in_line);
    if (!one.datagrams_lost || !use.datagrams_lost)
      use.datagrams_lost.reset();
    else
      *use.datagrams_lost += *one.datagrams_lost;
    if (one.holds)
      use.holds.push_back(*one.holds);
    if (one.databases_share)
      use.databases_shares.push_back(*one.databases_share);
    if (one.databases_share)
      use.databases_busiest.push_back(one.databases_busiest);
    use.courses.push_back(std::move(one.its_course));
    if (what.runs > 1)
      say(load::run_line(what, number, one.seen));
    runs.push_back(std::move(one.seen));
  }
  until_asked.reset();
  if (use.shares.size() != runs.size() || !use.unknown.empty()) {
    use.shares.clear(); // the server has ended, or was started again, or is somebody else
    use.holds.clear();
  }
  if (use.databases_shares.size() != runs.size()) {
    use.databases_shares.clear();
    use.databases_busiest.clear();
  }
  use.databases_processors = on.databases_processors;
  use.name = on.name();
  use.machine = on.machine;
  if (on.process)
    use.hidden = on.process->hidden();
  use.processors = on.processors;
  use.before = on.before;
  load::options made = what;
  made.runs = static_cast<std::uint32_t>(runs.size());
  std::string text;
  load::share_result out;
  if (!runs.empty()) {
    text = load::report(made, on.threads, on.server.right.same_content, runs, use);
    out.flaws = load::flaws(made, on.threads, runs, use);
  }
  if (broken) {
    text += "\n" + load::broken_text(*broken, runs.size() + 1);
    out.flaws.push_back("a run ended before its time: " + broken->broken_off);
  }
  say(text);
  if (on.loads != nullptr) {
    on.loads->push_back(load::kept::of(made, on.threads, runs, use, std::move(text), out.flaws));
    if (broken)
      load::kept::add_broken(on.loads->back(), broken->broken_off, broken->seen,
                             broken->its_course);
  }
  if (broken) {
    complain(broken->broken_off);
    out.runs = std::move(runs);
    out.missing = "a run ended before its time";
    out.failed = out.ended = true;
    return out;
  }
  if (!any)
    return std::nullopt;
  if (!what.server_cpu.empty() && use.shares.empty())
    out.missing = "how much it computed is not known";
  out.share = use.shares.empty() ? 0 : load::median(use.shares);
  out.busiest = use.shares.empty() ? 0 : load::median(use.busiest);
  const bool any_wrong =
      std::ranges::any_of(runs, [](const load::tally& its) { return its.went_wrong() != 0; });
  out.failed = !use.not_kept.empty() || (on.machine && (any_wrong || !use.cache_doubt.empty()));
  if (!what.server_cpu.empty() && !out.failed && out.missing.empty()) {
    out.missing = load::missed_by_the_way(made, on.threads, runs, use);
    out.by_way = !out.missing.empty();
  }
  out.runs = std::move(runs);
  return out;
}

} // namespace load
