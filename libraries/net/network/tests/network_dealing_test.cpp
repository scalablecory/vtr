// Things dealt out to several cores (vtr/net/detail/dealing.hpp): how evenly, what becomes of
// those at a core that stands still, is full or leaves, a long run beside a plain model, and
// threads, for ThreadSanitizer. Every schedule of a few steps: network_dealing_model_test.cpp.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <random>
#include <thread>
#include <vector>
#include <vtr/net/detail/dealing.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::detail::dealt;

namespace {

constexpr auto no_ring = [](std::size_t) noexcept {};
constexpr auto no_drop = [](int) noexcept {};

// Cores with one port or two.
template <std::size_t Room>
struct table {
  using dealer_type = net::detail::dealer<int, Room>;
  explicit table(std::size_t n) : cores(n), seats(n), others(n) {
    for (auto& one : seats)
      one.join();
    for (auto& one : others)
      one.join();
  }
  std::vector<typename dealer_type::core_type> cores;
  std::vector<typename dealer_type::seat_type> seats;
  std::vector<typename dealer_type::seat_type> others;
  dealer_type dealer{seats, cores};
  dealer_type other{others, cores};

  // Takes all that waits at a core.
  std::vector<int> drain(std::size_t i) { return drain(seats[i]); }
  static std::vector<int> drain(typename dealer_type::seat_type& seat) {
    std::vector<int> all;
    bool counts = false;
    for (int thing = 0; seat.take(thing, counts);)
      all.push_back(thing);
    return all;
  }
  // A core that looks at the first port alone goes to sleep.
  void sleeps(std::size_t i) {
    CHECK(seats[i].prepare_sleep());
    cores[i].idle(true);
  }
};

// One core of the plain model.
struct plain {
  struct waiting {
    int thing = 0;
    bool withdrawn = false;
    int moves = 0;
    int patience = 1; // looks
    int excused = 0;  // looks at a core that has not run yet
  };
  std::deque<waiting> cells;
  std::size_t has = 0; // that it took and that have not ended
  bool idle = false;
  bool rung = false;   // was idle until something came, and has not run since
  bool helps = false;  // was idle until something of this look came
  bool missed = false; // something was withdrawn since it last looked
  bool away = false;
  bool bell = false; // it sleeps until it is rung for something here
  [[nodiscard]] bool still() const { return missed || away; }
  void given(const waiting& one) {
    cells.push_back(one);
    if (std::exchange(bell, false) && idle) {
      helps = rung = true;
      idle = false;
    }
  }
};

template <std::size_t Room>
void spreads(int things) {
  table<Room> on(16);
  std::vector<int> seen(static_cast<std::size_t>(things));
  std::vector<std::size_t> has(16);
  for (int i = 0; i < things; ++i)
    CHECK(on.dealer.deal(i, true, no_ring) == dealt::given);
  CHECK_EQ(on.dealer.held(), static_cast<std::uint64_t>(things));
  for (std::size_t i = 0; i < 16; ++i)
    for (const int thing : on.drain(i)) {
      ++has[i];
      ++seen[static_cast<std::size_t>(thing)];
    }
  CHECK(std::ranges::all_of(seen, [](int n) { return n == 1; }));
  const auto [least, most] = std::ranges::minmax(has);
  CHECK(most - least <= 1);
}

} // namespace

TEST_CASE("dealing: bursts of 64 and of 10,000 leave no core with two more than another") {
  spreads<1024>(64);
  spreads<1024>(10'000);
}

TEST_CASE("dealing: the core whose things have ended gets the next ones") {
  table<8> on(3);
  for (int i = 0; i < 6; ++i)
    CHECK(on.dealer.deal(i, true, no_ring) == dealt::given);
  CHECK_EQ(on.drain(1).size(), 2U);
  on.seats[1].ended();
  on.seats[1].ended();
  CHECK_EQ(on.dealer.held(), 4U);
  CHECK(on.dealer.deal(10, true, no_ring) == dealt::given);
  CHECK(on.dealer.deal(11, true, no_ring) == dealt::given);
  CHECK(on.drain(1) == std::vector<int>({10, 11}));
}

TEST_CASE("dealing: a core's number is that of all its ports") {
  table<8> on(2);
  CHECK(on.dealer.deal(1, true, no_ring) == dealt::given); // the first core
  CHECK(on.other.deal(2, true, no_ring) == dealt::given);  // the second one
  CHECK_EQ(on.drain(0).size(), 1U);
  int thing = 0;
  bool counts = false;
  CHECK(!on.others[0].take(thing, counts));
  CHECK(on.others[1].take(thing, counts));
  CHECK_EQ(on.dealer.held(), 1U); // each port's own
}

TEST_CASE("dealing: what is still open at a port that was closed is in its core's number") {
  using dealer_type = net::detail::dealer<int, 8>;
  std::vector<dealer_type::core_type> cores(2);
  std::vector<dealer_type::seat_type> closed(2);
  std::vector<dealer_type::seat_type> open(2);
  closed[0].join();
  {
    dealer_type first(closed, cores);
    CHECK(first.deal(1, true, no_ring) == dealt::given);
    CHECK(first.deal(2, true, no_ring) == dealt::given);
  }
  dealer_type second(open, cores);
  open[0].join();
  open[1].join();
  CHECK(second.deal(3, true, no_ring) == dealt::given);
  CHECK(second.deal(4, true, no_ring) == dealt::given);
  int thing = 0;
  bool counts = false;
  CHECK(!open[0].take(thing, counts));
  CHECK(open[1].take(thing, counts));
}

TEST_CASE("dealing: a core learns with each thing whether it counts") {
  table<8> on(1);
  CHECK(on.dealer.deal(1, false, no_ring) == dealt::given);
  CHECK(on.dealer.deal(2, true, no_ring) == dealt::given);
  int thing = 0;
  bool counts = true;
  CHECK(on.seats[0].take(thing, counts));
  CHECK(!counts);
  CHECK(on.seats[0].take(thing, counts));
  CHECK(counts);
}

TEST_CASE("dealing: the counters may wrap") {
  using dealer_type = net::detail::dealer<int, 4>;
  constexpr std::size_t start = SIZE_MAX - 5; // the 32 bits of the load wrap too
  std::array<dealer_type::core_type, 2> cores;
  std::array<dealer_type::seat_type, 2> seats{dealer_type::seat_type(start),
                                              dealer_type::seat_type(start)};
  dealer_type dealer(seats, cores);
  seats[0].join();
  seats[1].join();
  for (int next = 0; next < 12; ++next) {
    CHECK_EQ(dealer.held(), 0U);
    CHECK(dealer.deal(next, true, no_ring) == dealt::given); // to the first core
    CHECK_EQ(dealer.held(), 1U);
    cores[1].idle(true);
    CHECK(dealer.look(no_ring, no_drop));
    CHECK(dealer.look(no_ring, no_drop)); // on to the second
    int thing = -1;
    bool counts = false;
    CHECK(!seats[0].take(thing, counts));
    CHECK(seats[1].take(thing, counts));
    CHECK_EQ(thing, next);
    seats[1].ended();
    CHECK(!dealer.look(no_ring, no_drop));
  }
  CHECK_EQ(dealer.moved(), 12U);
}

TEST_CASE("dealing: what does not count is given and is in no number") {
  table<8> on(2);
  CHECK(on.dealer.deal(1, false, no_ring) == dealt::given);
  CHECK_EQ(on.dealer.held(), 0U);
  // Withdrawn and given to another, it still counts for nobody.
  on.cores[1].idle(true);
  CHECK(on.dealer.look(no_ring, no_drop));
  CHECK(on.dealer.look(no_ring, no_drop));
  CHECK(on.drain(0).empty());
  CHECK_EQ(on.dealer.held(), 0U);
  CHECK(on.drain(1) == std::vector<int>({1}));
}

TEST_CASE("dealing: what a core does not take by the second look goes to one that sleeps") {
  table<8> on(3);
  std::vector<std::size_t> rung;
  const auto ring = [&](std::size_t i) noexcept { rung.push_back(i); };
  CHECK(on.dealer.deal(1, true, ring) == dealt::given); // to the first core, which computes
  CHECK(on.dealer.look(ring, no_drop));                 // seen once
  CHECK(on.dealer.look(ring, no_drop));                 // nobody sleeps: it stays
  on.cores[2].idle(true);
  CHECK(on.seats[2].prepare_sleep());
  CHECK(on.dealer.look(ring, no_drop));
  CHECK(rung == std::vector<std::size_t>({2}));
  CHECK(on.drain(2) == std::vector<int>({1}));
  CHECK(!on.dealer.look(ring, no_drop)); // nothing waits
  CHECK_EQ(on.dealer.held(), 1U);
  CHECK(on.drain(0).empty()); // it finds that it was withdrawn
}

TEST_CASE("dealing: what a look gives to a core before it in the row still waits") {
  table<8> on(2);
  CHECK(on.dealer.deal(0, true, no_ring) == dealt::given);
  CHECK(on.dealer.deal(1, true, no_ring) == dealt::given);
  CHECK(on.drain(0) == std::vector<int>({0}));
  CHECK(on.dealer.look(no_ring, no_drop));
  on.cores[0].idle(true);
  CHECK(on.dealer.look(no_ring, no_drop)); // the second core's goes to the first
  on.seats[0].leave();
  CHECK(on.dealer.look(no_ring, no_drop)); // and is not lost when that one leaves
  CHECK(on.drain(1) == std::vector<int>({1}));
}

TEST_CASE("dealing: a core that stands still gets nothing more until it has looked") {
  table<8> on(2);
  on.cores[1].idle(true);
  CHECK(on.dealer.deal(0, true, no_ring) == dealt::given);
  CHECK(on.dealer.look(no_ring, no_drop));
  CHECK(on.dealer.look(no_ring, no_drop));
  for (int i = 1; i < 6; ++i)
    CHECK(on.dealer.deal(i, true, no_ring) == dealt::given);
  CHECK(on.drain(1) == std::vector<int>({0, 1, 2, 3, 4, 5}));
  CHECK(on.drain(0).empty()); // has looked
  CHECK(on.dealer.deal(6, true, no_ring) == dealt::given);
  CHECK(on.drain(0) == std::vector<int>({6}));
}

TEST_CASE("dealing: a core that stands still at one port gets nothing at another") {
  table<8> on(2);
  on.cores[1].idle(true);
  CHECK(on.dealer.deal(0, true, no_ring) == dealt::given);
  CHECK(on.dealer.look(no_ring, no_drop));
  CHECK(on.dealer.look(no_ring, no_drop)); // taken away from the first core
  int thing = 0;
  bool counts = false;
  for (int i = 1; i < 4; ++i) {
    CHECK(on.other.deal(i, true, no_ring) == dealt::given);
    CHECK(!on.others[0].take(thing, counts));
    CHECK(on.others[1].take(thing, counts));
  }
  CHECK(on.drain(0).empty()); // has looked
  CHECK(on.other.deal(4, true, no_ring) == dealt::given);
  CHECK(on.others[0].take(thing, counts));
}

TEST_CASE("dealing: a core that has left one port, or is away there, gets its part at another") {
  for (const bool leaves : {true, false}) {
    table<8> on(2);
    CHECK(on.dealer.deal(0, true, no_ring) == dealt::given); // to the first core
    leaves ? on.seats[0].leave() : on.seats[0].away();
    on.cores[1].idle(true);
    (void)on.dealer.look(no_ring, no_drop);
    (void)on.dealer.look(no_ring, no_drop);
    CHECK(on.drain(1) == std::vector<int>({0})); // taken away from the first, which never sees it
    on.seats[1].ended();
    std::array<std::size_t, 2> has{};
    for (int i = 0; i < 10; ++i) {
      CHECK(on.other.deal(i, true, no_ring) == dealt::given);
      for (std::size_t core = 0; core < 2; ++core)
        has[core] += on.drain(on.others[core]).size();
    }
    CHECK_EQ(has[0], 5U);
    CHECK_EQ(has[1], 5U);
  }
}

TEST_CASE("dealing: a core that was given something where it is away sleeps on, and helps") {
  table<8> on(2);
  std::vector<std::size_t> rung;
  const auto ring = [&](std::size_t i) noexcept { rung.push_back(i); };
  on.seats[0].away();
  on.seats[1].away();
  CHECK(on.others[0].prepare_sleep());
  on.cores[0].idle(true);
  CHECK(on.dealer.deal(0, true, ring) == dealt::given); // to the first core
  CHECK(rung.empty());
  CHECK(on.other.deal(1, true, ring) == dealt::given); // to the second, which computes
  CHECK(on.other.look(ring, no_drop));
  CHECK(on.other.look(ring, no_drop));
  CHECK(rung == std::vector<std::size_t>({0}));
  CHECK(on.drain(on.others[0]) == std::vector<int>({1}));
}

TEST_CASE("dealing: one look moves all that waits too long, evenly to those that sleep") {
  table<1024> on(4);
  for (int i = 0; i < 400; ++i)
    CHECK(on.dealer.deal(i, true, no_ring) == dealt::given);
  for (const std::size_t i : {1U, 2U}) { // the first and the last compute
    CHECK_EQ(on.drain(i).size(), 100U);
    on.cores[i].idle(true);
  }
  CHECK(on.dealer.look(no_ring, no_drop));
  CHECK(on.dealer.look(no_ring, no_drop));
  CHECK_EQ(on.dealer.moved(), 200U);
  CHECK_EQ(on.drain(1).size(), 100U);
  CHECK_EQ(on.drain(2).size(), 100U);
}

TEST_CASE("dealing: a thing between cores that wake slowly waits twice as long each time") {
  table<8> on(2);
  CHECK(on.dealer.deal(0, true, no_ring) == dealt::given);
  std::size_t where = 0;
  const auto ring = [&](std::size_t i) noexcept { where = i; };
  std::vector<int> moved_at;
  for (int look = 0; look < 600; ++look) {
    // The other one wakes when the thing has gone on, and sleeps again; this one computes.
    const std::size_t late = 1 - where;
    on.cores[where].idle(false);
    CHECK(on.drain(late).empty());
    on.cores[late].idle(true);
    CHECK(on.seats[late].prepare_sleep());
    CHECK(on.dealer.look(ring, no_drop));
    if (where == late)
      moved_at.push_back(look);
  }
  CHECK(moved_at == std::vector<int>({1, 3, 6, 11, 20, 37, 70, 135, 264, 393, 522}));
  CHECK(on.drain(where) == std::vector<int>({0}));
}

TEST_CASE("dealing: a core that was rung and has not run yet keeps its things for 16 looks") {
  // Whether the core runs before the look `runs_at`, and then computes.
  const auto moved_at = [](int runs_at) {
    table<8> on(2);
    on.sleeps(0);
    on.sleeps(1);
    CHECK(on.dealer.deal(0, true, no_ring) == dealt::given);
    int look = 0;
    for (; on.dealer.moved() == 0 && look < 100; ++look) {
      if (look == runs_at)
        on.cores[0].idle(false);
      CHECK(on.dealer.look(no_ring, no_drop));
    }
    CHECK(on.drain(1) == std::vector<int>({0}));
    return look - 1;
  };
  CHECK_EQ(moved_at(100), 17); // it never runs: the first look only saw it
  CHECK_EQ(moved_at(5), 5);
  CHECK_EQ(moved_at(0), 1);
}

TEST_CASE("dealing: after a refusal a look is due until the thing has a place") {
  table<2> on(1);
  CHECK(on.dealer.deal(0, true, no_ring) == dealt::given);
  CHECK(on.dealer.deal(1, true, no_ring) == dealt::given);
  CHECK(on.dealer.deal(2, true, no_ring) == dealt::full);
  CHECK(on.drain(0) == std::vector<int>({0, 1})); // and it rings nobody
  CHECK(on.dealer.look(no_ring, no_drop));
  CHECK(on.dealer.deal(2, true, no_ring) == dealt::given);
  CHECK(on.drain(0) == std::vector<int>({2}));
  CHECK(!on.dealer.look(no_ring, no_drop));
}

TEST_CASE("dealing: full cores refuse, and the room of a withdrawn thing comes back once seen") {
  table<2> on(2);
  for (int i = 0; i < 4; ++i)
    CHECK(on.dealer.deal(i, true, no_ring) == dealt::given);
  CHECK(on.dealer.deal(4, true, no_ring) == dealt::full);
  CHECK_EQ(on.dealer.held(), 4U);
  CHECK(on.drain(1) == std::vector<int>({1, 3}));
  CHECK(on.dealer.deal(4, true, no_ring) == dealt::given);
  CHECK(on.drain(1) == std::vector<int>({4}));
  CHECK(on.drain(0) == std::vector<int>({0, 2}));
}

TEST_CASE("dealing: what waits at a core that has left goes to the others at once") {
  table<8> on(2);
  for (int i = 0; i < 4; ++i)
    CHECK(on.dealer.deal(i, true, no_ring) == dealt::given);
  on.seats[0].leave();
  CHECK(on.dealer.look(no_ring, no_drop)); // the second core has them now, asleep or not
  CHECK(on.drain(1) == std::vector<int>({1, 3, 0, 2}));
  CHECK(on.dealer.deal(4, true, no_ring) == dealt::given);
  CHECK(on.drain(1) == std::vector<int>({4}));
}

TEST_CASE("dealing: a core that has left leaves its things until there is room for them") {
  table<2> on(2);
  for (int i = 0; i < 4; ++i)
    CHECK(on.dealer.deal(i, true, no_ring) == dealt::given);
  on.seats[0].leave();
  int back = 0;
  const auto drop = [&](int) noexcept { ++back; };
  CHECK(on.dealer.look(no_ring, drop)); // the other one is full
  CHECK(on.drain(1) == std::vector<int>({1, 3}));
  CHECK(on.dealer.look(no_ring, drop));
  CHECK(on.drain(1) == std::vector<int>({0, 2}));
  CHECK_EQ(back, 0);
}

TEST_CASE("dealing: nobody takes part, before and after") {
  using dealer_type = net::detail::dealer<int, 4>;
  std::vector<dealer_type::core_type> cores(2);
  std::vector<dealer_type::seat_type> seats(2);
  dealer_type dealer(seats, cores);
  CHECK(dealer.deal(0, true, no_ring) == dealt::nobody);
  seats[0].join();
  CHECK(dealer.deal(1, true, no_ring) == dealt::given);
  CHECK(dealer.deal(2, true, no_ring) == dealt::given);
  seats[0].leave();
  std::vector<int> back;
  CHECK(!dealer.look(no_ring, [&](int thing) noexcept { back.push_back(thing); }));
  CHECK(back == std::vector<int>({1, 2}));
  CHECK_EQ(dealer.held(), 0U);
  CHECK(dealer.deal(3, true, no_ring) == dealt::nobody);
}

TEST_CASE("dealing: a core that is away gets nothing but when all are, and then nobody looks") {
  table<8> on(2);
  on.seats[0].away();
  for (int i = 0; i < 3; ++i)
    CHECK(on.dealer.deal(i, true, no_ring) == dealt::given);
  CHECK(on.drain(1) == std::vector<int>({0, 1, 2}));
  on.seats[1].away();
  CHECK(on.dealer.deal(3, true, no_ring) == dealt::given); // the first has the fewest
  CHECK(!on.dealer.look(no_ring, no_drop));                // who joins rings
  on.seats[1].join();
  on.cores[1].idle(true);
  CHECK(on.dealer.look(no_ring, no_drop));
  CHECK(on.drain(1) == std::vector<int>({3}));
  CHECK(on.drain(0).empty());
}

TEST_CASE("dealing: what a core got before it was away goes on at the second look") {
  table<8> on(2);
  on.sleeps(0);
  on.sleeps(1);
  CHECK(on.dealer.deal(0, true, no_ring) == dealt::given); // it is rung, which excuses it
  on.seats[0].away();
  CHECK(on.dealer.look(no_ring, no_drop));
  CHECK_EQ(on.dealer.moved(), 0U);
  CHECK(on.dealer.look(no_ring, no_drop));
  CHECK_EQ(on.dealer.moved(), 1U);
  CHECK(on.drain(1) == std::vector<int>({0}));
}

TEST_CASE("dealing: what waits as the last core leaves is kept for one that is to come") {
  using dealer_type = net::detail::dealer<int, 4>;
  std::vector<dealer_type::core_type> cores(2);
  std::vector<dealer_type::seat_type> seats(2);
  dealer_type dealer(seats, cores);
  seats[0].join();
  CHECK(dealer.deal(1, true, no_ring) == dealt::given);
  seats[0].leave();
  int back = 0;
  const auto drop = [&](int) noexcept { ++back; };
  CHECK(!dealer.look(no_ring, drop, true)); // and it rings
  seats[1].join();
  CHECK(dealer.look(no_ring, drop, true));
  CHECK_EQ(back, 0);
  int thing = 0;
  bool counts = false;
  CHECK(seats[1].take(thing, counts));
  CHECK_EQ(thing, 1);
}

// Beside a model that keeps every thing in a list: who may have it, and how many each has.
TEST_CASE("dealing: a long run gives what a plain model gives") {
  constexpr std::size_t cores = 5;
  constexpr std::size_t room = 4;
  std::array<int, 8> happened{};
  for (unsigned seed = 1; seed <= 40; ++seed) {
    std::mt19937 random(seed);
    table<room> on(cores);
    std::array<plain, cores> all{};
    std::size_t last = cores - 1;
    const auto load = [&](std::size_t i) {
      return all[i].has + static_cast<std::size_t>(std::ranges::count_if(
                              all[i].cells, [](const auto& c) { return !c.withdrawn; }));
    };
    const auto chosen = [&](std::optional<std::size_t> but) -> std::optional<std::size_t> {
      std::optional<std::size_t> best;
      for (std::size_t k = 1; k <= cores; ++k) {
        const std::size_t core = (last + k) % cores;
        const plain& one = all[core];
        if (one.cells.size() == room)
          continue;
        if (but && (core == *but || one.still() || !(one.idle || one.helps)))
          continue;
        if (!best ||
            std::pair(one.still(), load(core)) < std::pair(all[*best].still(), load(*best)))
          best = core;
      }
      return best;
    };
    int next = 0;
    bool refused = false; // the last one that was dealt
    for (int step = 0; step < 5000; ++step) {
      const std::size_t who = random() % cores;
      // At times most are away for long, so that all are now and then.
      if (random() % 8 == 0) {
        plain& one = all[random() % cores];
        one.away = random() % 1000 < (step / 1000 % 2 == 0 ? 100U : 900U);
        auto& seat = on.seats[static_cast<std::size_t>(&one - all.data())];
        one.away ? seat.away() : seat.join();
      }
      // Many things for quick cores, or few for those that hardly look: 9 is the dealer's look.
      const auto what = std::array{"0000556789", "0578889999"}[seed % 2][random() % 10] - '0';
      if (what < 5) {
        const auto to = chosen(std::nullopt);
        CHECK(on.dealer.deal(next, true, no_ring) == (to ? dealt::given : dealt::full));
        ++happened[to ? 0 : 1];
        refused = !to;
        if (to) {
          all[*to].given({.thing = next});
          last = *to;
        }
        ++next;
      } else if (what < 7) {
        std::vector<int> expected;
        for (const auto& one : all[who].cells)
          if (!one.withdrawn)
            expected.push_back(one.thing);
        all[who].has += expected.size();
        all[who].cells.clear();
        all[who].missed = false;
        CHECK(on.drain(who) == expected);
      } else if (what == 7) {
        for (; all[who].has != 0; --all[who].has)
          on.seats[who].ended();
      } else if (what == 8) {
        all[who].idle = !all[who].idle && !all[who].rung;
        all[who].rung = false;
        all[who].bell = all[who].idle && !all[who].away && all[who].cells.empty();
        if (!all[who].idle)
          on.seats[who].awake();
        else if (!all[who].away)
          CHECK_EQ(on.seats[who].prepare_sleep(), all[who].bell);
        on.cores[who].idle(all[who].idle);
      } else {
        std::array<std::size_t, cores> before{};
        for (std::size_t i = 0; i < cores; ++i) {
          before[i] = all[i].cells.size();
          all[i].helps = false;
        }
        for (std::size_t from = 0; from < cores; ++from)
          for (std::size_t at = 0; at < before[from]; ++at) {
            auto& one = all[from].cells[at];
            if (one.withdrawn)
              continue;
            if (one.patience != 0) {
              --one.patience;
              continue;
            }
            if (all[from].away)
              ++happened[6];
            if (all[from].rung && !all[from].away && one.excused != 16) {
              ++one.excused;
              ++happened[5];
              continue;
            }
            const auto to = chosen(from);
            if (!to)
              continue;
            one.withdrawn = true;
            all[from].missed = true;
            const int moves = std::min(one.moves + 1, 8);
            all[*to].given({.thing = one.thing, .moves = moves, .patience = 1 << (moves - 1)});
            last = *to;
            ++happened[2];
            if (moves > 2)
              ++happened[4];
          }
        bool waits = refused;
        for (const auto& core : all)
          for (const auto& one : core.cells)
            waits |= !one.withdrawn;
        if (std::ranges::all_of(all, [](const plain& one) { return one.away; })) {
          happened[7] += waits ? 1 : 0;
          waits = false;
        }
        CHECK_EQ(on.dealer.look(no_ring, no_drop), waits);
        ++happened[3];
      }
      std::size_t held = 0;
      for (std::size_t i = 0; i < cores; ++i)
        held += load(i);
      CHECK_EQ(on.dealer.held(), held);
    }
  }
  // Given, refused, moved, looks, moved for the third time or more, excused, due to go from one
  // that is away, and waiting while all are.
  for (const int times : happened)
    CHECK_EQ(std::min(times, 200), 200);
}

// Nothing else that the two threads do puts their steps in an order, so ThreadSanitizer sees when
// a cell's own state does not.
TEST_CASE("dealing: a thread that only takes gets each thing whole") {
  constexpr int things = 1000; // each may cost a turn of the system's scheduler
  table<2> on(1);
  std::vector<int> taken;
  std::thread core([&] {
    int thing = 0;
    bool counts = false;
    while (taken.size() < things)
      if (on.seats[0].take(thing, counts))
        taken.push_back(thing);
      else
        std::this_thread::yield();
  });
  for (int i = 0; i < things; ++i)
    while (on.dealer.deal(i, false, no_ring) != dealt::given)
      std::this_thread::yield();
  core.join();
  bool in_order = true;
  for (int i = 0; i < things; ++i)
    in_order &= taken[static_cast<std::size_t>(i)] == i;
  CHECK(in_order);
}

TEST_CASE("dealing: threads that take, sleep, stand still and leave lose nothing at two ports") {
  constexpr std::size_t cores = 4;
  constexpr int things = 20'000;
  table<16> on(cores);
  std::array<std::atomic<std::uint32_t>, cores> bells{};
  std::vector<std::atomic<int>> taken(things);
  std::atomic<bool> wrong = false;
  std::atomic<bool> moved = false; // something went from one core to another
  std::atomic<bool> done = false;
  std::vector<std::thread> threads;
  for (std::size_t who = 0; who < cores; ++who)
    threads.emplace_back([&, who] {
      const std::array both{&on.seats[who], &on.others[who]};
      for (int count = 0;;) {
        int thing = 0;
        bool counts = false;
        for (auto* seat : both)
          while (seat->take(thing, counts)) {
            taken[static_cast<std::size_t>(thing)].fetch_add(1, std::memory_order_relaxed);
            if (counts != (thing % 3 != 0))
              wrong = true;
            if (counts)
              seat->ended();
            if (++count == 500 && who == 3) {
              both[0]->leave();
              both[1]->leave();
              return;
            }
            // Behind its first one things wait until they are taken away from it.
            while (who == 1 && !moved.load())
              std::this_thread::yield();
          }
        const std::uint32_t before = bells[who].load();
        if (done.load())
          return;
        if (!both[0]->prepare_sleep())
          continue;
        if (!both[1]->prepare_sleep()) {
          both[0]->awake();
          continue;
        }
        on.cores[who].idle(true);
        bells[who].wait(before);
        on.cores[who].idle(false);
        both[0]->awake();
        both[1]->awake();
      }
    });
  const auto ring = [&](std::size_t i) noexcept {
    bells[i].fetch_add(1);
    bells[i].notify_one();
  };
  int back = 0;
  const auto drop = [&](int) noexcept { ++back; };
  const auto look = [&] {
    const bool one = on.dealer.look(ring, drop);
    const bool other = on.other.look(ring, drop);
    moved = on.dealer.moved() + on.other.moved() != 0;
    return one || other;
  };
  for (int i = 0; i < things; ++i) {
    auto& port = i % 2 == 0 ? on.dealer : on.other;
    while (port.deal(i, i % 3 != 0, ring) != dealt::given) {
      look();
      std::this_thread::yield();
    }
    if (i % 64 == 0)
      look();
  }
  while (look())
    std::this_thread::yield();
  done = true;
  for (std::size_t i = 0; i < cores; ++i)
    ring(i);
  for (auto& one : threads)
    one.join();
  CHECK_EQ(back, 0);
  CHECK(!wrong);
  CHECK(moved);
  CHECK(std::ranges::all_of(taken, [](const auto& times) { return times.load() == 1; }));
  CHECK_EQ(on.dealer.held(), 0U);
  CHECK_EQ(on.other.held(), 0U);
}
