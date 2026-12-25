// gpsdo::ensemble_clock with two receivers of which one goes wrong: it names the right one, or
// says that it cannot tell, and is as good as it says in both cases.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string_view>

#include <vtr/clocksim/bench.hpp>
#include <vtr/gpsdo/ensemble_clock.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;
using gpsdo::blame;
using gpsdo::detail::third_witness;
using vtr::timebase::ns;
using vtr::timebase::s;

constexpr int hour = 3600;
#ifdef VTR_FEWER_DAYS // emulated (CMakeLists.txt)
constexpr int days = 2;
#else
constexpr int days = 6;
#endif

// Two on a desk, each with a sky of its own, and the clock that follows the first.
class two {
public:
  two(bool tcxo, unsigned seed)
      : board_(made(tcxo), seed), other_({.noise = 2e-9}, seed + 500),
        clock({.quartz = tcxo ? gpsdo::quartz::tcxo : gpsdo::quartz::ovenized,
               .receiver = {.jitter = ns(2.1)},
               .timer_hz = 240'000'000,
               .knob = {.lowest = 0, .highest = 65535, .pull = made(tcxo).quartz.pull}}),
        all({.members = {gpsdo::receiver{.jitter = ns(2.1)}, gpsdo::receiver{.jitter = ns(2.1)}}}) {
  }

  void next() {
    REQUIRE(board_.next_second());
    const auto pulse = other_.pps(board_.seconds());
    std::array<gpsdo::clock_reading, 2> seen{};
    seen[0].name = vtr::timebase::instant::from_seconds(board_.truth().seconds());
    seen[0].caught = *board_.caught();
    seen[0].correction = s(board_.correction()->seconds() + lie[0] * 1e-9);
    seen[1] = {.caught = board_.count_after(s(pulse.error)),
               .correction = s(pulse.qerr + lie[1] * 1e-9)};
    clock.second(seen[0], [&](std::int64_t code) { return board_.set_dac(code); });
    all.second(clock, {seen[0], seen[1]});
  }
  void until(int second) {
    while (board_.seconds() < second)
      next();
  }
  [[nodiscard]] bool as_good_as_it_says() const {
    const double off = board_.off(*all.time_at(clock, board_.count())).ahead().ns();
    return std::fabs(off) <= all.times().ensemble.good_to.ns();
  }

  std::array<double, 2> lie{}; // of each receiver, ns

private:
  static clocksim::bench_config made(bool tcxo) {
    return {.quartz = tcxo ? clocksim::quartz::tcxo : clocksim::quartz::ocxo};
  }
  clocksim::bench board_;
  clocksim::gnss_receiver other_;

public:
  gpsdo::clock clock;
  gpsdo::ensemble_clock<2> all;
};

struct seen {
  int right = 0, wrong = 0, either = 0, unfit = 0; // days
  double inside = 0;                               // the share of the seconds
};

// Some days, on half of which the first one drifts, by so much each second and up to 60 ns.
seen drifts(bool tcxo, double each_second) {
  seen what;
  long in = 0, all = 0;
  for (int day = 0; day < days; ++day) {
    two on(tcxo, 40 + static_cast<unsigned>(day));
    on.until(3 * hour);
    const std::size_t liar = day % 2 == 0 ? 0 : 1;
    int named = -1;
    bool either = false, unfit = false;
    for (double lie = 0; lie < 60; lie += each_second) {
      on.lie[liar] = lie;
      on.next();
      const auto fault = on.all.fault();
      if (fault.kind == blame::member && !on.all.trusts(static_cast<std::size_t>(fault.member)))
        named = fault.member;
      if (fault.kind == blame::either) {
        either = true;
        unfit = unfit || fault.member != -1 || !on.all.trusts(0) || !on.all.trusts(1);
      }
      in += on.as_good_as_it_says();
      ++all;
    }
    what.right += named == static_cast<int>(liar);
    what.wrong += named >= 0 && named != static_cast<int>(liar);
    what.either += either;
    what.unfit += unfit;
  }
  what.inside = static_cast<double>(in) / static_cast<double>(all);
  std::printf("  %s, %.3f ns/s: %d right, %d wrong, %d either, %.1f %% inside\n",
              tcxo ? "TCXO" : "oven", each_second, what.right, what.wrong, what.either,
              100 * what.inside);
  return what;
}

} // namespace

TEST_CASE("of two that part faster than an oven's quartz wanders, the right one is named") {
  const auto fast = drifts(false, 0.1);
  CHECK_EQ(fast.right, days);
  CHECK_EQ(fast.wrong, 0);
  CHECK(fast.inside >= 0.95);
  const auto slower = drifts(false, 0.05);
  CHECK_EQ(slower.right, days);
  CHECK_EQ(slower.wrong, 0);
  CHECK(slower.inside >= 0.95);
}

TEST_CASE("of two that part more slowly than that, neither is named and both are heard") {
  for (const auto& now : {drifts(false, 0.01), drifts(true, 0.1), drifts(true, 1)}) {
    CHECK_EQ(now.right + now.wrong, 0);
    CHECK_EQ(now.either, days);
    CHECK_EQ(now.unfit, 0);
    CHECK(now.inside >= 0.95);
  }
  CHECK(std::string_view(describe(blame::either)) ==
        "two of them part, and too slowly to tell which one is off");
}

TEST_CASE("one of two that jumps is named at once, whatever the quartz is") {
  for (const bool tcxo : {false, true})
    for (const std::size_t liar : {0u, 1u}) {
      two on(tcxo, 50);
      on.until(3 * hour);
      on.lie[liar] = 100;
      int others = 0;
      for (int second = 0; second < 1200; ++second) {
        on.next();
        others += on.all.fault().kind != blame::member ||
                  on.all.fault().member != static_cast<int>(liar) || on.all.trusts(liar);
        CHECK(on.as_good_as_it_says());
      }
      CHECK_EQ(others, 0);
    }
}

TEST_CASE("when two that parted come together again, good_to comes down and no fault is left") {
  two on(false, 60);
  on.until(3 * hour);
  CHECK(on.all.times().ensemble.good_to.ns() < 6);
  for (; on.lie[1] < 40; on.lie[1] += 0.01)
    on.next();
  CHECK(on.all.fault().kind == blame::either);
  CHECK(on.all.times().ensemble.good_to.ns() > 35);
  for (; on.lie[1] > 0; on.lie[1] -= 0.01)
    on.next();
  on.until(6 * hour);
  CHECK(on.all.fault().kind == blame::none);
  // It was taken for an error that lasts, and that is forgotten slowly.
  CHECK(on.all.times().ensemble.good_to.ns() < 13);
}

TEST_CASE("the third witness counts in what the DAC did, and forgets at a hole") {
  constexpr vtr::estimation::clock_noise steady{0, 1e-24, 0, 0};
  constexpr std::array<double, 2> noise{1e-22, 1e-22};
  // The first follows the time. The clock is steered by 0.1 ns/s, so both seem to move.
  const auto run = [&](third_witness& w, int seconds, double lie_rate, bool hole) {
    for (int second = 0; second < seconds; ++second) {
      const double steered = second == 600 ? 1e-10 : 0;
      const double own = second >= 600 ? 1e-10 * (second - 599) : 0;
      const double lie = second >= 600 ? lie_rate * (second - 599) : 0;
      if (hole && second >= 600 && second < 640)
        w.pass(steered);
      else
        w.add(steered, own, own + lie, true);
      w.judge(steady, noise);
    }
  };
  third_witness named;
  run(named, 1200, 1e-10, false);
  CHECK_EQ(named.guilty(), 1);
  CHECK(std::fabs(named.apart() - 60e-9) < 1e-9);
  third_witness agreed;
  run(agreed, 1200, 0, false);
  CHECK_EQ(agreed.guilty(), -1);
  third_witness broken; // the parting began in the hole: there is no stretch before it
  run(broken, 1200, 1e-10, true);
  CHECK_EQ(broken.guilty(), -1);
  CHECK(broken.apart() > 50e-9);
  named.forget();
  CHECK_EQ(named.guilty(), -1);
  CHECK_EQ(named.apart(), 0.0);
}

TEST_CASE("a quartz that moved against both receivers, as none of its kind does, blames neither") {
  constexpr vtr::estimation::clock_noise steady{0, 1e-24, 0, 0};
  constexpr std::array<double, 2> noise{1e-22, 1e-22};
  third_witness both, one;
  for (int second = 0; second < 1200; ++second) {
    const double moved = second >= 600 ? 1e-10 * (second - 599) : 0;
    both.add(0, moved, 2 * moved, true);
    one.add(0, 0, moved, true);
    both.judge(steady, noise);
    one.judge(steady, noise);
  }
  CHECK_EQ(both.guilty(), -1);
  CHECK_EQ(one.guilty(), 1); // the same parting, with one that the quartz agrees with
}
