// gpsdo::ensemble_clock: whether each of its three times is as good as it says, whether it is
// better than the clock beside it, and whom it blames.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string_view>

#include <vtr/clocksim/bench.hpp>
#include <vtr/gpsdo/ensemble_clock.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace clocksim = vtr::clocksim;
namespace gpsdo = vtr::gpsdo;
using gpsdo::blame;
using vtr::timebase::fine_duration;
using vtr::timebase::ns;
using vtr::timebase::per_million;
using vtr::timebase::s;

constexpr int hour = 3600;

// What happens to the receivers. Number 0 is the clock's own and has an antenna of its own; 1,
// a poor one, and 2 are on the roof; 3 is a TCXO.
struct situation {
  const char* name = "";
  bool tcxo = false;           // the clock's quartz is one
  double lasting = 0;          // of each receiver, ns
  double on_the_roof = 0;      // what 1 and 2 have in common, ns
  double jump = 0;             // of number 0 at six hours, ns
  double drift = 0;            // of number 0 from six hours on, ns/s
  double roof_jump = 0;        // of 1 and 2 at six hours, ns
  int gone_from = 0, gone = 0; // number 0 has no pulse, s
  bool all_gone = false;       // and nor have the others
  bool others_gone = false;    // or it has, and the others have not
  double pulls = 1;            // the DAC, as a part of what its data sheet says
  double at_least = 0.95;
};

// Four on a desk, and the clock that follows the first.
class desk {
public:
  desk(const situation& now, unsigned seed)
      : now_(now), board_(board(now), seed), poor_(params(now, 6e-9), seed + 500),
        good_(params(now, 2e-9), seed + 600),
        sky_(
            {.clock_period = 1e-13, .noise = 0, .qerr_noise = 0, .lasting = now.on_the_roof * 1e-9},
            seed + 700),
        tcxo_(clocksim::quartz::tcxo, seed + 800),
        clock({.quartz = now.tcxo ? gpsdo::quartz::tcxo : gpsdo::quartz::ovenized,
               .receiver = {.jitter = ns(2.1)},
               .timer_hz = 240'000'000,
               .knob = {.lowest = 0,
                        .highest = 65535,
                        .pull = per_million(board(now).quartz.pull.per_million() / now.pulls)}}),
        all({.members = {gpsdo::receiver{.jitter = ns(2.1)},
                         gpsdo::receiver{.jitter = ns(6.1)}.under("roof"),
                         gpsdo::receiver{.jitter = ns(2.1), .cable = ns(cable)}.under("roof"),
                         gpsdo::second_clock{.quartz = gpsdo::quartz::tcxo, .jitter = ns(1)}},
             .together = ns(now.on_the_roof > 0 ? now.on_the_roof : 1)}) {
    if (now.gone > 0 && !now.others_gone)
      REQUIRE(board_.gps().add_outage({.from = s(now.gone_from), .lasting = s(now.gone)}));
    if (now.jump != 0)
      REQUIRE(board_.gps().add_jump({.from = s(6 * hour), .later_by = ns(now.jump)}));
    if (now.roof_jump != 0) {
      REQUIRE(poor_.add_jump({.from = s(6 * hour), .later_by = ns(now.roof_jump)}));
      REQUIRE(good_.add_jump({.from = s(6 * hour), .later_by = ns(now.roof_jump)}));
    }
  }

  void next(bool call = true) {
    REQUIRE(board_.next_second());
    const auto at = board_.seconds();
    const double slip = at > 6 * hour ? now_.drift * 1e-9 * static_cast<double>(at - 6 * hour) : 0;
    const auto poor = poor_.pps(at), good = good_.pps(at);
    const double roof = sky_.pps(at).error;
    std::array<gpsdo::clock_reading, 4> seen{};
    seen[0].name = vtr::timebase::instant::from_seconds(board_.truth().seconds());
    seen[0].correction = board_.correction();
    if (board_.caught()) {
      seen[0].caught = *board_.caught();
      seen[0].correction = s(board_.correction()->seconds() + slip); // as if the edge had moved
    }
    if (!gone() || !(now_.all_gone || now_.others_gone)) {
      seen[1] = {.caught = board_.count_after(s(poor.error + roof)), .correction = s(poor.qerr)};
      seen[2] = {.caught = board_.count_after(s(good.error + roof + (cable + good_shift) * 1e-9)),
                 .correction = s(good.qerr)};
    }
    // Its second began a quarter of a second after ours, and runs away from it.
    seen[3].caught = board_.count_after(s(0.25 - tcxo_.phase() - tcxo_shift));
    tcxo_.step(s(1));
    if (no_number)
      seen[2].correction = s(std::numeric_limits<double>::quiet_NaN());
    if (!call)
      return;
    clock.second(seen[0], [&](std::int64_t code) { return board_.set_dac(code); });
    all.second(clock, {seen[0], seen[1], seen[2], seen[3]});
    first_ = seen[0].caught.has_value();
  }
  void until(int second) {
    while (board_.seconds() < second)
      next();
  }
  [[nodiscard]] int seconds() const { return static_cast<int>(board_.seconds()); }
  [[nodiscard]] bool gone() const {
    return seconds() >= now_.gone_from && seconds() < now_.gone_from + now_.gone;
  }
  [[nodiscard]] bool first_came() const { return first_; }
  // How far off the ensemble and the clock really are, ns.
  [[nodiscard]] double all_off() const {
    return board_.off(*all.time_at(clock, board_.count())).ahead().ns();
  }
  [[nodiscard]] double clock_off() const {
    return board_.off(*clock.time_at(board_.count())).ahead().ns();
  }
  [[nodiscard]] std::uint64_t count() const { return board_.count(); }

  double good_shift = 0; // of number 2, ns
  double tcxo_shift = 0; // s
  bool no_number = false;

private:
  static constexpr double cable = 50; // of number 2, ns
  static clocksim::bench_config board(const situation& now) {
    clocksim::bench_config made{.quartz =
                                    now.tcxo ? clocksim::quartz::tcxo : clocksim::quartz::ocxo};
    made.receiver.lasting = now.lasting * 1e-9;
    return made;
  }
  static clocksim::receiver_params params(const situation& now, double noise) {
    return {.noise = noise, .lasting = now.lasting * 1e-9};
  }

  situation now_;
  clocksim::bench board_;
  clocksim::gnss_receiver poor_, good_, sky_;
  clocksim::oscillator tcxo_;
  bool first_ = false;

public:
  gpsdo::clock clock;
  gpsdo::ensemble_clock<4> all;
};

#ifndef VTR_FEWER_DAYS // emulated (CMakeLists.txt): fifteen days would take four minutes
struct tally {
  double all = 0, clock = 0; // root of the mean square of what they were off, ns
};

// Every second from the first hour to the twelfth: is each time within what it says?
tally check(const situation& now) {
  long all_in = 0, clock_in = 0, raw_in = 0, seconds = 0, raws = 0;
  tally sum;
  for (unsigned seed = 1; seed <= 3; ++seed) {
    desk on(now, seed);
    on.until(hour);
    while (on.seconds() < 12 * hour) {
      on.next();
      const auto& times = on.all.times();
      const double all = on.all_off(), clock = on.clock_off();
      ++seconds;
      all_in += std::fabs(all) <= times.ensemble.good_to.ns();
      clock_in += std::fabs(clock) <= times.quartz.good_to.ns();
      sum.all += all * all;
      sum.clock += clock * clock;
      CHECK_EQ(times.receiver.has_value(), on.first_came());
      if (times.receiver) {
        ++raws;
        raw_in += std::fabs(times.receiver->off.ahead().ns() + all) <= times.receiver->good_to.ns();
      }
    }
  }
  const auto share = [](long in, long of) {
    return static_cast<double>(in) / static_cast<double>(of);
  };
  const auto root = [&](double square) { return std::sqrt(square / static_cast<double>(seconds)); };
  sum = {root(sum.all), root(sum.clock)};
  std::printf("  %-34s %6.2f %% %6.2f %% %6.2f %%   %7.2f ns %7.2f ns\n", now.name,
              100 * share(all_in, seconds), 100 * share(clock_in, seconds),
              100 * share(raw_in, raws), sum.all, sum.clock);
  CHECK(share(all_in, seconds) >= now.at_least);
  CHECK(share(clock_in, seconds) >= now.at_least);
  CHECK(share(raw_in, raws) >= now.at_least);
  return sum;
}
#endif

} // namespace

#ifndef VTR_FEWER_DAYS
TEST_CASE("each time is as good as it says, and the ensemble is better than the clock") {
  std::printf("  %-34s %8s %8s %8s   %10s %10s\n", "", "ensemble", "quartz", "receiver", "ensemble",
              "quartz");
  const auto usual = check({.name = "a day"});
  CHECK(usual.all < 0.6 * usual.clock);
  const auto lasting = check({.name = "3 ns that last, each", .lasting = 3});
  CHECK(lasting.all < 0.9 * lasting.clock);
  const auto roof = check({.name = "3 ns that last, on the roof", .on_the_roof = 3});
  CHECK(roof.all < 0.9 * roof.clock);
  const auto tcxo = check({.name = "the clock has a TCXO", .tcxo = true});
  CHECK(tcxo.all < tcxo.clock);
}

TEST_CASE("the ensemble stays right when the clock's own receiver does not") {
  const auto jump = check({.name = "it jumps by 100 ns", .jump = 100});
  CHECK(jump.all < 1);
  CHECK(jump.clock > 50); // which went along
  const auto drift = check({.name = "it drifts by 0.02 ns/s", .drift = 0.02});
  CHECK(drift.all < 0.1 * drift.clock);
  const auto gone =
      check({.name = "it is gone for 4 hours", .gone_from = 5 * hour, .gone = 4 * hour});
  CHECK(gone.all < 1);
  CHECK(gone.clock > 10);
  check({.name = "all are gone for 4 hours",
         .gone_from = 5 * hour,
         .gone = 4 * hour,
         .all_gone = true});
}

TEST_CASE("with a TCXO too, each time stays as good as it says through hours alone") {
  check({.name = "TCXO, all are gone for 4 hours",
         .tcxo = true,
         .gone_from = 5 * hour,
         .gone = 4 * hour,
         .all_gone = true});
  check({.name = "the same, its DAC pulls a third more",
         .tcxo = true,
         .gone_from = 5 * hour,
         .gone = 4 * hour,
         .all_gone = true,
         .pulls = 1.33});
}

#endif

TEST_CASE("it says who is off, and does not hear that one") {
  desk one({.jump = 100}, 1);
  one.until(6 * hour - 1);
  CHECK(one.all.fault().kind == blame::none);
  CHECK(one.all.trusts(0));
  one.next();
  CHECK(one.all.fault().kind == blame::member);
  CHECK_EQ(one.all.fault().member, 0);
  CHECK(!one.all.trusts(0));
  CHECK(one.all.trusts(1));
  CHECK(std::fabs(one.all.times().receiver->off.behind().ns() - 100) < 15);
  one.until(8 * hour); // it stays where it is, and is not believed for that
  CHECK(!one.all.trusts(0));
  CHECK(one.all.fault().kind == blame::member);
  CHECK(std::fabs(one.all_off()) < 3);

  desk roof({.roof_jump = 100}, 1);
  roof.until(6 * hour);
  CHECK(roof.all.fault().kind == blame::source);
  CHECK_EQ(roof.all.fault().member, 1);
  CHECK(std::string_view(describe(blame::source)) == "those under one sky are off");
  roof.until(7 * hour);
  CHECK(std::fabs(roof.all_off()) < 3);
  CHECK(roof.all.fault().kind == blame::source);
  CHECK_EQ(roof.all.fault().member, 1);
}

TEST_CASE("a receiver that was off is believed again once it agrees with the others") {
  desk on({}, 6);
  on.until(3 * hour);
  on.good_shift = 60;
  on.until(3 * hour + 600);
  CHECK(!on.all.trusts(2));
  on.good_shift = 0;
  on.until(3 * hour + 600 + 200);
  CHECK(on.all.trusts(2));
  CHECK(on.all.fault().kind == blame::none);
  CHECK(std::fabs(on.all_off()) < 3);
}

TEST_CASE("the only receivers left are followed where they go") {
  // Number 0 is gone, and the two on the roof move together: nobody can say that they are wrong.
  desk on({.roof_jump = 100, .gone_from = 5 * hour, .gone = 3 * hour}, 7);
  on.until(6 * hour + 300);
  CHECK(on.all.trusts(1));
  CHECK(on.all.trusts(2));
  CHECK(std::fabs(on.all_off() + 100) < 5);
}

TEST_CASE("of two under one sky, one that jumps alone is not followed") {
  desk on({.gone_from = 5 * hour, .gone = 3 * hour}, 7);
  on.until(6 * hour);
  on.good_shift = 100;
  int heard = 0;
  double furthest = 0;
  while (on.seconds() < 7 * hour) { // not once in the hour
    on.next();
    heard += on.all.trusts(2) ? 1 : 0;
    furthest = std::fmax(furthest, std::fabs(on.all_off()));
  }
  CHECK_EQ(heard, 0);
  CHECK(furthest < 5);
  CHECK(on.all.trusts(1));
  CHECK_EQ(on.all.fault().member, 2);
}

TEST_CASE("when the others are gone, one that is off is believed as the rest grows unsure") {
  situation now{.jump = 100, .gone_from = 7 * hour, .gone = 12 * hour};
  now.others_gone = true;
  desk on(now, 8);
  on.until(7 * hour + 1);
  CHECK(!on.all.trusts(0));
  double grown = 0;
  while (!on.all.trusts(0) && on.seconds() < 18 * hour) {
    on.next();
    if (!on.all.trusts(0))
      grown = on.all.times().ensemble.good_to.ns();
  }
  CHECK(on.all.trusts(0));
  CHECK(grown > 50); // about as far as it is off, and not before
}

TEST_CASE("it begins when the clock has locked, and keeps up with it") {
  desk on({}, 2);
  while (on.clock.status().mode != gpsdo::mode::lock) {
    CHECK(!on.all.time_at(on.clock, 0));
    CHECK(!on.all.pulse_of(1));
    CHECK(!on.all.trusts(1));
    CHECK(!on.all.times().ensemble.good_to.finite());
    on.next();
  }
  CHECK(on.all.time_at(on.clock, on.count()).has_value());
  on.until(2 * hour);
  // Five calls missed: the clock finds out by its next pulse, and so does the ensemble.
  for (int i = 0; i < 5; ++i)
    on.next(false);
  on.until(2 * hour + 60);
  CHECK(std::fabs(on.all_off()) < 3);
  CHECK(on.all.trusts(2));
  CHECK(on.all.trusts(3));
  // Called twice in a second: nothing happens.
  const auto before = on.all.times().quartz.good_to.ns();
  on.all.second(on.clock, {{}, {}, {}, {}});
  CHECK_EQ(on.all.times().quartz.good_to.ns(), before);
  CHECK(on.all.pulse_of(1).has_value());
}

TEST_CASE("a second clock crosses the half of the second without a word") {
  const auto place = [](desk& on) { return on.all.pulse_of(3)->off.behind().seconds(); };
  desk first({}, 4);
  first.until(2 * hour);
  const double before = place(first);
  CHECK(std::fabs(before - 0.25) < 0.02);
  first.until(3 * hour);
  const double after = place(first);
  REQUIRE(std::fabs(after - before) > 1e-5); // it runs at a rate of its own
  // The same one again, shifted so that it is at the half between the two hours.
  desk on({}, 4);
  const double half = after > before ? 0.5 : -0.5;
  on.tcxo_shift = (before + after) / 2 - half;
  on.until(2 * hour);
  CHECK(std::fabs(place(on)) < 0.5);
  int distrusted = 0;
  while (on.seconds() < 3 * hour) {
    on.next();
    distrusted += !on.all.trusts(3);
  }
  CHECK(std::fabs(place(on)) > 0.5);
  CHECK_EQ(distrusted, 0);
}

TEST_CASE("a correction that is no number is no pulse") {
  desk on({}, 5);
  on.until(2 * hour);
  on.no_number = true;
  on.next();
  CHECK(!on.all.pulse_of(2));
  CHECK(!on.all.trusts(2));
  CHECK(on.all.trusts(1));
  CHECK(std::isfinite(on.all_off()));
}

TEST_CASE("what cannot be an ensemble is refused") {
  using config = gpsdo::ensemble_clock_config<2>;
  const gpsdo::receiver good{.jitter = ns(2)};
  const gpsdo::second_clock tcxo{.quartz = gpsdo::quartz::tcxo, .jitter = ns(1)};
  CHECK(config{.members = {good, tcxo}}.valid());
  CHECK(config{.members = {good, good}}.valid());
  CHECK(config{.members = {good.under("a"), good.under("b")}}.valid());
  CHECK(config{.members = {good.under("a"), good.under("a")}, .together = ns(1)}.valid());
  CHECK(!config{.members = {good.under("a"), good.under("a")}}.valid()); // how far?
  CHECK(!config{.members = {good, good}, .together = ns(-1)}.valid());
  CHECK(!config{.members = {tcxo, tcxo}}.valid()); // who knows the time?
  CHECK(!config{.members = {good, gpsdo::receiver{.jitter = ns(0)}}}.valid());
  CHECK(tcxo.valid());
  CHECK(!gpsdo::second_clock{.quartz = gpsdo::quartz::tcxo, .jitter = ns(0)}.valid());
}
