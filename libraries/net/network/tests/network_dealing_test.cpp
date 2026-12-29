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
  std::vector<int> drain(std::size_t i) {
    std::vector<int> all;
    for (int thing = 0; seats[i].take(thing);)
      all.push_back(thing);
    return all;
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
  CHECK(!on.others[0].take(thing));
  CHECK(on.others[1].take(thing));
  CHECK_EQ(on.dealer.held(), 1U); // each port's own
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

TEST_CASE("dealing: a thing does not go round for ever between cores that wake slowly") {
  table<8> on(2);
  CHECK(on.dealer.deal(0, true, no_ring) == dealt::given);
  std::vector<std::size_t> rung;
  const auto ring = [&](std::size_t i) noexcept { rung.push_back(i); };
  // Wakes when the thing has gone on, and sleeps again.
  const auto too_late = [&](std::size_t i) {
    CHECK(on.drain(i).empty());
    on.cores[i].idle(true);
    CHECK(on.seats[i].prepare_sleep());
  };
  too_late(1);
  CHECK(on.dealer.look(ring, no_drop));
  for (int look = 0; look < 6; ++look) {
    CHECK(on.dealer.look(ring, no_drop));
    if (rung.size() == 1 && look < 2)
      too_late(0);
    else if (rung.size() == 2)
      too_late(1);
  }
  CHECK(rung == std::vector<std::size_t>({1, 0}));
  CHECK(on.drain(0) == std::vector<int>({0}));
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

// Beside a model that keeps every thing in a list: who may have it, and how many each has.
TEST_CASE("dealing: a long run gives what a plain model gives") {
  constexpr std::size_t cores = 5;
  constexpr std::size_t room = 4;
  struct plain {
    struct waiting {
      int thing = 0;
      bool withdrawn = false;
      bool old = false;
      int moves = 0;
    };
    std::deque<waiting> cells;
    std::size_t has = 0; // that it took and that have not ended
    bool idle = false;
    bool missed = false; // something was withdrawn since it last looked
  };
  for (unsigned seed = 1; seed <= 20; ++seed) {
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
        if (one.cells.size() == room || (but && (core == *but || one.missed || !one.idle)))
          continue;
        if (!best || std::pair(one.missed, load(core)) < std::pair(all[*best].missed, load(*best)))
          best = core;
      }
      return best;
    };
    int next = 0;
    std::array<int, 4> happened{};
    for (int step = 0; step < 5000; ++step) {
      const std::size_t who = random() % cores;
      const auto what = random() % 10;
      if (what < 5) {
        const auto to = chosen(std::nullopt);
        CHECK(on.dealer.deal(next, true, no_ring) == (to ? dealt::given : dealt::full));
        ++happened[to ? 0 : 1];
        if (to) {
          all[*to].cells.push_back({.thing = next});
          all[*to].idle = false;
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
        all[who].idle = !all[who].idle;
        on.cores[who].idle(all[who].idle);
      } else {
        bool waits = false;
        for (std::size_t from = 0; from < cores; ++from) {
          for (auto& one : all[from].cells) {
            if (one.withdrawn || !one.old || one.moves == 2)
              continue;
            const auto to = chosen(from);
            if (!to)
              break;
            one.withdrawn = true;
            all[from].missed = true;
            all[*to].cells.push_back({.thing = one.thing, .moves = one.moves + 1});
            all[*to].idle = false;
            last = *to;
            waits = true;
            ++happened[2];
          }
          for (auto& one : all[from].cells) {
            one.old = true;
            waits |= !one.withdrawn;
          }
        }
        CHECK_EQ(on.dealer.look(no_ring, no_drop), waits);
        ++happened[3];
      }
      std::size_t held = 0;
      for (std::size_t i = 0; i < cores; ++i)
        held += load(i);
      CHECK_EQ(on.dealer.held(), held);
    }
    CHECK(std::ranges::all_of(happened, [](int times) { return times > 20; }));
  }
}

TEST_CASE("dealing: threads that take, sleep, stand still and leave lose nothing") {
  constexpr std::size_t cores = 4;
  constexpr int things = 20'000;
  table<16> on(cores);
  std::array<std::atomic<std::uint32_t>, cores> bells{};
  std::vector<std::atomic<int>> taken(things);
  std::atomic<bool> done = false;
  std::vector<std::thread> threads;
  for (std::size_t who = 0; who < cores; ++who)
    threads.emplace_back([&, who] {
      auto& seat = on.seats[who];
      for (int count = 0;;) {
        int thing = 0;
        while (seat.take(thing)) {
          taken[static_cast<std::size_t>(thing)].fetch_add(1, std::memory_order_relaxed);
          seat.ended();
          if (++count == 500 && who == 3) {
            seat.leave();
            return;
          }
          if (who == 1 && count % 256 == 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const std::uint32_t before = bells[who].load();
        if (done.load())
          return;
        if (!seat.prepare_sleep())
          continue;
        on.cores[who].idle(true);
        bells[who].wait(before);
        on.cores[who].idle(false);
        seat.awake();
      }
    });
  const auto ring = [&](std::size_t i) noexcept {
    bells[i].fetch_add(1);
    bells[i].notify_one();
  };
  int back = 0;
  const auto drop = [&](int) noexcept { ++back; };
  for (int i = 0; i < things; ++i) {
    while (on.dealer.deal(i, true, ring) != dealt::given) {
      on.dealer.look(ring, drop);
      std::this_thread::yield();
    }
    if (i % 64 == 0)
      on.dealer.look(ring, drop);
  }
  while (on.dealer.look(ring, drop))
    std::this_thread::yield();
  done = true;
  for (std::size_t i = 0; i < cores; ++i)
    ring(i);
  for (auto& one : threads)
    one.join();
  CHECK_EQ(back, 0);
  CHECK(std::ranges::all_of(taken, [](const auto& times) { return times.load() == 1; }));
  CHECK_EQ(on.dealer.held(), 0U);
}
