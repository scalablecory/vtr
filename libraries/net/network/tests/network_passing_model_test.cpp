// Datagrams passed from two cores to a third (vtr/net/detail/passing.hpp) in every schedule with
// two preemptions, under sequential consistency and under total store order
// (vtr/testing/model.hpp). A writer is stopped between its place in the ring and the end of its
// copy, too, while the other writes and the owner sleeps and wakes. Each datagram is taken once and
// whole, and the owner is awake after the last. Nothing but pass() rings here: an owner that misses
// it sleeps for ever, which the model calls a violation. The rest: network_passing_test.cpp.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <utility>
#include <vtr/net/detail/passing.hpp>
#include <vtr/testing/model.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace model = vtr::testing::model;
using net::detail::passed;

namespace {

// CMakeLists.txt sets 1 under a sanitizer, which makes each schedule much longer.
#ifndef VTR_PREEMPTIONS
#define VTR_PREEMPTIONS 2
#endif
constexpr unsigned most_preemptions = VTR_PREEMPTIONS;

struct counted_bell {
  int rings = 0;
  void ring() noexcept {
    model::step();
    model::drain_stores();
    ++rings;
    ++model::memory_changes;
  }
  bool take() noexcept {
    model::step();
    return std::exchange(rings, 0) != 0;
  }
};

struct scenario {
  std::array<int, 2> sends{1, 1};
  int shuts_after = 99; // datagrams that the owner takes before it leaves
};
constexpr std::size_t most_sent = 3;

template <class A>
struct state {
  net::detail::passing_ring<int, 2, 2, A> ring;
  counted_bell bell;
  // For each writer's each datagram.
  std::array<std::array<int, most_sent>, 2> given{}, taken{};
  int dropped = 0; // for want of room
  bool torn = false;

  bool take_one() {
    return ring.take(
        [&](const int& source, time::instant came, std::span<const std::byte> octets) noexcept {
          const auto which = static_cast<std::size_t>(came.ns);
          if (octets.size() != 2 || octets[0] != static_cast<std::byte>(source) ||
              octets[1] != static_cast<std::byte>(which))
            torn = true;
          else
            ++taken[static_cast<std::size_t>(source)][which];
        });
  }
};

template <class A>
void writes(state<A>& all, std::size_t who, int sends) {
  for (int i = 0; i < sends; ++i) {
    const std::array octets{static_cast<std::byte>(who), static_cast<std::byte>(i)};
    const passed how = all.ring.pass(static_cast<int>(who), time::instant{i}, octets,
                                     [&]() noexcept { all.bell.ring(); });
    if (how == passed::shut)
      return;
    model::step();
    if (how == passed::given) {
      ++all.given[who][static_cast<std::size_t>(i)];
    } else {
      ++all.dropped;
      ++model::memory_changes;
    }
  }
}

template <class A>
void owns(state<A>& all, const scenario& how) {
  int count = 0;
  const auto over = [&] {
    model::step();
    return count + all.dropped == how.sends[0] + how.sends[1];
  };
  while (!over()) {
    if (count == how.shuts_after) {
      all.ring.shut();
      model::drain_stores();
      while (all.take_one()) {
      }
      return;
    }
    if (all.take_one()) {
      ++count;
      continue;
    }
    if (!all.ring.prepare_sleep())
      continue;
    while (!all.bell.take() && !over())
      model::spin_pause();
    all.ring.awake();
  }
}

template <class A>
bool holds_under(const scenario& how) {
  model::scheduler schedules;
  schedules.preemption_bound = most_preemptions;
  bool violation = false;
  constexpr std::uint64_t bound = 3'000'000;
  const std::uint64_t runs = schedules.explore(
      [&](model::scheduler& one) {
        auto all = std::make_shared<state<A>>();
        all->ring.open();
        model::drain_stores();
        one.spawn([all, how] { writes(*all, 0, how.sends[0]); });
        one.spawn([all, how] { writes(*all, 1, how.sends[1]); });
        one.spawn([all, how] { owns(*all, how); });
        return [all] {
          while (all->take_one()) {
          }
          model::drain_stores(); // which would else go to the ring when it is gone
          return !all->torn && all->given == all->taken &&
                 all->ring.refused() == static_cast<std::uint64_t>(all->dropped);
        };
      },
      bound, &violation);
  std::printf("passing: %llu schedules\n", static_cast<unsigned long long>(runs));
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

TEST_CASE("passing model: one from each of two cores arrives, and the owner is awake") {
  CHECK(holds({}));
}
TEST_CASE("passing model: three for a ring of two arrive once, or are dropped and counted") {
  CHECK(holds({.sends = {2, 1}}));
}
TEST_CASE("passing model: an owner that leaves at once, or after one, loses count of none") {
  CHECK(holds({.shuts_after = 0}));
  CHECK(holds({.sends = {2, 1}, .shuts_after = 1}));
}
