// Things dealt out to several cores (vtr/net/detail/dealing.hpp) in every schedule of the dealing
// thread and two cores with one preemption, or two where a case says so, under sequential
// consistency and under total store order (vtr/testing/model.hpp): each thing is taken once or
// handed back once, by a core that takes part, nobody sleeps while something waits for him, and
// everybody ends. Which core gets a thing, and the numbers: network_dealing_test.cpp.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vtr/net/detail/dealing.hpp>
#include <vtr/testing/model.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace model = vtr::testing::model;
namespace detail = vtr::net::detail;

namespace {

// CMakeLists.txt sets 1 under a sanitizer, which makes each schedule much longer: one thing then,
// and no preemption but where a thread waits.
#ifndef VTR_THINGS
#define VTR_THINGS 2
#endif
constexpr int most_things = VTR_THINGS;
constexpr unsigned most_preemptions = most_things == 1 ? 0 : 2;

// Counts, and wakes who waits for it.
struct counted_bell {
  int rings = 0;
  void ring() {
    model::step();
    model::drain_stores();
    ++rings;
    ++model::memory_changes;
  }
  bool take() {
    model::step();
    return std::exchange(rings, 0) != 0;
  }
};

struct scenario {
  int things = 2;
  std::array<int, 2> leaves_after{99, 99}; // things that the core takes before it leaves
  bool late = false;                       // the second core takes part only once it runs
  bool sleepy = true;                      // the cores say when their loops sleep
  unsigned preemptions = 1;                // two only where that takes no minutes
};

template <class A>
struct state {
  static constexpr std::size_t room = 2;
  std::array<detail::seat<int, room, A>, 2> seats{};
  std::array<detail::dealt_core<int, room, A>, 2> cores{};
  std::array<counted_bell, 2> bells{};
  std::array<int, 2> taken{};
  std::array<int, 2> dropped{};
  std::array<bool, 2> left{};
  bool done = false; // the dealing thread has ended
  bool wrong = false;
};

template <class A>
void deals(state<A>& all, const scenario& how) {
  detail::dealer<int, state<A>::room, A> dealer{all.seats, all.cores};
  const auto ring = [&](std::size_t i) noexcept { all.bells[i].ring(); };
  const auto drop = [&](int thing) noexcept { ++all.dropped[static_cast<std::size_t>(thing)]; };
  // Twice, since only the second look moves what the first has seen.
  const auto look = [&] { return dealer.look(ring, drop) && dealer.look(ring, drop); };
  for (int thing = 0; thing < how.things; ++thing) {
    for (;;) {
      const detail::dealt how_it_went = dealer.deal(thing, true, ring);
      if (how_it_went == detail::dealt::given)
        break;
      if (how_it_went == detail::dealt::nobody && !how.late) {
        drop(thing);
        break;
      }
      // After a refusal a caller sleeps for good when a look says that nothing is due.
      if (!look() && how_it_went == detail::dealt::full)
        all.wrong = true;
      model::spin_pause();
    }
  }
  while (look())
    model::spin_pause();
  model::step();
  model::drain_stores();
  all.done = true;
  ++model::memory_changes;
  all.bells[0].ring();
  all.bells[1].ring();
}

template <class A>
void serves(state<A>& all, std::size_t who, const scenario& how) {
  auto& seat = all.seats[who];
  if (how.late && who == 1)
    seat.join();
  const auto is_done = [&] {
    model::step();
    return all.done;
  };
  for (int count = 0;;) {
    if (count == how.leaves_after[who]) {
      seat.leave();
      model::drain_stores();
      return;
    }
    int thing = -1;
    bool counts = false;
    if (seat.take(thing, counts)) {
      if (thing < 0 || thing >= how.things || !counts)
        all.wrong = true;
      else
        ++all.taken[static_cast<std::size_t>(thing)];
      ++count;
      seat.ended();
      continue;
    }
    if (is_done())
      return;
    if (!seat.prepare_sleep())
      continue;
    if (how.sleepy)
      all.cores[who].idle(true);
    while (!all.bells[who].take())
      model::spin_pause();
    if (how.sleepy)
      all.cores[who].idle(false);
    seat.awake();
  }
}

template <class A>
bool holds_under(scenario how) {
  model::scheduler schedules;
  how.things = std::min(how.things, most_things);
  schedules.preemption_bound = std::min(how.preemptions, most_preemptions);
  bool violation = false;
  constexpr std::uint64_t bound = 3'000'000;
  const std::uint64_t runs = schedules.explore(
      [&](model::scheduler& one) {
        auto all = std::make_shared<state<A>>();
        all->seats[0].join();
        if (!how.late)
          all->seats[1].join();
        model::drain_stores();
        one.spawn([all, how] { deals(*all, how); });
        one.spawn([all, how] { serves(*all, 0, how); });
        one.spawn([all, how] { serves(*all, 1, how); });
        return [all, how] {
          if (all->wrong)
            return false;
          for (std::size_t i = 0; i < static_cast<std::size_t>(how.things); ++i)
            if (all->taken[i] + all->dropped[i] != 1)
              return false;
          const bool one_stays =
              how.leaves_after[0] > how.things || how.leaves_after[1] > how.things;
          return !one_stays || all->dropped == std::array<int, 2>{};
        };
      },
      bound, &violation);
  CHECK(runs < bound); // all of them
  return !violation;
}
bool holds(const scenario& how) {
  const bool consistent = holds_under<model::atomics>(how);
  const bool store_order = holds_under<model::tso_atomics>(how);
  CHECK(consistent);
  CHECK(store_order);
  return consistent && store_order;
}

} // namespace

TEST_CASE("dealing model: one thing is taken once") {
  CHECK(holds({.things = 1, .sleepy = false}));
  CHECK(holds({.things = 1}));
}
TEST_CASE("dealing model: one thing is not lost between two that leave") {
  CHECK(holds({.things = 1, .leaves_after = {0, 0}, .preemptions = 2}));
}
TEST_CASE("dealing model: each thing is taken once, whoever sleeps") {
  CHECK(holds_under<model::atomics>({}));
}
TEST_CASE("dealing model: each thing is taken once, whoever sleeps and however late a store is") {
  CHECK(holds_under<model::tso_atomics>({}));
}
TEST_CASE("dealing model: cores that never say that they sleep get everything too") {
  CHECK(holds({.sleepy = false}));
}
TEST_CASE("dealing model: what waits at a core that leaves goes to the other") {
  CHECK(holds({.leaves_after = {0, 99}}));
}
TEST_CASE("dealing model: a core that leaves after its first one loses nothing") {
  CHECK(holds({.leaves_after = {99, 1}}));
}
TEST_CASE("dealing model: when both have left, what remains is handed back") {
  CHECK(holds({.leaves_after = {0, 1}}));
}
TEST_CASE("dealing model: a core that comes late takes part") {
  CHECK(holds({.things = 1, .late = true}));
}
