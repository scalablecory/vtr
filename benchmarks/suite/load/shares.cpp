#include "shares.hpp"
#include "full_looks.hpp"
#include "report.hpp"
#include "result.hpp"
#include "runs.hpp"
#include "share.hpp"
#include "steady_rate.hpp"
#include "warm_up.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace load {
namespace {

// How long the server is looked at for each rate that is tried, when a run is not shorter.
constexpr std::uint32_t look_seconds = 2;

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
  std::string rough;   // what makes it less exact, when something does
  std::string missing; // when there is none: why, for the summary
  // It is the server that has no such rate, or the way to a machine, or nobody was full
  // (nobody_was_full()), and not this measurement that failed.
  bool servers = false;
  std::uint32_t seconds = 0; // how long a run has to be; 0: as long as was asked for
  std::optional<double> moves = std::nullopt; // steady_rate::spread, when enough looks said it
  std::optional<kept::busy_tool> tool = std::nullopt; // when this program was the reason
};

// Each look for a share is made here, so none is left out when `full` has to be believed.
outcome look_at(const load::options& look, const bench& on, std::uint64_t seed,
                std::uint32_t settles, full_looks& full) {
  outcome seen = one_look(look, on, seed, settles);
  full.saw(look.connections, seen);
  return seen;
}

// A look without a set rate that is never measured from its start on, even without a warm-up: while
// all its connections open and wait for their first answers, the server uses less than they can
// make it use.
outcome settled_look(const load::options& look, const bench& on, std::uint32_t warm_up,
                     full_looks& full) {
  return look_at(look, on, 1000, std::max(1U, load::settles(on.before, warm_up)), full);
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
    outcome seen = settled_look(look, on, what.warm_up, full);
    if (!seen.share || seen.seen.done_in_time == 0)
      break;
    say("  The server waited. With " + load::with_commas(*more) + " connections it uses " +
        load::whole_percent(*seen.share) + " of " + load::processors_text(on.processors) + ".\n");
    full.note(*more, seen);
    if (*seen.share <= *full.best.share)
      continue;
    better = true;
    full.judged = false;
    full.look = look;
    full.best = std::move(seen);
    full.twice = false;
    if (full.what_stopped(wanted / 100.0, full.best, full.best) != load::limit::elsewhere)
      break;
  }
  return better;
}

// For a machine, before it is said that a core of it is full or that it waited: a look of four
// times the length, with as many connections as gave the most requests. It takes the place of the
// best look, also when its share is smaller. False: it has no figures, which `full` has seen.
bool look_longer(const load::options& what, const bench& on, full_looks& full) {
  full.judged = true;
  load::options look = full.look;
  look.connections = full.quickest;
  look.seconds *= 4;
  say("  Before anybody says what stops it, it is looked at for " + std::to_string(look.seconds) +
      " s, with " + load::with_commas(look.connections) + " connections.\n");
  outcome seen = settled_look(look, on, what.warm_up, full);
  if (!seen.share || seen.seen.done_in_time == 0)
    return false;
  full.look.connections = look.connections;
  full.best = std::move(seen);
  full.twice = true; // this one was the second
  say_full(full, on);
  return true;
}

// Why the server did not get to the share, as far as the last look tells. `seen` is the look with
// the largest share, and `full` knows what was tried.
finding too_little(std::uint32_t wanted, const bench& on, const outcome& last, const outcome& seen,
                   const full_looks& full) {
  const outcome& most = full.the_most(seen);
  const double share = full.at_most(most);
  const std::size_t tried = full.tried; // the most connections that any had
  const double busy = full.tool_busy(last);
  const auto others_of = [&](const outcome& one) {
    return on.machine ? load::others_text(full.tool_busy(one), one.way) : "";
  };
  const auto core_of = [&](const outcome& one) {
    return on.machine && on.processors > 1 // else the core's share is the server's
               ? std::optional(load::core_look{one.work.busiest_one, one.work.busiest})
               : std::nullopt;
  };
  const std::optional<load::core_look> core = core_of(most);
  const std::string reached = load::percent(share) + " of " + load::processors_text(on.processors) +
                              load::core_text(core) + others_of(most);
  const std::string begin = "the server does not stay at " + std::to_string(wanted) +
                            " %. The most was " + reached + ". ";
  const std::string up_to = "ith up to " + load::with_commas(tried) + " connections";
  finding out;
  const load::limit why = full.what_stopped(wanted / 100.0, last, most);
  switch (why) {
  case load::limit::unsure:
    complain(begin + "That says nothing sure: " + full.unsure);
    out.missing = full.unsure;
    break;
  case load::limit::thread:
  case load::limit::processors:
    out.servers = true;
    out.missing =
        load::not_reached_text(share, on.processors, a_second(most), why, core, others_of(most));
    say(load::full_text(wanted, share, on.processors, why));
    break;
  case load::limit::line:
    complain(begin + load::in_line_text(last.work.in_line) +
             ". Stop other programs, or give the server processors of its own with taskset");
    out.missing = "the server stood in line for its processors";
    break;
  case load::limit::way:
    out.servers = true;
    out.missing = load::not_by_way_text(*last.way, a_second(last), *last.share, on.processors,
                                        core_of(last)) +
                  load::others_text(busy, std::nullopt);
    say("  " + std::to_string(wanted) + " % is " + out.missing + ".\n");
    break;
  case load::limit::tool:
    complain(begin + "The tool's own threads were busy for " + load::whole_percent(busy) +
             " of the time" +
             (on.machine && on.threads > 1
                  ? ", and one of them for " + load::whole_percent(full.tool_thread(last))
                  : "") +
             ": give it more --threads, or processors that the server does not use");
    out.missing = "the tool was busy";
    out.tool = {.threads = busy,
                .busiest_thread =
                    static_cast<double>(last.seen.busiest_thread.ns) / (1e9 * last.seconds),
                .rate = full.most,
                .server_share = share};
    break;
  case load::limit::elsewhere:
    if (load::nobody_was_full(why, {.machine = on.machine,
                                    .processors = on.processors,
                                    .scenario = full.look.mix.name,
                                    .way_known = last.way && most.way,
                                    .wanted = wanted / 100.0,
                                    .at_most = share})) {
      out.servers = true;
      out.missing = load::nobody_full_text(reached, tried, a_second(most));
      say("  " + std::to_string(wanted) + " % is " + out.missing + ".\n");
      break;
    }
    complain(begin + "W" + up_to +
             " it waited for something else than its processors: a disk, a database, a lock, or "
             "more --at-once");
    out.missing = "at most " + reached + ", w" + up_to + ": it waited for something else";
    break;
  case load::limit::held_up:
    complain(load::held_up_text(wanted, share, on.processors));
    out.missing = "it was held up, and is not full";
    break;
  }
  return out;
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
        if (load::keeps_up(last.seen, look, on.machine))
          all.push_back({look.rate, *last.share, look.seconds});
        return true;
      });
  if (!its)
    return;
  found.rate = std::max(1.0, std::round(its->rate));
  found.seconds = its->seconds;
  found.moves = its->spread;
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
      outcome again = look_at(full.look, on, 1000, load::settles(on.before, what.warm_up), full);
      if (again.share && again.seen.done_in_time != 0 && *again.share > *full.best.share)
        full.best = std::move(again);
      full.note(full.look.connections, full.best);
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
    last = look_at(look, on, seed, std::min(1U, what.warm_up), full);
    if (!last.share) {
      complain(last.no_share);
      return {std::nullopt, "", last.no_share, false};
    }
    say_look(look, last);
    if (*last.share > *most.share)
      most = last;
    const bool held = load::keeps_up(last.seen, look, on.machine);
    if (held)
      looks.push_back({look.rate, *last.share, look.seconds});
    search.looked(*last.share, held);
  }
  finding out;
  switch (search.now()) {
  case state::too_little: {
    const load::limit why = full.what_stopped(wanted / 100.0, last, most);
    // Each time with more connections, or once for a number of them, so it ends.
    if (why == load::limit::elsewhere && with_more_connections(wanted, what, on, full))
      return rate_for(wanted, what, on, full);
    if (on.machine && !full.judged &&
        (why == load::limit::elsewhere || why == load::limit::thread) &&
        look_longer(what, on, full))
      return rate_for(wanted, what, on, full);
    return too_little(wanted, on, last, most, full);
  }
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

} // namespace

int measure_shares(const load::options& what, const bench& on) {
  full_looks full{.look = what, .best = {}, .machine = on.machine, .threads = on.threads};
  full.look.seconds = std::min(look_seconds, what.seconds);
  say("Looking for the rates. The server is " + on.name() + ", and a share is of the " +
      load::processors_text(on.processors) +
      (what.server_processors != 0 ? " of --server-processors.\n" : " that it may run on.\n"));
  full.best = look_at(full.look, on, 1000, load::settles(on.before, what.warm_up), full);
  if (full.best.seen.done_in_time == 0 || !full.best.share) {
    complain(full.best.seen.done_in_time != 0
                 ? full.best.no_share
                 : "no right answer came, so there is no rate to find");
    return 1;
  }
  if (const std::string odd = odd_processors(what, on); !odd.empty()) {
    complain(odd);
    return 1;
  }
  full.note(full.look.connections, full.best);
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
        failed = failed || result.failed || (!result.missing.empty() && !result.by_way);
        if (on.loads != nullptr)
          on.loads->back().share_moves = found.moves;
        if (result.by_way) {
          say("  " + std::to_string(wanted) + " % is " + result.missing + ".\n");
          if (on.loads != nullptr) { // they are no numbers of this share
            on.loads->back().missing = result.missing;
            on.loads->back().runs.clear();
            on.loads->back().doubts.clear();
          }
        } else if (!found.rough.empty()) {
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
      on.loads->back().tool_was_busy = found.tool;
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

} // namespace load
