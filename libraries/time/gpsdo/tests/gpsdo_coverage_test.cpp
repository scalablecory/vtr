// How often the truth lies within the `good_to` of a gpsdo::clock, which promises 19 times in
// 20 (decision 0249): one row for each thing that can happen to it. The rows that promise
// less are the ones that the guide names.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>

#include <vtr/clocksim/bench.hpp>
#include <vtr/gpsdo/clock.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;
using vtr::timebase::fine_duration;
using vtr::timebase::ns;
using vtr::timebase::per_billion;
using vtr::timebase::s;

constexpr int hour = 3600;

struct situation {
  const char* name;
  clocksim::quartz real;
  gpsdo::quartz told;
  double lasting = 0;                          // the receiver's, ns
  std::optional<fine_duration> lasting_told{}; // and what the program says of it
  int alone_from = 0, alone_for = 0;           // s
  int jump_at = 0;                             // s
  double jump = 0;                             // ns
  int from = hour, to = 12 * hour;             // the seconds that are counted
  double timer_hz = 240e6;
  double pull = 1;                     // the DAC's, against its data sheet
  bool corrects = true;                // the receiver reports corrections
  double cable = 0;                    // ns, told to the clock
  double at_least = 0.95, at_most = 1; // the share that has to be inside
};

// The share of the seconds in which the clock was no more than good_to off.
double inside(const situation& now, unsigned seeds) {
  long in = 0, all = 0;
  for (unsigned seed = 1; seed <= seeds; ++seed) {
    clocksim::bench_config on_it{.quartz = now.real, .timer_hz = now.timer_hz};
    on_it.quartz.pull = vtr::timebase::parts::from_fraction(now.real.pull.fraction() * now.pull);
    on_it.receiver.lasting = now.lasting * 1e-9;
    on_it.receiver.reports_qerr = now.corrects;
    clocksim::bench board(on_it, seed);
    if (now.alone_for > 0)
      REQUIRE(board.gps().add_outage({.from = s(now.alone_from), .lasting = s(now.alone_for)}));
    if (now.jump_at > 0)
      REQUIRE(board.gps().add_jump({.from = s(now.jump_at), .later_by = ns(now.jump)}));
    gpsdo::clock clock({.quartz = now.told,
                        .receiver = {.jitter = ns(now.corrects ? 2.1 : 3.1),
                                     .lasting = now.lasting_told,
                                     .cable = ns(now.cable)},
                        .timer_hz = static_cast<std::uint64_t>(now.timer_hz),
                        .knob = {.lowest = 0, .highest = 65535, .pull = now.real.pull}});
    while (board.seconds() < now.to && board.next_second()) {
      const auto name = vtr::timebase::instant::from_seconds(board.truth().seconds());
      clock.second({.caught = board.caught(), .correction = board.correction(), .name = name},
                   [&](std::int64_t code) { return board.set_dac(code); });
      if (board.seconds() < now.from)
        continue;
      const auto time = clock.time_at(board.count());
      REQUIRE(time.has_value());
      // The promise is against the receiver's pulse, also after that has moved.
      const bool moved = now.jump_at > 0 && board.seconds() >= now.jump_at;
      const double off = board.off(*time).ahead().ns() + (moved ? now.jump : 0);
      in += std::fabs(off) <= clock.status().good_to.ns();
      ++all;
    }
  }
  return static_cast<double>(in) / static_cast<double>(all);
}

constexpr clocksim::quartz changed(clocksim::quartz kind, double at_1_s, double floor,
                                   vtr::timebase::parts wanders) {
  kind.at_1_s = at_1_s;
  kind.floor = floor;
  kind.wanders = wanders;
  return kind;
}
constexpr auto oven = clocksim::quartz::ocxo;
constexpr auto good_oven = changed(oven, 3e-12, 1e-12, per_billion(0.01));
constexpr auto poor_oven = changed(oven, 5e-11, 6e-12, per_billion(0.1));
constexpr auto no_oven = changed(oven, 1e-10, 3e-11, per_billion(1)); // though it is sold as one
constexpr auto tcxo = clocksim::quartz::tcxo;
constexpr auto poor_tcxo = changed(tcxo, 1e-10, 8e-11, per_billion(10));
constexpr auto ovenized = gpsdo::quartz::ovenized;
constexpr auto told = gpsdo::quartz::data_sheet({.at_1_s = 1e-10, .at_1000_s = 3.5e-11});

void check(const situation& now) {
#ifdef VTR_FEWER_DAYS // emulated (CMakeLists.txt)
  const double share = inside(now, 1);
#else
  const double share = inside(now, 4);
#endif
  std::printf("  %-34s %6.2f %%\n", now.name, 100 * share);
  CHECK(share >= now.at_least);
  CHECK(share <= now.at_most);
}

} // namespace

TEST_CASE("good_to holds 19 times in 20 while the pulses come") {
  check({.name = "first hour, oven", .real = oven, .told = ovenized, .from = 0, .to = hour});
  check({.name = "first hour, TCXO",
         .real = tcxo,
         .told = gpsdo::quartz::tcxo,
         .from = 0,
         .to = hour});
  check({.name = "a day, oven", .real = oven, .told = ovenized});
  check({.name = "a day, good oven", .real = good_oven, .told = ovenized});
  check({.name = "a day, poor oven", .real = poor_oven, .told = ovenized});
  check({.name = "a day, worse than its name", .real = no_oven, .told = ovenized});
  check({.name = "a day, TCXO", .real = tcxo, .told = gpsdo::quartz::tcxo});
  check({.name = "a day, poor TCXO", .real = poor_tcxo, .told = gpsdo::quartz::tcxo});
}

TEST_CASE("good_to holds with a receiver whose error lasts") {
  check({.name = "1 ns, oven", .real = oven, .told = ovenized, .lasting = 1});
  check({.name = "3 ns, oven", .real = oven, .told = ovenized, .lasting = 3});
  check({.name = "3 ns, oven, told",
         .real = oven,
         .told = ovenized,
         .lasting = 3,
         .lasting_told = ns(3)});
  check({.name = "1 ns, TCXO", .real = tcxo, .told = gpsdo::quartz::tcxo, .lasting = 1});
  check({.name = "3 ns, TCXO, told",
         .real = tcxo,
         .told = gpsdo::quartz::tcxo,
         .lasting = 3,
         .lasting_told = ns(3)});
  // A TCXO wanders more than that by itself: its clock cannot find it.
  check({.name = "3 ns, TCXO",
         .real = tcxo,
         .told = gpsdo::quartz::tcxo,
         .lasting = 3,
         .at_least = 0.90});
}

TEST_CASE("good_to holds without pulses, and when they are back") {
  constexpr int gone = 5 * hour, one = gone + hour, eight = gone + 8 * hour;
  check({.name = "1 hour alone, oven",
         .real = oven,
         .told = ovenized,
         .alone_from = gone,
         .alone_for = hour,
         .from = gone,
         .to = one - 1});
  check({.name = "8 hours alone, oven",
         .real = oven,
         .told = ovenized,
         .alone_from = gone,
         .alone_for = 8 * hour,
         .from = eight - hour,
         .to = eight - 1});
  check({.name = "8 hours alone, poor oven",
         .real = poor_oven,
         .told = ovenized,
         .alone_from = gone,
         .alone_for = 8 * hour,
         .from = eight - hour,
         .to = eight - 1});
  check({.name = "1 hour alone, TCXO",
         .real = tcxo,
         .told = gpsdo::quartz::tcxo,
         .alone_from = gone,
         .alone_for = hour,
         .from = gone,
         .to = one - 1});
  check({.name = "8 hours alone, poor TCXO",
         .real = poor_tcxo,
         .told = gpsdo::quartz::tcxo,
         .alone_from = gone,
         .alone_for = 8 * hour,
         .from = eight - hour,
         .to = eight - 1});
  check({.name = "back after 8 hours, oven",
         .real = oven,
         .told = ovenized,
         .alone_from = gone,
         .alone_for = 8 * hour,
         .from = eight,
         .to = eight + 2 * hour});
  check({.name = "back after 8 hours, TCXO",
         .real = tcxo,
         .told = gpsdo::quartz::tcxo,
         .alone_from = gone,
         .alone_for = 8 * hour,
         .from = eight,
         .to = eight + 2 * hour});
  // A name promises what quartzes of the name keep, and no more. The data sheet's numbers do.
  check({.name = "8 hours alone, worse than its name",
         .real = no_oven,
         .told = ovenized,
         .alone_from = gone,
         .alone_for = 8 * hour,
         .from = eight - hour,
         .to = eight - 1,
         .at_least = 0,
         .at_most = 0.5});
  check({.name = "8 hours alone, the same one, told",
         .real = no_oven,
         .told = told,
         .alone_from = gone,
         .alone_for = 8 * hour,
         .from = eight - hour,
         .to = eight - 1});
}

TEST_CASE("good_to holds while the clock follows a jump, and on other boards") {
  constexpr int jump = 5 * hour;
  // Counted from two minutes after it: until then the clock does not go along.
  check({.name = "a jump of 1 us, oven",
         .real = oven,
         .told = ovenized,
         .jump_at = jump,
         .jump = 1000,
         .from = jump + 120,
         .to = jump + 2 * hour});
  check({.name = "a jump of 1 us, TCXO",
         .real = tcxo,
         .told = gpsdo::quartz::tcxo,
         .jump_at = jump,
         .jump = 1000,
         .from = jump + 120,
         .to = jump + 2 * hour});
  check({.name = "a jump of 20 ns, oven",
         .real = oven,
         .told = ovenized,
         .jump_at = jump,
         .jump = 20,
         .from = jump + 120,
         .to = jump + 2 * hour});
  check({.name = "a timer of 10 MHz", .real = oven, .told = ovenized, .timer_hz = 10e6});
  check({.name = "a DAC that pulls a third more",
         .real = oven,
         .told = ovenized,
         .from = 0,
         .pull = 1.33});
  check({.name = "a DAC that pulls half", .real = oven, .told = ovenized, .from = 0, .pull = 0.5});
  check({.name = "no corrections", .real = oven, .told = ovenized, .corrects = false, .cable = 4});
}
