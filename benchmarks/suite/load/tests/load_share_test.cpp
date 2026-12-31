// The search for a rate, against made-up servers of which it is known what they compute at each
// rate, and the search for the server's process in the kernel's lists.
#include "../server_process.hpp"
#include "../share.hpp"
#include "../steady_rate.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>
#include <vtr/io/address.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/testing/testing.hpp>

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace vtr;
using state = load::share_search::state;

namespace {

// The share that a server uses at a rate; the look's number for one that changes.
using server = std::function<double(double rate, int look)>;

struct answer {
  state end;
  double rate;
  int looks;
};

// `most` is what the server does without a rate.
answer search(double wanted, double most, const server& used, double full_share) {
  load::share_search it(wanted, most, full_share);
  if (it.now() == state::full_again)
    it.looked_full(most, full_share);
  int looks = 0;
  while (it.now() == state::looking) {
    ++looks;
    REQUIRE(looks <= load::share_search::most_looks + 2);
    const double done = std::min(it.rate(), most);
    it.looked(std::min(1.0, used(done, looks)), done >= it.rate());
  }
  return {it.now(), it.rate(), looks};
}

constexpr double shares[] = {0.05, 0.25, 0.5, 0.75, 0.9};

} // namespace

TEST_CASE("load: the rate for a share is found when each request costs the same") {
  for (const double wanted : shares) {
    const answer found =
        search(wanted, 40'000, [](double rate, int) { return rate / 40'000; }, 1.0);
    CHECK(found.end == state::found);
    CHECK_EQ(found.looks, 2); // one on each side
    CHECK(std::abs(found.rate - wanted * 40'000) < 1);
  }
}

TEST_CASE("load: the rate itself is right, whatever the server computes at each") {
  // At a low rate each request wakes the server, and at a high one it takes many at a time: under
  // 1. Requests that stand in each other's way: over 1.
  constexpr double most = 50'000;
  for (const double power : {0.4, 0.66, 1.0, 1.5, 2.2, 3.0})
    for (const double wanted : shares) {
      const answer found =
          search(wanted, most, [&](double rate, int) { return std::pow(rate / most, power); }, 1.0);
      const double right = most * std::pow(wanted, 1 / power);
      CHECK(found.end == state::found);
      // At 5 % a look half a point off, a tenth of the share, is near enough.
      CHECK(std::abs(found.rate - right) <= (wanted < 0.2 ? 0.05 : 0.015) * right);
      CHECK(found.looks <= 11);
    }
  // A part of the processors goes to something else, whatever is asked.
  for (const double base : {0.1, 0.2, 0.24}) {
    const auto busy = [&](double rate, int) { return base + (1 - base) * rate / most; };
    for (const double wanted : {0.25, 0.5, 0.75}) {
      const answer found = search(wanted, most, busy, 1.0);
      CHECK(found.end == state::found);
      CHECK(std::abs(busy(found.rate, 0) - wanted) < 0.001);
    }
  }
}

TEST_CASE("load: it is found though the looks differ, and though the server becomes faster") {
  random::generator dice({5, 1});
  constexpr int tries = 300;
  for (const double base : {0.0, 0.2})
    for (const double wanted : {0.25, 0.5, 0.75}) {
      const auto used = [&](double rate) {
        return base + (1 - base) * std::pow(rate / 20'000, base > 0 ? 1.0 : 0.7);
      };
      int settled = 0;
      double off = 0;
      for (int i = 0; i < tries; ++i) {
        // Each look is up to a point off.
        const answer found = search(
            wanted, 20'000,
            [&](double rate, int) {
              return used(rate) + (static_cast<double>(dice.below(201)) - 100) / 1e4;
            },
            1.0);
        settled += found.end == state::found ? 1 : 0;
        off += used(found.rate) - wanted;
        CHECK(std::abs(used(found.rate) - wanted) <= 0.025);
      }
      CHECK(settled >= tries * 95 / 100);
      CHECK(std::abs(off / tries) < 0.003); // neither too high nor too low, over all
    }
  // It compiles its code while it is looked at: from the third look on a request costs half.
  const answer faster = search(
      0.5, 20'000, [](double rate, int look) { return rate / (look < 3 ? 6000 : 12'000); }, 1.0);
  CHECK(faster.end == state::found);
  CHECK(std::abs(faster.rate - 6000) < 300);
}

TEST_CASE("load: a server that computes a lot without requests is looked at for longer") {
  // Four fifths of the wanted quarter are always there, so a point of it is a fifth of the rate.
  // A short look is up to a point off and one of four times the length up to half a point.
  random::generator dice({7, 1});
  constexpr int tries = 400;
  constexpr double most = 20'000;
  int longer = 0;
  double told = 0;
  const auto many = [&](double base) {
    const double right = most * (0.25 - base) / (1 - base);
    int near = 0;
    longer = 0;
    told = 0;
    for (int i = 0; i < tries; ++i) {
      load::share_search it(0.25, most, 1.0);
      while (it.now() == state::looking) {
        const double off = (static_cast<double>(dice.below(201)) - 100) / 1e4;
        longer += it.longer() ? 1 : 0;
        it.looked(base + (1 - base) * it.rate() / most + (it.longer() ? off / 2 : off), true);
      }
      CHECK(it.now() == state::found);
      near += std::abs(it.rate() - right) <= 0.1 * right ? 1 : 0;
      told += it.rate_of_a_point() / tries;
    }
    return near;
  };
  CHECK(many(0.2) >= tries * 95 / 100);
  CHECK_EQ(longer, 2 * tries);
  CHECK(told > 0.17 && told < 0.26);
  CHECK_EQ(many(0), tries);
  CHECK_EQ(longer, 0);
  CHECK(std::abs(told - 0.04) < 0.004);
}

TEST_CASE("load: longer looks that say nothing leave the rate as it was found") {
  const auto after = [](double high, bool high_held, double low, bool low_held) {
    load::share_search it(0.25, 1000, 1.0);
    const auto used = [&] { return 0.2 + 0.8 * it.rate() / 1000; };
    while (!it.longer())
      it.looked(used(), true);
    it.looked(high, high_held);
    if (it.now() == state::looking)
      it.looked(low, low_held);
    CHECK(it.now() == state::found);
    return std::abs(it.rate() - 62.5) < 0.1;
  };
  CHECK(after(0.24, true, 0.27, true)); // fewer requests, and a larger share
  CHECK(after(0.27, false, 0, true));   // not held
  CHECK(after(0.27, true, 0.24, false));
  CHECK(after(0.99, true, 0.90, true)); // far from the share
  CHECK(!after(0.27, true, 0.24, true));
}

TEST_CASE("load: two longer looks on one side of the share leave the rate at the nearer one") {
  // The line through them would go to rates at which nobody looked.
  const auto after = [](double high, double low) {
    load::share_search it(0.25, 1000, 1.0);
    while (!it.longer())
      it.looked(0.2 + 0.8 * it.rate() / 1000, true);
    std::vector<double> rates;
    for (const double share : {high, low}) {
      rates.push_back(it.rate());
      it.looked(share, true);
    }
    CHECK(it.now() == state::found);
    REQUIRE(rates[1] < rates[0]);
    rates.push_back(it.rate());
    return rates;
  };
  const std::vector<double> over = after(0.262, 0.255);
  CHECK_EQ(over[2], over[1]);
  const std::vector<double> under = after(0.245, 0.238);
  CHECK_EQ(under[2], under[0]);
  const std::vector<double> around = after(0.255, 0.245);
  CHECK(std::abs(around[2] - (around[0] + around[1]) / 2) < 0.1);
}

TEST_CASE("load: a share that the server does not get to is told as such") {
  // A database lets it do 1,000 a second, at 30 %.
  const auto waits = [](double rate, int) { return 0.3 * rate / 1000; };
  CHECK(search(0.75, 1000, waits, 0.3).end == state::too_little);
  CHECK_EQ(search(0.75, 1000, waits, 0.3).looks, 0);
  CHECK(search(0.25, 1000, waits, 0.3).end == state::found);
  // It got there without a rate, and no more: the rates that would be needed are not held.
  CHECK(search(0.5, 1000, waits, 0.5).end == state::too_little);
  // Something else in the server takes more than the share.
  CHECK(search(
            0.25, 1000, [](double rate, int) { return 0.4 + rate / 2000; }, 0.9)
            .end == state::too_much);
}

TEST_CASE("load: a server that waits is tried with four times the connections, up to 512") {
  const auto steps = [](std::size_t from) {
    std::vector<std::size_t> out;
    for (std::optional<std::size_t> next = from; (next = load::more_connections(*next));)
      out.push_back(*next);
    return out;
  };
  CHECK(steps(1) == std::vector<std::size_t>{4, 16, 64, 256, 512});
  CHECK(steps(32) == std::vector<std::size_t>{128, 512});
  CHECK(steps(511) == std::vector<std::size_t>{512});
  CHECK(steps(512).empty());
  CHECK(steps(20'000).empty());
}

TEST_CASE("load: one look at a full server with too small a share is not believed, two are") {
  load::share_search it(0.75, 1000, 0.4); // another program had the processors
  CHECK(it.now() == state::full_again);
  it.looked_full(2000, 1.0);
  CHECK(it.now() == state::looking);
  CHECK_EQ(it.rate(), 1500.0);
  load::share_search twice(0.75, 1000, 0.4);
  twice.looked_full(1000, 0.4);
  CHECK(twice.now() == state::too_little);
}

TEST_CASE("load: one look at which the server fell behind does not end the search, two do") {
  load::share_search it(0.75, 1000, 0.78);
  const double first = it.rate();
  it.looked(0.4, false);
  CHECK(it.now() == state::looking);
  CHECK_EQ(it.rate(), first);
  it.looked(0.6, true);
  CHECK(it.rate() > first);
  it.looked(0.4, false);
  CHECK(it.now() == state::looking);
  it.looked(0.4, false);
  CHECK(it.now() == state::too_little);
}

TEST_CASE("load: a server that was clearly over the share is looked at again for longer") {
  // As it went on a busy computer: full at 91 %, near the share, then two looks that fell behind.
  load::share_search it(0.75, 28'251, 0.91);
  it.looked(0.832, true);
  it.looked(0.762, true);
  for (const double share : {0.508, 0.642, 0.55}) {
    it.looked(share, false);
    REQUIRE(it.now() == state::looking);
  }
  it.looked(0.74, true); // alone again
  CHECK(it.now() == state::found);
  load::share_search never(0.75, 28'251, 0.91);
  for (int i = 0; i < 4; ++i) {
    REQUIRE(never.now() == state::looking);
    never.looked(0.5, false);
  }
  CHECK(never.now() == state::too_little);
}

TEST_CASE("load: a share that jumps ends the search with the rate at which it does") {
  // Under 5,000 a second one share, over it another.
  for (const double most : {7'000.0, 9'000.0, 10'000.0, 12'000.0, 15'000.0}) {
    const answer found =
        search(0.5, most, [](double rate, int) { return rate < 5000 ? 0.2 : 0.71; }, 1.0);
    CHECK(found.end == state::unsettled);
    CHECK_EQ(found.looks, load::share_search::most_looks);
    CHECK(std::abs(found.rate - 5000) < 250);
  }
}

namespace {

// What is measured at a share of a made-up server, whose share moves by `spread` (a standard
// deviation) from one second to the next, by a run as after_more_looks() has it; or, with
// `plainly`, for four seconds at the rate that the search found.
struct measured {
  double share;
  std::uint32_t seconds;
  std::size_t longer; // looks
};
measured measure(random::generator& dice, double wanted, double power, double spread,
                 bool plainly = false) {
  constexpr double most = 10'000;
  const auto used = [&](double rate, std::uint32_t seconds) {
    double sum = -6; // of 12 even dice: nearly normal, with a deviation of 1
    for (int i = 0; i < 12; ++i)
      sum += static_cast<double>(dice.below(4097)) / 4096;
    return std::clamp(std::pow(rate / most, power) + sum * spread / std::sqrt(seconds), 0.001, 1.0);
  };
  std::vector<load::share_look> looks;
  load::share_search it(wanted, most, 1.0);
  while (it.now() == state::looking) {
    const std::uint32_t seconds = it.longer() ? 8 : 2;
    looks.push_back({it.rate(), used(it.rate(), seconds), seconds});
    it.looked(looks.back().share, true);
  }
  if (plainly)
    return {used(it.rate(), 4), 4, 0};
  std::size_t longer = 0;
  const auto found = load::after_more_looks(
      looks, wanted, it.rate(), 4, 20, [&](std::vector<load::share_look>& all, bool long_one) {
        longer += long_one ? 1 : 0;
        const std::uint32_t seconds = long_one ? 8 : 2;
        all.push_back({it.rate(), used(it.rate(), seconds), seconds});
        return true;
      });
  REQUIRE(found);
  return {used(found->rate, found->seconds), found->seconds, longer};
}

std::vector<load::share_look> eight(double rate, std::initializer_list<double> seen) {
  std::vector<load::share_look> out;
  for (const double share : seen)
    out.push_back({rate, share, 2});
  return out;
}

} // namespace

TEST_CASE("load: a share that moves by itself is measured by more looks and a longer run") {
  random::generator dice({11, 1});
  constexpr int tries = 1000;
  // The most misses in a thousand, and how long a run is in the mean.
  struct bound {
    double wanted, spread;
    int misses;
    double shortest, longest;
  };
  for (const bound& each : {bound{0.25, 0.045, 125, 16, 20}, bound{0.5, 0.045, 50, 6, 11},
                            bound{0.75, 0.045, 50, 6, 11}, bound{0.25, 0.005, 1, 4, 4.1}})
    for (const double power : {0.7, 1.0, 1.5}) {
      int misses = 0, before = 0;
      double seconds = 0;
      std::size_t longer = 0;
      const auto missed = [&](const measured& its) {
        return std::abs(its.share - each.wanted) > load::share_may_move(each.wanted) ? 1 : 0;
      };
      for (int i = 0; i < tries; ++i) {
        const measured its = measure(dice, each.wanted, power, each.spread);
        misses += missed(its);
        seconds += its.seconds;
        longer += its.longer;
        before += missed(measure(dice, each.wanted, power, each.spread, true));
      }
      CHECK(misses <= each.misses);
      CHECK(seconds / tries >= each.shortest && seconds / tries <= each.longest);
      if (each.spread > 0.01)
        CHECK(before > 2 * misses);
      else
        CHECK_EQ(longer, 0u); // an even server costs no more than the first looks
    }
}

TEST_CASE("load: of the looks at a share those near the rate count, by their length") {
  // 100 a second for each point, exactly: the rate is right wherever the looks were.
  std::vector<load::share_look> looks;
  for (const double rate : {1800.0, 2000.0, 2200.0, 2300.0, 2400.0, 2600.0, 2900.0, 3100.0})
    looks.push_back({rate, rate / 10'000, 2});
  const auto exact = load::by_all_looks(looks, 0.25, 2400, 4, 20);
  REQUIRE(exact);
  CHECK(std::abs(exact->rate - 2500) < 0.01);
  CHECK(exact->spread < 1e-6);
  CHECK_EQ(exact->seconds, 4u);
  // Far away the share is another curve's.
  looks.push_back({9000, 0.2, 8});
  looks.push_back({500, 0.9, 8});
  CHECK(std::abs(load::by_all_looks(looks, 0.25, 2400, 4, 20)->rate - 2500) < 0.01);
  // At one rate the slope is that of a server without other work, and no look says more than the
  // rates that were tried.
  auto one = eight(2000, {0.24, 0.26, 0.24, 0.26, 0.24, 0.26, 0.24, 0.26});
  const auto level = load::by_all_looks(one, 0.25, 2000, 4, 20);
  REQUIRE(level);
  CHECK(std::abs(level->rate - 2000) < 0.01);
  // A point off in two seconds: 8 * 2 * 0.0001 / 6, the root of it.
  CHECK(std::abs(level->spread - 0.01633) < 0.0001);
  CHECK_EQ(level->seconds, 4u); // (3 * 1.633 / 2.5)^2 = 3.8
  CHECK_EQ(load::by_all_looks(one, 0.1, 2000, 4, 20)->seconds, 20u);
  CHECK(std::abs(load::by_all_looks(one, 0.3, 2000, 4, 20)->rate - 2000) < 0.01);
  // One long look counts as four short ones.
  one.push_back({2100, 0.30, 8});
  one.push_back({1900, 0.25, 2});
  CHECK(std::abs(load::by_all_looks(one, 0.25, 2000, 4, 20)->rate - 1905.8) < 0.1);
  one.resize(7);
  CHECK(!load::by_all_looks(one, 0.25, 2000, 4, 20));
}

TEST_CASE("load: a server that no longer holds the rate, or ends, is not looked at for ever") {
  int asked = 0;
  const auto never = [&](std::vector<load::share_look>&, bool) { return ++asked != 0; };
  CHECK(!load::after_more_looks({}, 0.25, 1000, 4, 20, never));
  CHECK_EQ(asked, 8);
  asked = 0;
  const auto uneven = eight(1000, {0.1, 0.4, 0.1, 0.4, 0.1, 0.4, 0.1, 0.4});
  const auto its = load::after_more_looks(uneven, 0.25, 1000, 4, 20, never);
  REQUIRE(its); // by those before
  CHECK_EQ(its->seconds, 20u);
  CHECK_EQ(asked, 5);
  asked = 0;
  const auto ends = [&](std::vector<load::share_look>&, bool) { return ++asked < 2; };
  CHECK(!load::after_more_looks({}, 0.25, 1000, 4, 20, ends));
  CHECK_EQ(asked, 2);
  asked = 0;
  CHECK(!load::after_more_looks(uneven, 0.25, 1000, 4, 20, ends));
  CHECK_EQ(asked, 2);
}

TEST_CASE("load: a run gets the seconds after which a third of what a share may move is left") {
  CHECK_EQ(load::seconds_for(0, 0.25, 4, 20), 4u);
  CHECK_EQ(load::seconds_for(0.0249, 0.25, 4, 20), 9u);
  CHECK_EQ(load::seconds_for(0.0498, 0.5, 4, 20), 9u);  // which may move twice as far
  CHECK_EQ(load::seconds_for(0.0498, 0.75, 4, 20), 9u); // and no farther
  CHECK_EQ(load::seconds_for(0.045, 0.25, 4, 20), 20u);
  CHECK_EQ(load::seconds_for(1, 0.25, 4, 20), 20u);
}

TEST_CASE("load: what a server used between two moments is its threads', and its children's") {
  using namespace vtr::literals;
  load::server_times before;
  before.at_ns = 5'000'000'000;
  before.processes = {{10, {1_s, 0_s}}, {11, {7_s, 0_s}}};
  before.threads = {{10, {1_s, 0_s}}, {11, {7_s, 0_s}}};
  load::server_times after = before;
  after.at_ns += 1'000'000'000;
  after.processes[10].computed = 1250_ms;
  after.processes[11].computed = 7980_ms;
  after.threads[10] = {1250_ms, 0_s};
  after.threads[11] = {7980_ms, 410_ms};
  const auto close = [](double value, double wanted) { return std::abs(value - wanted) < 1e-9; };
  const load::server_work both = load::work_between(before, after);
  CHECK(close(both.processors, 1.23));
  CHECK(close(both.busiest, 0.98));
  CHECK_EQ(both.busiest_one, 11);
  REQUIRE(both.threads.size() == 2);
  CHECK(close(both.threads[0], 0.25));
  CHECK(close(both.threads[1], 0.98));
  CHECK(close(both.in_line, 0.25));
  CHECK(both.computed == 1230_ms);
  // Process 11 ends after 200 ms more, and 12 is born and ends, with 300 ms: their parent has both
  // whole lives. 13 is new.
  after.processes = {{10, {1250_ms, 7500_ms}}, {13, {40_ms, 0_s}}};
  after.threads = {{10, {1250_ms, 0_s}}, {13, {40_ms, 0_s}}};
  const load::server_work gone = load::work_between(before, after);
  CHECK(gone.computed == 790_ms);
  CHECK(close(gone.busiest, 0.25));
  // One that has ended and of which nobody has taken note yet takes nothing away.
  after.processes.at(10).children = 0_s;
  CHECK(load::work_between(before, after).computed == 290_ms);
}

TEST_CASE("load: the processors that a server was given are those on which its threads agree") {
  using sets = std::vector<load::processor_set>;
  const auto on = [](unsigned long long bits) { return load::processor_set(bits); };
  const auto told = [](const sets& first, const sets& others) {
    const load::allowance its = load::allowance_of(first, others);
    return std::to_string(its.given) + " of " + std::to_string(its.all) +
           (its.threads_agree ? "" : "?");
  };
  CHECK_EQ(told({on(0b1111)}, {on(0b1111), on(0b1111)}), "4 of 4");
  CHECK_EQ(told({on(0b1111)}, {on(0b0001), on(0b0010)}), "4 of 4"); // some have one of them
  CHECK_EQ(told({on(0b0001)}, {on(0b0010), on(0b0100), on(0b0100)}), "3 of 3"); // each has its own
  CHECK_EQ(told({on(0b0001), on(0b0010)}, {}), "2 of 2");                       // two processes
  // MsQuic's, bound to each processor of the computer or to all.
  CHECK_EQ(told({on(0b0011)}, {on(0b0001), on(0b0010), on(0b0100), on(0b1000)}), "2 of 4?");
  CHECK_EQ(told({on(0b0011)}, {on(0b1111)}), "2 of 4?");
  CHECK_EQ(told({}, {on(0b0011), on(0b0110)}), "3 of 3?");
  CHECK_EQ(told({}, {}), "0 of 0");
}

TEST_CASE("load: what a script in WSL says of the databases is read as Linux tells it") {
  const auto seen = load::read_look("at 5000\n"
                                    "process 7 100 30 4096 1000 5\n"
                                    "thread 7 7 60 9 0,2\n"
                                    "thread 8 7 40 0 0,2,1023\n"
                                    "process 9 200 0 8192 3000 6\n"
                                    "thread 9 9 200 1 4\n");
  REQUIRE(seen);
  CHECK_EQ(seen->times.at_ns, 5000);
  CHECK_EQ(seen->times.processes.at(7).computed.ns, 100);
  CHECK_EQ(seen->times.processes.at(7).children.ns, 30);
  CHECK_EQ(seen->times.processes.at(9).computed.ns, 200);
  CHECK_EQ(seen->times.threads.at(8).computed.ns, 40);
  CHECK_EQ(seen->times.threads.at(7).waited.ns, 9);
  CHECK_EQ(seen->holds.memory, 4096U + 8192U + 3000U); // what they share counts once
  CHECK_EQ(seen->holds.files, 11U);
  REQUIRE(seen->first.size() == 2);
  CHECK_EQ(load::numbers_text(seen->first[0]), "0,2");
  CHECK_EQ(load::numbers_text(seen->first[1]), "4");
  REQUIRE(seen->others.size() == 1);
  CHECK_EQ(load::numbers_text(seen->others[0]), "0,2,1023");

  const std::string good = "at 5\nprocess 7 1 1 1 1 1\nthread 7 7 1 1 0\n";
  CHECK(load::read_look(good).has_value());
  for (const char* const more : {"thread 8 7 1 1\n", "thread 8 7 1 1 1024\n", "thread 8 7 1 1 x\n",
                                 "process 8 1 1 1 1\n", "at x\n", "Traceback\n", "\n"})
    CHECK(!load::read_look(good + more));
  CHECK(!load::read_look("at 5\n"));
  CHECK(!load::read_look(good.substr(good.find('\n') + 1)));
}

TEST_CASE("load: a set of processors is written by its numbers") {
  CHECK_EQ(load::numbers_text({}), "");
  CHECK_EQ(load::numbers_text(load::processor_set(0b1)), "0");
  CHECK_EQ(load::numbers_text(load::processor_set(0b11'0110'1111)), "0-3,5-6,8-9");
  load::processor_set last;
  last[1023] = true;
  CHECK_EQ(load::numbers_text(last), "1023");
  last[1022] = last[4] = true;
  CHECK_EQ(load::numbers_text(last), "4,1022-1023");
}

TEST_CASE("load: of a program's arguments only what the suite knows is kept") {
  const auto told = [](const std::vector<std::string>& arguments, std::string_view home) {
    std::string out;
    for (const std::string& each : load::arguments_to_keep(arguments, home))
      out += (out.empty() ? "" : " ") + each;
    return out;
  };
  const auto of = [&](std::vector<std::string> arguments) {
    arguments.insert(arguments.begin(), "/home/ann/shop");
    return told(arguments, "/home/ann");
  };
  CHECK_EQ(of({"--threads=4", "--listen", "127.0.0.1:80", "--connections", "100"}),
           "~/shop --threads=4 --listen 127.0.0.1:80 --connections 100");
  // A password in the forms that people give one.
  CHECK_EQ(of({"-phunter4"}), "~/shop (not kept)");
  CHECK_EQ(of({"-p", "hunter4"}), "~/shop (not kept) (not kept)");
  CHECK_EQ(of({"--password", "hunter4", "--lent", "2"}), "~/shop --password (not kept) --lent 2");
  CHECK_EQ(of({"--password", "--hunter4", "--lent", "2"}), "~/shop --password (not kept) --lent 2");
  CHECK_EQ(of({"--password=a=b", "--pin=1234", "--pin", "1234", "1234"}),
           "~/shop --password=(not kept) --pin=(not kept) --pin (not kept) (not kept)");
  CHECK_EQ(of({"--db", "host=h password=hunter4"}), "~/shop --db (not kept)");
  CHECK_EQ(of({"--Shop:Db=Password=hunter4", "DB_TOKEN=hunter4"}), "~/shop (not kept) (not kept)");
  CHECK_EQ(of({"--postgres", "postgres://ann:hunter4@127.0.0.1/shop", "--postgres=127.x"}),
           "~/shop --postgres (not kept) --postgres=(not kept)");
  CHECK_EQ(of({"--listen", "192.0.2.1:80", "--root", "/home/ann/www", "--threads="}),
           "~/shop --listen (not kept) --root (not kept) --threads=(not kept)");
  // A flag of somebody's hides what follows, unless that is an option of the suite's servers.
  CHECK_EQ(of({"--quiet", "--fast", "--fast"}), "~/shop --quiet (not kept) (not kept)");
  CHECK_EQ(of({"-p", "--hunter4"}), "~/shop (not kept) (not kept)");
  CHECK_EQ(told({"/bin/shop"}, "/"), "/bin/shop");
}

TEST_CASE("load: this program is a process with a start of its own") {
  const load::server_process own = load::server_process::this_one();
  CHECK(own.given().any());
  REQUIRE(!own.arguments().empty());
  CHECK(own.arguments()[0].contains("load_share_test"));
  CHECK(own.start().ends_with(" s after the computer's"));
}

TEST_CASE("load: this program's own work and its time in line are seen, without its children's") {
  const ::pid_t child = ::fork();
  if (child == 0) {
    ::alarm(20); // it ends also when this test does not end it
    ::pause();
    ::_exit(0);
  }
  REQUIRE(child > 0);
  const load::server_process own = load::server_process::this_one();
  const auto before = own.until_now();
  volatile unsigned turns = 0;
  while (turns < 20'000'000) {
    const unsigned now = turns;
    turns = now + 1;
  }
  const auto after = own.until_now();
  const auto others = load::server_process::named({::getppid()});
  ::kill(child, SIGKILL);
  ::waitpid(child, nullptr, 0);
  REQUIRE(before);
  REQUIRE(after);
  CHECK_EQ(after->processes.size(), 1u);
  CHECK(after->processes.contains(::getpid()));
  CHECK(after->threads.contains(::getpid()));
  CHECK(load::work_between(*before, *after).computed > 1_ms);
  // Of the program that started this one it is no part.
  REQUIRE(others);
  CHECK(!std::ranges::contains(others->numbers(), ::getpid()));
}

TEST_CASE("load: a file that opens and cannot be read ends no measurement") {
  CHECK(!load::text_of("/proc/self/stat").empty());
  CHECK_EQ(load::text_of("/proc/self"), ""); // a directory: it opens, and each read of it fails
  CHECK_EQ(load::text_of("/proc/self/no-such-file"), "");
}

TEST_CASE("load: the listening socket is the one that the kernel would choose") {
  const std::string head = "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when "
                           "retrnsmt   uid  timeout inode\n";
  const auto line = [](const std::string& at, const char* does, int socket) {
    return "   0: " + at + " 00000000:0000 " + does +
           " 00000000:00000000 00:00000000 00000000  1000        0 " + std::to_string(socket) +
           " 1 0000000000000000 100 0 0 10 0\n";
  };
  const std::string everywhere6(32, '0');
  const std::string tcp = head + line("0100007F:1F90", "0A", 11) + line("00000000:1F90", "0A", 12) +
                          line("0100007F:1F90", "01", 13) + line("0100007F:1F91", "0A", 14) +
                          line("00000000:0050", "0A", 15) + line("00000000:0050", "0A", 16);
  const std::string tcp6 = head + line(everywhere6 + ":1F90", "0A", 21) +
                           line("00000000000000000000000001000000:1F90", "0A", 22) +
                           line(everywhere6 + ":1BB0", "0A", 23);
  using sockets = std::vector<std::uint64_t>;
  const auto v4 = [&](std::uint8_t last, std::uint16_t port) {
    return load::listening_at(
        io::ipv6_endpoint(io::ipv4_endpoint(io::ipv4_address::from_octets(127, 0, 0, last), port)),
        tcp, tcp6);
  };
  const auto v6 = [&](std::uint16_t port) {
    return load::listening_at(io::ipv6_endpoint(io::ipv6_address::loopback(), port), tcp, tcp6);
  };
  CHECK(v4(1, 8080) == sockets{11});
  CHECK(v4(2, 8080) == sockets{12});
  CHECK(v4(1, 80) == (sockets{15, 16})); // one for each of the server's processes
  CHECK(v4(1, 7088) == sockets{23});     // a socket for both families
  CHECK(v6(8080) == sockets{22});
  CHECK(v6(80).empty()); // that one is for IPv4 alone
  CHECK(v4(1, 9).empty());
  // Of UDP's sockets those that have no peer; and no list is read as the other's.
  const std::string udp = head + line("0100007F:1F90", "01", 31) + line("0100007F:1F90", "07", 32);
  const io::ipv6_endpoint at(io::ipv4_endpoint(io::ipv4_address::from_octets(127, 0, 0, 1), 8080));
  CHECK(load::listening_at(at, udp, "", load::port_kind::udp) == sockets{32});
  CHECK(load::listening_at(at, udp, "", load::port_kind::tcp).empty());
  CHECK(load::listening_at(io::ipv6_endpoint(io::ipv6_address::loopback(), 8080), "",
                           head + "   0: 12:3 x\n   1: " + std::string(32, 'G') + ":1F90 a 0A\n")
            .empty());
}

TEST_CASE("load: what the server's sockets had no room for is counted from moment to moment") {
  const auto line = [](const std::string& local, int socket, int drops) {
    return "  9: " + local + " 00000000:0000 07 00000000:00000000 00:00000000 00000000  1000" +
           "        0 " + std::to_string(socket) + " 2 0000000000000000 " + std::to_string(drops) +
           "\n";
  };
  const std::string head = "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when "
                           "retrnsmt   uid  timeout inode ref pointer drops\n";
  const std::string all_v6 = std::string(32, '0');
  const auto before =
      load::losses_in(8443, head + line("0100007F:20FB", 1, 100) + line("0100007F:20FC", 2, 7),
                      head + line(all_v6 + ":20FB", 3, 5));
  CHECK(before == (load::datagram_losses{{1, 100}, {3, 5}}));
  const auto after =
      load::losses_in(8443, head + line("0100007F:20FB", 1, 130) + line("0100007F:20FC", 2, 9),
                      head + line(all_v6 + ":20FB", 3, 5) + line(all_v6 + ":20FB", 4, 2));
  CHECK(load::lost_between(before, after) == std::optional<std::uint64_t>(32)); // and a new one's
  CHECK(load::lost_between(before, before) == std::optional<std::uint64_t>(0));
  CHECK(!load::lost_between({}, after)); // the server is on another system
  CHECK(!load::lost_between(before, {}));
}
