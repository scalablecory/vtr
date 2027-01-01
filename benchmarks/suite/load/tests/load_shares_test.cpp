// The whole search for the shares of a server's processors (../shares.cpp) without a server: the
// looks and runs of ../runs.hpp, which make the load, are played here. So it takes no time, and a
// busy computer changes nothing. What the real looks do is for load_server_cpu_test and
// load_machine_share_test.
#include "../result.hpp"
#include "../runs.hpp"
#include "../shares.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

// What one look shows. Without a `share` the server told nothing, for the reason `no_share`.
struct shown {
  double a_second = 0; // that it answers at most; of a set rate it does no more than that
  std::optional<double> share = 0;
  double busiest = 0; // of its threads or cores, the first
  std::string no_share = {};
  std::uint64_t silent = 0;
  std::uint64_t wrong = 0; // in a hundred
  double tool = 0.1;       // the part of the time for which the load tool's one thread is busy
};

// One that was asked for.
struct asked {
  std::size_t connections = 0;
  std::uint32_t seconds = 0, settles = 0;
  double rate = 0;
};

// The server that is played, and what was asked of it and said. Only one at a time.
struct world {
  std::function<shown(const asked&)> server;
  std::vector<asked> looks;
  std::optional<load::options> run;        // the last one that measured a share
  std::optional<load::share_result> gives; // what that run gives; else a good one
  std::string said, complained;
  std::vector<load::kept::load_runs> kept;
  int status = -1;
};
world* now = nullptr;

// A machine with two cores, or a program on one processor.
world search(bool machine, std::vector<std::uint32_t> shares, std::size_t connections,
             std::function<shown(const asked&)> server,
             const std::function<void(load::options&, world&)>& change = {}) {
  world its;
  its.server = std::move(server);
  load::options what;
  what.connections = connections;
  what.server_cpu = std::move(shares);
  what.seconds = 1;
  what.warm_up = 0;
  what.runs = 1;
  if (change)
    change(what, its);
  load::bench on;
  on.machine = machine;
  on.processors = machine ? 2 : 1;
  on.loads = &its.kept;
  now = &its;
  its.status = load::measure_shares(what, on);
  now = nullptr;
  return its;
}

// How often this stands in the text.
std::size_t times(std::string_view what, std::string_view text) {
  std::size_t out = 0;
  for (std::size_t at = text.find(what); at != std::string_view::npos;
       at = text.find(what, at + what.size()))
    ++out;
  return out;
}
bool has(std::string_view text, std::string_view what) { return times(what, text) != 0; }

// With how many connections each look was made, and the longer ones of a machine as 4 * that.
std::vector<std::size_t> connections_of(const world& its) {
  std::vector<std::size_t> out;
  for (const asked& each : its.looks)
    out.push_back(each.connections);
  return out;
}

constexpr std::string_view longer = "Before anybody says what stops it, it is looked at for ";

// A machine whose first core is full at 200 requests a second.
shown core_full(const asked&) { return {.a_second = 200, .share = 0.48, .busiest = 0.96}; }

} // namespace

// What shares.cpp has of runs.cpp, run_watch.cpp and result.cpp.
namespace load {

void say(std::string_view text) { now->said += text; }
void complain(const std::string& text) { now->complained += text + "\n"; }
std::string bench::name() const { return machine ? "the machine" : "the server"; }
bool believable(const options&, const outcome&) { return true; }
std::string odd_processors(const options&, const bench&) { return ""; }

outcome one_look(const options& look, const bench&, std::uint64_t, std::uint32_t settles) {
  const asked one{look.connections, look.seconds, settles, look.rate};
  now->looks.push_back(one);
  const shown its = now->server(one);
  outcome out;
  const double rate = look.rate > 0 ? std::min(look.rate, its.a_second) : its.a_second;
  const auto done = static_cast<std::uint64_t>(rate * look.seconds);
  tally& seen = out.seen;
  seen.asked = seen.right = seen.done_in_time = seen.ended_in_time = done;
  seen.due_in_time = static_cast<std::uint64_t>(std::max(rate, look.rate) * look.seconds);
  seen.asked += seen.due_in_time - done;
  seen.wrong_status = done * its.wrong / 100;
  seen.silent = its.silent;
  seen.latency.add(1_ms);
  seen.used.computed = time::milliseconds(std::lround(1000 * its.tool) * look.seconds);
  seen.busiest_thread = seen.used.computed;
  out.seconds = look.seconds;
  if (!its.share) {
    out.no_share = its.no_share;
    return out;
  }
  const double part = its.a_second > 0 ? rate / its.a_second : 1;
  out.share = *its.share * part;
  out.work.busiest = its.busiest * part;
  out.work.busiest_one = 0;
  return out;
}

std::optional<share_result> measure_runs(const options& what, const bench& on) {
  now->run = what;
  if (on.loads != nullptr) {
    on.loads->emplace_back();
    on.loads->back().runs.emplace_back();
    on.loads->back().doubts.emplace_back("rate not held");
  }
  if (now->gives)
    return now->gives;
  share_result out;
  out.share = what.server_cpu.front() / 100.0;
  out.runs.emplace_back();
  return out;
}

namespace kept {
load_runs of(const options&, std::size_t, std::span<const tally>, const server_use&, std::string,
             std::vector<std::string>) {
  return {};
}
} // namespace kept

} // namespace load

TEST_CASE("load: a machine with a full core is looked at for longer, once, before that is said") {
  const world its = search(true, {75}, 16, core_full);
  CHECK_EQ(its.status, 0);
  CHECK_EQ(times(longer, its.said), 1u);
  CHECK(has(its.said, "looked at for 4 s, with 16 connections.\n"));
  CHECK(connections_of(its) == std::vector<std::size_t>{16, 16, 16});
  CHECK_EQ(its.looks.back().seconds, 4u);
  // Of one second, and not of the four.
  CHECK_EQ(its.kept.at(0).missing, "not reached: at most 48.0 % of 2 processors, core 0 full at "
                                   "96.0 %, the load tool at 10.0 %, 200 requests a second");
}

TEST_CASE("load: when more connections are better after a longer look, the best has one too") {
  // The core is just under full with 16 connections in the longer look, so the machine may have
  // waited; with 64 it does more.
  const world its = search(true, {75}, 16, [](const asked& one) -> shown {
    if (one.connections > 16)
      return {.a_second = 210, .share = 0.48, .busiest = 0.96};
    return {.a_second = 200, .share = 0.45, .busiest = one.seconds == 4 ? 0.89 : 0.91};
  });
  CHECK_EQ(its.status, 0);
  CHECK_EQ(times(longer, its.said), 2u);
  CHECK(has(its.said, "looked at for 4 s, with 64 connections.\n"));
  CHECK(connections_of(its) == std::vector<std::size_t>{16, 16, 16, 64, 64, 64});
  CHECK(has(its.kept.at(0).missing, "core 0 full at 96.0 %"));
}

TEST_CASE("load: a core that is full in short looks alone is not called that") {
  // With more connections a request costs more, so the machine does fewer. The longer looks are all
  // with 16, and in each of them the core has time left.
  const world its = search(true, {75}, 16, [](const asked& one) -> shown {
    if (one.connections > 16)
      return {.a_second = 190, .share = 0.48, .busiest = 0.96};
    return {.a_second = 200, .share = 0.45, .busiest = 0.89};
  });
  CHECK_EQ(its.status, 1);
  CHECK(has(its.kept.at(0).missing, "core 0 at 89.0 %"));
  CHECK(has(its.kept.at(0).missing, "it waited for something else"));
  for (const asked& each : its.looks)
    CHECK_EQ(each.seconds, each.connections > 16 || &each < &its.looks[2] ? 1u : 4u);
}

TEST_CASE("load: a machine that waits is not called full, whatever number of connections it has") {
  // It does the most with 16, which the longer look takes, not the last number that was tried.
  const auto waits = [](const asked& one) -> shown {
    return {.a_second = one.connections == 16 ? 400.0 : 130, .share = 0.1, .busiest = 0.11};
  };
  world its = search(true, {50}, 16, waits);
  CHECK_EQ(its.status, 1);
  const std::string why = "at most 10.0 % of 2 processors, core 0 at 11.0 %, the load tool at "
                          "10.0 %, with up to 512 connections: it waited for something else";
  CHECK_EQ(its.kept.at(0).missing, why);
  CHECK(connections_of(its) == std::vector<std::size_t>{16, 16, 64, 256, 512, 16});
  CHECK_EQ(its.looks.back().seconds, 4u);
  // Nor is it said that nobody was full, where nobody tells how busy the way to it was.
  its = search(true, {50}, 16, waits,
               [](load::options& what, world&) { what.mix.name = "cached-queries"; });
  CHECK_EQ(its.status, 1);
  CHECK_EQ(its.kept.at(0).missing, why);
}

TEST_CASE("load: the longer look judges a machine that seemed to wait") {
  bool waited = false;
  const world its = search(true, {25}, 16, [&](const asked& one) -> shown {
    waited = waited || one.seconds == 4;
    if (!waited)
      return {.a_second = 400, .share = 0.1, .busiest = 0.1};
    return {.a_second = 2000, .share = 0.8, .busiest = 0.8};
  });
  CHECK_EQ(its.status, 0);
  CHECK_EQ(times(longer, its.said), 1u);
  REQUIRE(its.run);
  CHECK(its.run->rate > 550 && its.run->rate < 700);
}

TEST_CASE("load: a full core is no result when one look at the machine cannot be believed") {
  // It tells nothing from its longer look on.
  world its = search(true, {75}, 16, [](const asked& one) -> shown {
    if (one.seconds == 4)
      return {.a_second = 200, .share = std::nullopt, .no_share = "it came too late"};
    return core_full(one);
  });
  CHECK_EQ(its.status, 1);
  CHECK_EQ(its.kept.at(0).missing, "it came too late");
  CHECK(has(its.complained, "That says nothing sure: it came too late"));
  // Some connections are silent in the first look alone.
  its = search(true, {75}, 16, [first = true](const asked& one) mutable -> shown {
    shown out = core_full(one);
    out.silent = std::exchange(first, false) ? 2 : 0;
    return out;
  });
  CHECK_EQ(its.status, 1);
  CHECK_EQ(its.kept.at(0).missing, "2 of the 16 connections never had an answer in a look at it");
}

TEST_CASE("load: the most that a machine used is told also when the longer look had less") {
  // With 512 connections it does less and computes more for each.
  const world its = search(true, {50}, 16, [](const asked& one) -> shown {
    const bool dear = one.connections == 512;
    return {.a_second = one.connections == 16 ? 400.0 : 130,
            .share = dear ? 0.2 : 0.1,
            .busiest = dear ? 0.22 : 0.11};
  });
  CHECK_EQ(its.status, 1);
  CHECK(has(its.said, "looked at for 4 s, with 16 connections.\n"));
  CHECK(has(its.kept.at(0).missing, "at most 20.0 % of 2 processors, core 0 at 11.0 %"));
}

TEST_CASE("load: a program that waits gets more connections until it has the share") {
  // Each connection makes it compute for a fiftieth of the time, until it is full.
  const world its = search(false, {5, 75}, 8, [](const asked& one) -> shown {
    const double share = std::min(0.98, static_cast<double>(one.connections) / 50);
    return {.a_second = 2400 * share, .share = share, .busiest = share};
  });
  CHECK_EQ(its.status, 0);
  std::vector<std::size_t> without_rate;
  for (const asked& each : its.looks)
    if (each.rate == 0) {
      without_rate.push_back(each.connections);
      // There is no warm-up, and while its connections open it computes less.
      CHECK_EQ(each.settles, each.connections == 8 && without_rate.size() < 3 ? 0u : 1u);
    }
  CHECK(without_rate == std::vector<std::size_t>{8, 8, 32, 128});
  REQUIRE(its.run);
  CHECK_EQ(its.run->connections, 128u);
  CHECK(its.run->rate > 1700 && its.run->rate < 1900);
  CHECK(has(its.said, "with 128 connections"));
}

TEST_CASE("load: a program with a full thread is not looked at for longer") {
  const world its = search(false, {75}, 16, [](const asked&) -> shown {
    return {.a_second = 1200, .share = 0.48, .busiest = 0.97};
  });
  CHECK_EQ(its.status, 0);
  CHECK(!has(its.said, longer));
  CHECK_EQ(its.looks.size(), 2u);
  CHECK(has(its.kept.at(0).missing, "one of its threads full, 1,200 requests a second"));
}

TEST_CASE("load: when the tool was busy the file says how busy, and what it got to") {
  for (const bool machine : {false, true}) {
    // The second look at all that it can do has a larger share and a lower rate.
    const world its = search(machine, {75}, 16, [first = true](const asked&) mutable -> shown {
      const bool less = !std::exchange(first, false);
      return {.a_second = less ? 900.0 : 1200.0,
              .share = less ? 0.41 : 0.4,
              .busiest = 0.41,
              .tool = 0.95};
    });
    CHECK_EQ(its.status, 1);
    REQUIRE(its.kept.size() == 1);
    CHECK_EQ(its.kept[0].missing, "the tool was busy"); // as ../../share_cell.py has it
    REQUIRE(its.kept[0].tool_was_busy);
    const load::kept::busy_tool tool = *its.kept[0].tool_was_busy;
    CHECK_EQ(tool.threads, 0.95);
    CHECK_EQ(tool.busiest_thread, 0.95);
    CHECK_EQ(tool.rate, 1200);
    CHECK_EQ(tool.server_share, 0.41);
    CHECK(has(vtr::json::to_text(its.kept[0]),
              R"("tool_was_busy":{"threads":0.95,"busiest_thread":0.95,"rate":1200)"));
  }
  const world full = search(true, {75}, 16, core_full);
  CHECK(!full.kept.at(0).tool_was_busy);
}

TEST_CASE("load: how long a run takes is chosen by how much the share moves, and is told") {
  const world its = search(
      false, {50}, 16,
      [up = false](const asked& one) mutable -> shown {
        up = !up;
        const double moves = one.rate == 0 ? 0 : up ? 0.02 : -0.02;
        return {.a_second = 2400, .share = 0.98 + moves, .busiest = 0.98};
      },
      [](load::options& what, world&) { what.seconds_at_most = 3; });
  CHECK_EQ(its.status, 0);
  // Enough looks near the rate, beside those of the search.
  CHECK(std::ranges::count_if(its.looks, [](const asked& one) { return one.rate != 0; }) >= 8);
  REQUIRE(its.run);
  REQUIRE(its.kept.at(0).share_moves);
  const double moves = *its.kept[0].share_moves;
  CHECK(has(vtr::json::to_text(its.kept[0]), "\"share_moves\":")); // as ../../share_cell.py reads
  CHECK(moves > 0.002 && moves < 0.03);
  CHECK(has(its.said, "By all looks near it the rate is " +
                          load::with_commas(static_cast<std::uint64_t>(its.run->rate)) +
                          ". From one second to the next the share moves by " +
                          load::percent(moves) +
                          " of the processors (standard deviation), so a "
                          "run takes " +
                          std::to_string(its.run->seconds) + " s.\n"));
}

TEST_CASE("load: a run that missed its share by the way keeps its reason and no numbers") {
  const auto run = [](std::string missing, bool by_way, bool failed) {
    load::share_result gives;
    gives.missing = std::move(missing);
    gives.by_way = by_way;
    gives.failed = failed;
    return search(
        true, {25}, 16,
        [](const asked&) -> shown { return {.a_second = 1000, .share = 0.8, .busiest = 0.8}; },
        [&](load::options&, world& its) { its.gives = std::move(gives); });
  };
  world its = run("the way was full", true, false);
  CHECK_EQ(its.status, 0);
  CHECK_EQ(its.kept.at(0).missing, "the way was full");
  CHECK(its.kept[0].runs.empty());
  CHECK(its.kept[0].doubts.empty());
  // One that failed, or lacks something else, is a failure and keeps what it has.
  for (const bool failed : {true, false}) {
    its = run(failed ? "" : "not known", false, failed);
    CHECK_EQ(its.status, 1);
    CHECK_EQ(its.kept.at(0).runs.size(), 1u);
  }
}
