// load ADDRESS [options]: how many requests a second a web server answers, and how long they take.
#include "built.hpp"
#include "cold.hpp"
#include "course.hpp"
#include "http1.hpp"
#include "http2.hpp"
#include "http3.hpp"
#include "kept_work.hpp"
#include "machine_times.hpp"
#include "options.hpp"
#include "probe.hpp"
#include "quic_way.hpp"
#include "report.hpp"
#include "result.hpp"
#include "run_watch.hpp"
#include "secure.hpp"
#include "server_process.hpp"
#include "share.hpp"
#include "steady_rate.hpp"
#include "system.hpp"
#include "worker.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <exception>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;
using load::bench;
using load::outcome;
using load::say;
using load::signals;

namespace {

void complain(const std::string& text) { std::fprintf(stderr, "load: %s\n", text.c_str()); }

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
  all.seen = together(what, on, parts, [&](std::int64_t start) {
    watch(what, on, start + time::seconds(settles).ns, threads, all);
    threads.looked.store(true);
  });
  if (!all.broken_off.empty()) {
    all.seen.pieces.resize(all.looked_at);
    return all;
  }
  need_cold(on);
  all.seen.settle();
  return all;
}

// The same, to look for a rate: up to three times, until a machine tells its work in time.
outcome one_look(const load::options& look, const bench& on, std::uint64_t seed,
                 std::uint32_t settles) {
  outcome out = one_run(look, on, seed, settles);
  for (int more = 2; out.said_late && more != 0; --more)
    out = one_run(look, on, seed, settles);
  return out;
}

// Puts the load on the server until it is steady (warm_up.hpp). Throws: as together().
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

// Whether the server's processes can have done the work of this run.
bool believable(const load::options& what, const outcome& one) {
  return load::believable(one.work.computed, one.seen.done_in_time, what.at_once);
}

// Why nobody can say how many processors the server was given, by its threads of now; empty when
// they are those of the start, or the person has said it.
std::string odd_processors(const load::options& what, const bench& on) {
  if (what.server_processors != 0 || !on.process)
    return "";
  const load::allowance now = on.process->processors();
  if (now.all == 0 || (now.threads_agree && now.all == on.processors))
    return "";
  return load::odd_processors_text(on.process->name(), on.processors, now.all);
}

// What the shop's databases hold now. Throws: std::runtime_error, with a line for the person, when
// they cannot be asked.
load::shop_counts counts() {
  auto now = load::count_shop();
  if (!now)
    throw std::runtime_error(now.error());
  return *std::move(now);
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

// Why the sessions that are left are not enough for all runs at this rate; empty when they are.
// The warm-up of `logout` needs them too: `warms` are its seconds, when it is still to come. It
// may last for longer.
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

// All runs of one load, and their table. Nothing when no right answer came. Throws: as one_run();
// std::runtime_error, with a line for the person, when there are too few cold sessions.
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
      if (!believable(what, one))
        use.unknown = load::too_little_text();
    }
    if (one.said_late)
      use.unknown = load::said_late_text(what.seconds);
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
  out.runs = std::move(runs);
  out.failed = !use.not_kept.empty();
  return out;
}

// How long the server is looked at for each rate that is tried, when a run is not shorter.
constexpr std::uint32_t look_seconds = 2;

// The server without a set rate, looked at for look_seconds, once or twice.
struct full_looks {
  load::options look;
  outcome best;
  bool twice = false;
  std::size_t tried = look.connections; // look has the number of the best one, if more were tried
  [[nodiscard]] double rate() const {
    return static_cast<double>(best.seen.done_in_time) / look.seconds;
  }
};
void say_full(const full_looks& full, const bench& on) {
  say("  as many requests as are answered, " +
      load::with_commas(static_cast<std::uint64_t>(full.rate())) + " a second: " +
      load::whole_percent(*full.best.share) + " of " + load::processors_text(on.processors) + "\n");
}

void say_look(const load::options& look, const outcome& seen) {
  say("  " + load::with_commas(static_cast<std::uint64_t>(look.rate)) +
      " requests a second: " + load::percent(*seen.share) + "\n");
}

// The search for the rate of one share.
struct finding {
  std::optional<double> rate;
  std::string rough;    // what makes it less exact, when something does
  std::string missing;  // when there is none: why, for the summary
  bool servers = false; // it is the server that has no such rate, not this measurement that failed
  std::uint32_t seconds = 0; // how long a run has to be; 0: as long as was asked for
};

// The part of the time for which this program's threads were busy.
double tool_busy(const load::options& look, const bench& on, const outcome& seen) {
  return static_cast<double>(seen.seen.used.computed.ns) /
         (1e9 * look.seconds * static_cast<double>(on.threads));
}

// What kept the server from the share. `most` is the look with the largest share.
load::limit what_stopped(std::uint32_t wanted, const load::options& look, const bench& on,
                         const outcome& last, const outcome& most) {
  const auto look_of = [](const outcome& one) {
    return load::server_look{*one.share, one.work.busiest, one.work.in_line};
  };
  return load::what_stops(wanted / 100.0, look_of(last), look_of(most), tool_busy(look, on, last));
}

// For a server that waited, and did not get to the share: looks at it with more and more
// connections, until it is clearly over the share or something else than waiting stops it. Whether
// it used more of its processors with any number of them; `full` has the best then, and the shares
// after this one begin there.
bool with_more_connections(std::uint32_t wanted, const load::options& what, const bench& on,
                           full_looks& full) {
  bool better = false;
  while (const auto more = load::more_connections(full.tried)) {
    full.tried = *more;
    load::options look = full.look;
    look.connections = *more;
    outcome seen = one_look(look, on, 1000, load::settles(on.before, what.warm_up));
    if (!seen.share || seen.seen.done_in_time == 0)
      break;
    say("  The server waited. With " + load::with_commas(*more) + " connections it uses " +
        load::whole_percent(*seen.share) + " of " + load::processors_text(on.processors) + ".\n");
    if (*seen.share <= *full.best.share)
      continue;
    better = true;
    full.look = look;
    full.best = std::move(seen);
    full.twice = false;
    if (what_stopped(wanted, look, on, full.best, full.best) != load::limit::elsewhere)
      break;
  }
  return better;
}

// Why the server did not get to the share, as far as the last look tells. `most` is the look with
// the largest share, and `tried` the most connections that any had.
finding too_little(std::uint32_t wanted, const load::options& look, const bench& on,
                   const outcome& last, const outcome& most, std::size_t tried) {
  const double busy = tool_busy(look, on, last);
  const std::string reached =
      load::percent(*most.share) + " of " + load::processors_text(on.processors);
  const std::string begin = "the server does not stay at " + std::to_string(wanted) +
                            " %. The most was " + reached + ". ";
  const std::string up_to = "ith up to " + load::with_commas(tried) + " connections";
  finding out;
  const load::limit why = what_stopped(wanted, look, on, last, most);
  switch (why) {
  case load::limit::thread:
  case load::limit::processors:
    out.servers = true;
    // Each look that can come here is as long as the others.
    out.missing = load::not_reached_text(
        *most.share, on.processors, static_cast<double>(most.seen.done_in_time) / look.seconds, why,
        on.machine ? std::optional(most.work.busiest_one) : std::nullopt);
    say(load::full_text(wanted, *most.share, on.processors, why));
    break;
  case load::limit::line:
    complain(begin + load::in_line_text(last.work.in_line) +
             ". Stop other programs, or give the server processors of its own with taskset");
    out.missing = "the server stood in line for its processors";
    break;
  case load::limit::tool:
    complain(begin + "The tool's own threads were busy for " + load::whole_percent(busy) +
             " of the time: give it more --threads, or processors that the server does not use");
    out.missing = "the tool was busy";
    break;
  case load::limit::elsewhere:
    complain(begin + "W" + up_to +
             " it waited for something else than its processors: a disk, a database, a lock, or "
             "more --at-once");
    out.missing = "at most " + reached + ", w" + up_to + ": it waited for something else";
    break;
  case load::limit::held_up:
    complain(load::held_up_text(wanted, *most.share, on.processors));
    out.missing = "it was held up, and is not full";
    break;
  }
  return out;
}

// Whether a server could go on so. One that refuses many is at its end, though it answers all at
// once.
bool keeps_up(const load::tally& seen) {
  return load::held(seen) && seen.went_wrong() * 50 <= seen.asked;
}

// With --seconds-at-most: the rate by all `looks` together and by more of them, and how long the
// runs have to be.
void steady(finding& found, std::uint32_t wanted, const load::options& what, load::options look,
            const bench& on, std::vector<load::share_look> looks) {
  const std::uint32_t usual = look.seconds;
  look.rate = *found.rate;
  std::uint64_t seed = 2001;
  const auto its = load::after_more_looks(
      std::move(looks), wanted / 100.0, *found.rate, what.seconds, what.seconds_at_most,
      [&](std::vector<load::share_look>& all, bool longer) {
        look.seconds = usual * (longer ? 4 : 1);
        const outcome last = one_look(look, on, seed++, std::min(1U, what.warm_up));
        if (!last.share)
          return false; // it has ended, which the run will tell
        say_look(look, last);
        if (keeps_up(last.seen))
          all.push_back({look.rate, *last.share, look.seconds});
        return true;
      });
  if (!its)
    return;
  found.rate = std::max(1.0, std::round(its->rate));
  found.seconds = its->seconds;
  say("  By all looks near it the rate is " +
      load::with_commas(static_cast<std::uint64_t>(*found.rate)) +
      ". From one second to the next the share moves by " + load::percent(its->spread) +
      " of the processors (standard deviation), so a run takes " + std::to_string(found.seconds) +
      " s.\n");
}

// The rate at which the server uses `wanted` percent of its processors.
finding rate_for(std::uint32_t wanted, const load::options& what, const bench& on,
                 full_looks& full) {
  load::share_search search(wanted / 100.0, full.rate(), *full.best.share);
  using state = load::share_search::state;
  if (search.now() == state::full_again) {
    if (!std::exchange(full.twice, true)) {
      outcome again = one_look(full.look, on, 1000, load::settles(on.before, what.warm_up));
      if (again.share && again.seen.done_in_time != 0 && *again.share > *full.best.share)
        full.best = std::move(again);
      say_full(full, on);
    }
    search.looked_full(full.rate(), *full.best.share);
  }
  load::options look = full.look;
  outcome last = full.best;
  outcome most = full.best;
  std::vector<load::share_look> looks; // at rates that were held
  for (std::uint64_t seed = 1001; search.now() == state::looking; ++seed) {
    look.rate = search.rate();
    look.seconds = full.look.seconds * (search.longer() ? 4 : 1);
    last = one_look(look, on, seed, std::min(1U, what.warm_up));
    if (!last.share) {
      const std::string why =
          on.machine ? load::said_late_text(look.seconds) : "the server has ended";
      complain(why);
      return {std::nullopt, "", why, false};
    }
    say_look(look, last);
    if (*last.share > *most.share)
      most = last;
    const bool held = keeps_up(last.seen);
    if (held)
      looks.push_back({look.rate, *last.share, look.seconds});
    search.looked(*last.share, held);
  }
  finding out;
  switch (search.now()) {
  case state::too_little:
    // Each time with more connections, so it ends.
    if (what_stopped(wanted, look, on, last, most) == load::limit::elsewhere &&
        with_more_connections(wanted, what, on, full))
      return rate_for(wanted, what, on, full);
    return too_little(wanted, look, on, last, most, full.tried);
  case state::too_much:
    complain("the server uses more than " + std::to_string(wanted) +
             " % of its processors with hardly a request: it does something else as well");
    return {std::nullopt, "", "more is used with hardly a request", false};
  case state::unsettled:
    say("  The share does not settle: this is the nearest rate.\n");
    out.rough = "its share did not settle";
    break;
  default:
    out.rough = load::rough_rate(search.rate_of_a_point());
    if (!out.rough.empty())
      say("  Here " + out.rough + ", so the rate is only as exact as that.\n");
    break;
  }
  out.rate = std::max(1.0, std::round(search.rate()));
  out.servers = true;
  if (what.seconds_at_most != 0)
    steady(out, wanted, what, full.look, on, std::move(looks));
  return out;
}

// The load at each share that was asked for.
int measure_shares(const load::options& what, const bench& on) {
  full_looks full{.look = what, .best = {}};
  full.look.seconds = std::min(look_seconds, what.seconds);
  say("Looking for the rates. The server is " + on.name() + ", and a share is of the " +
      load::processors_text(on.processors) +
      (what.server_processors != 0 ? " of --server-processors.\n" : " that it may run on.\n"));
  full.best = one_look(full.look, on, 1000, load::settles(on.before, what.warm_up));
  if (full.best.seen.done_in_time == 0 || !full.best.share) {
    complain(full.best.seen.done_in_time != 0 && full.best.said_late
                 ? load::said_late_text(full.look.seconds)
                 : "no right answer came, so there is no rate to find");
    return 1;
  }
  if (const std::string odd = odd_processors(what, on); !odd.empty()) {
    complain(odd);
    return 1;
  }
  say_full(full, on);
  if (!believable(what, full.best)) {
    complain(load::too_little_text());
    return 1;
  }
  std::vector<load::share_result> all;
  bool failed = false;
  for (const std::uint32_t wanted : what.server_cpu) {
    const finding found = rate_for(wanted, what, on, full);
    load::share_result result;
    result.missing = found.missing;
    failed = failed || !found.servers;
    if (found.rate) {
      load::options at = what;
      at.connections = full.look.connections;
      at.rate = *found.rate;
      at.seconds = found.seconds != 0 ? found.seconds : what.seconds;
      at.server_cpu = {wanted};
      if (auto done = measure_runs(at, on)) {
        result = std::move(*done);
        result.seconds = at.seconds;
        result.connections = at.connections != what.connections ? at.connections : 0;
        failed = failed || result.failed || !result.missing.empty();
        if (!found.rough.empty()) {
          result.flaws.push_back(found.rough);
          if (on.loads != nullptr)
            on.loads->back().doubts.push_back(found.rough);
        }
      } else {
        result.missing = "no right answer came";
        failed = true;
      }
    } else if (on.loads != nullptr) {
      load::options at = what;
      at.connections = full.look.connections;
      at.server_cpu = {wanted};
      load::server_use use;
      use.before = on.before;
      on.loads->push_back(load::kept::of(at, on.threads, {}, use, "", {}));
      on.loads->back().missing = found.missing;
    }
    result.asked = wanted;
    all.push_back(std::move(result));
    if (all.back().ended)
      break;
  }
  if (all.size() > 1)
    say(load::summary(what, on.name(), on.processors, all));
  return failed ? 1 : 0;
}

// The first address of the server's on which nobody takes a connection; none: all do.
template <load::connects Net>
task<std::optional<std::string>> silent_address(Net& net, io::ipv6_endpoint at,
                                                std::size_t addresses) {
  for (std::size_t i = 1; i < addresses; ++i) {
    const io::ipv6_endpoint to = load::address_behind(at, i);
    bool taken = false;
    io::cancel_source late;
    const exec::executor::deadline limit(net.loop(), late, net.loop().now() + 5_s);
    try {
      auto way = co_await net.connect(to, late.token());
      taken = way.has_value();
      if constexpr (requires { way->goodbye(); }) {
        if (taken)
          co_await way->goodbye();
      }
    } catch (const vtr::failure&) {
      taken = false;
    }
    if (!taken) {
      const io::ipv4_address here = to.v4().address();
      std::string text;
      for (int part = 0; part < 4; ++part)
        text += (part != 0 ? "." : "") + std::to_string(here.octet(part));
      co_return text + ":" + std::to_string(to.port());
    }
  }
  co_return std::nullopt;
}
template <class Net>
task<std::optional<std::string>> silent_by_quic(Net& net, const load::options& what,
                                                const load::belief& whom, io::ipv6_endpoint at) {
  load::quic_network<Net> safe(net, what.to.host, whom, 1, 1);
  co_return co_await silent_address(safe, at, what.addresses);
}
// Whether the server is there on all addresses that were asked for; says it when not.
bool has_addresses(const load::options& what, const load::belief& whom,
                   const io::ipv6_endpoint& at) {
  if (what.addresses == 1)
    return true;
  if (!at.is_v4() || !at.v4().address().is_loopback()) {
    complain("--addresses counts on from an address that begins with 127. Name the server by "
             "one, as in: load http://127.0.0.1:" +
             std::to_string(at.port()) + "/ --addresses " + std::to_string(what.addresses));
    return false;
  }
  const auto silent = net::run([&](auto& net) {
    return what.speaks == load::protocol::http3 ? silent_by_quic(net, what, whom, at)
                                                : silent_address(net, at, what.addresses);
  });
  if (silent)
    complain("nobody answers at " + *silent + ": with --addresses " +
             std::to_string(what.addresses) +
             " the server has to listen on each of so many, from the named one on");
  return !silent;
}

// What --result needs beside the runs. The server is asked while it is there.
void describe(load::kept::file& out, const bench& on) {
  out.tool = {.name = "load",
              .made_from = load::kept::origin_in(load::note_about_this()),
              .processors = out.on.for_the_tool,
              .threads = on.threads,
              .runs_on = load::numbers_text(load::server_process::this_one().given()),
              .start = {},
              .arguments = {}};
  if (on.machine) {
    out.server.name = on.name();
    out.server.processors = out.server.threads = on.processors; // a thread is a core of it
  }
  if (!on.process)
    return;
  const auto now = on.process->until_now();
  out.server = {.name = on.process->name(),
                .made_from = load::kept::origin_in(load::note_about(on.process->numbers())),
                .processors = on.processors,
                .threads = now ? now->threads.size() : 0,
                .runs_on = load::numbers_text(on.process->given()),
                .start = on.process->start(),
                .arguments = on.process->arguments()};
}

// The databases as --result keeps them; `programs` is null when they are not seen.
load::kept::databases databases_of(const load::shop_counts& now, const load::cold_line& cold,
                                   const load::server_process* programs) {
  return {.runs_on = programs != nullptr ? load::numbers_text(programs->given()) : "",
          .postgres = now.postgres,
          .memcached = now.memcached,
          .contract = now.contract,
          .data = now.data,
          .began = now.began,
          .bytes = now.bytes,
          .new_orders = now.new_orders,
          .cold_used = cold.next - 1,
          .cold = cold.last};
}

// Now, in UTC.
std::string now_text() {
  const std::time_t now = std::time(nullptr);
  std::array<char, 32> text;
  text[0] = 0;
  if (const std::tm* const utc = std::gmtime(&now))
    std::strftime(text.data(), text.size(), "%Y-%m-%dT%H:%M:%SZ", utc);
  return text.data();
}

int measure(const load::options& what) {
  // Before anything else makes the computer busy, or a run is made whose result has no place.
  load::kept::file result;
  result.began = now_text();
  result.on = load::about_this_computer();
  std::optional<load::kept::place> kept;
  if (!what.result.empty())
    kept.emplace(what.result);
  std::optional<load::cold_file> cold;
  std::optional<load::server_process> databases;
  const load::scenario_line* const line = load::find_scenario(what.mix.name);
  if (line != nullptr && line->shop) {
    const load::shop_counts now = counts();
    cold.emplace(now.cold_file);
    databases = load::server_process::at_all(now.ports);
    result.shop = databases_of(now, cold->line(), databases ? &*databases : nullptr);
  } else if (line != nullptr && line->uses_database) {
    // The suite's own databases, or others that this program cannot see: then it tells nothing.
    if (const auto now = load::count_shop()) {
      databases = load::server_process::at_all(now->ports);
      result.shop = databases_of(*now, {.next = 1, .last = 0}, databases ? &*databases : nullptr);
    }
  }
  const std::unique_ptr<load::scenario> mix =
      what.mix.name.empty() ? nullptr
                            : load::make_scenario(what.mix, cold ? &cold->line() : nullptr);
  if (const std::string why = too_few_cold(what, mix.get(), what.rate, what.warm_up);
      !why.empty()) {
    complain(why);
    return 2;
  }
  const load::most_connections room = load::make_room();
  if (what.connections > room.files) {
    complain("this program may hold " + load::with_commas(room.files) + " connections, not " +
             load::with_commas(what.connections) +
             ": each is an open file, and the system's limit is what \"ulimit -Hn\" says");
    return 2;
  }
  if (const std::size_t least = (what.connections + room.ports - 1) / room.ports;
      what.addresses < least) {
    complain("this computer has ports for " + load::with_commas(room.ports) +
             " connections to one address, not for " + load::with_commas(what.connections) +
             ". Let the server listen on " + std::to_string(least) +
             " addresses, 127.0.0.1 and those after it, and add --addresses " +
             std::to_string(least));
    return 2;
  }
  const std::size_t threads = load::threads_for(what, load::processors());
  auto whom = load::read_trust(what.trust);
  if (!whom) {
    complain(whom.error());
    return 2;
  }
  const auto server = net::run([&](auto& net) { return load::look(net, what, *whom, mix.get()); });
  if (!server) {
    std::fprintf(stderr, "load: %s\n", server.error().c_str());
    return 1;
  }
  if (!has_addresses(what, *whom, server->at))
    return 1;
  if (mix == nullptr)
    say(load::odd_status(server->right.status));
  bench on{
      .server = *server, .whom = *std::move(whom), .process = std::nullopt, .threads = threads};
  auto process = what.server_pid.empty()
                     ? load::server_process::behind(server->at, what.speaks == load::protocol::http3
                                                                    ? load::port_kind::udp
                                                                    : load::port_kind::tcp)
                     : load::server_process::named(what.server_pid);
  if (process && !what.built_elsewhere)
    if (const std::string why = load::built_otherwise(process->numbers(), mix != nullptr);
        !why.empty()) {
      complain(why + ". With --built-elsewhere it is measured all the same");
      return 2;
    }
  if (process) {
    const load::allowance its = process->processors();
    if (its.all != 0 && what.server_processors > its.all) {
      complain(process->name() + " may run on " + load::processors_text(its.all) +
               ", so --server-processors " + std::to_string(what.server_processors) +
               " is too many: leave it out, or give the server more");
      return 2;
    }
    on.processors = what.server_processors != 0 ? what.server_processors : its.given;
    if (its.all != 0) // else it has ended since
      on.process = std::move(*process);
  } else if (const auto its = mix != nullptr && what.server_pid.empty()
                                  ? load::machine_times(what, on.whom, on.server.at)
                                  : std::nullopt) {
    on.machine = true;
    on.processors = its->threads.size();
    if (what.server_processors != 0 && what.server_processors != on.processors) {
      complain("the server is a machine with " + load::processors_text(on.processors) +
               ": leave --server-processors out");
      return 2;
    }
  } else if (!what.server_cpu.empty() || !what.server_pid.empty()) {
    complain(process.error());
    return 1;
  }
  if (!on.process && !on.machine && !what.server_cpu.empty()) {
    complain("the server has ended");
    return 1;
  }
  if (!what.server_cpu.empty())
    if (const std::string odd = odd_processors(what, on); !odd.empty()) {
      complain(odd);
      return 2;
    }
  if (kept)
    on.loads = &result.loads;
  on.databases = std::move(databases);
  if (on.databases)
    on.databases_processors = on.databases->processors().all;
  on.before = warm(what, on);
  if (kept)
    describe(result, on);
  int code = 1;
  if (!what.server_cpu.empty())
    code = measure_shares(what, on);
  else if (const auto all = measure_runs(what, on); all && !all->failed)
    code = 0;
  if (!result.loads.empty()) {
    kept->keep(result);
    say("The result is in " + what.result + ".\n");
  }
  return code;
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
  if (what->h3_to_machine) {
#ifdef _WIN32
    const std::string why = load::call_machine(what->to.host);
#else
    const std::string why = "--h3-to-machine is for Windows, where Hyper-V is";
#endif
    if (!why.empty()) {
      std::fprintf(stderr, "load: %s\n", why.c_str());
      return 2;
    }
  }
  return measure(*what);
} catch (const std::exception& e) { // this system gives no sockets, no thread or no memory
  std::fprintf(stderr, "load: %s\n", e.what());
  return 1;
}
