// The model checker (vtr/testing/model.hpp) finds what it is there to find: a lost update,
// threads that wait on each other, a store that TSO delays; and its searches end when a thread
// waits in a loop.
#include <cstdint>
#include <memory>
#include <vtr/testing/model.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::testing::model;

namespace {

template <class Atomics>
struct spin {
  typename Atomics::template atomic<bool> held{false};
  void lock() {
    while (held.exchange(true, std::memory_order_acquire))
      while (held.load(std::memory_order_relaxed))
        spin_pause();
  }
  void unlock() { held.store(false, std::memory_order_release); }
};

// Schedules explored of `threads` that each add one to a plain counter, twice, `locked` or not;
// `violation` when a schedule lost one.
template <class Atomics>
std::uint64_t count_under_lock(int threads, bool locked, bool& out_violation) {
  scheduler search;
  return search.explore(
      [=](scheduler& all) {
        struct state {
          spin<Atomics> lock;
          int count = 0;
        };
        auto shared = std::make_shared<state>();
        for (int i = 0; i < threads; ++i)
          all.spawn([=] {
            for (int turn = 0; turn < 2; ++turn) {
              if (locked)
                shared->lock.lock();
              const int seen = shared->count;
              step(); // another thread may run here
              shared->count = seen + 1;
              if (locked)
                shared->lock.unlock();
            }
          });
        return [=] { return shared->count == 2 * threads; };
      },
      1'000'000, &out_violation);
}

} // namespace

TEST_CASE("sync model: an update two threads race for is found lost, and not under a lock") {
  bool violation = false;
  count_under_lock<atomics>(2, false, violation);
  CHECK(violation);
#if defined(VTR_MODEL_ASAN) || defined(VTR_MODEL_TSAN)
  constexpr int most_threads = 2; // a fiber switch costs many times more there
#else
  constexpr int most_threads = 3;
#endif
  for (int threads = 2; threads <= most_threads; ++threads) {
    const std::uint64_t runs = count_under_lock<atomics>(threads, true, violation);
    CHECK(!violation);
    CHECK(runs > 100);
    CHECK(runs < 1'000'000); // every schedule, although the threads spin
  }
}

TEST_CASE("sync model: a lock whose release waits in the store buffer is still released") {
  bool violation = false;
  const std::uint64_t runs = count_under_lock<tso_atomics>(2, true, violation);
  CHECK(!violation);
  CHECK(runs < 1'000'000);
}

TEST_CASE("sync model: a store waits in its buffer no longer than its thread's next pause") {
  scheduler search;
  bool violation = false;
  search.explore(
      [](scheduler& all) {
        struct state {
          tso_atomic<bool> here[2];
        };
        auto shared = std::make_shared<state>();
        for (int i = 0; i < 2; ++i)
          all.spawn([=] { // each says it is here and waits for the other
            shared->here[i].store(true, std::memory_order_release);
            while (!shared->here[1 - i].load(std::memory_order_acquire))
              spin_pause();
          });
        return [] { return true; };
      },
      1'000'000, &violation);
  CHECK(!violation);
}

TEST_CASE("sync model: threads that wait on each other for ever are a violation") {
  scheduler search;
  bool violation = false;
  search.explore(
      [](scheduler& all) {
        auto locks = std::make_shared<std::pair<spin<atomics>, spin<atomics>>>();
        all.spawn([=] {
          locks->first.lock();
          locks->second.lock();
          locks->second.unlock();
          locks->first.unlock();
        });
        all.spawn([=] {
          locks->second.lock();
          locks->first.lock();
          locks->first.unlock();
          locks->second.unlock();
        });
        return [] { return true; };
      },
      1'000'000, &violation);
  CHECK(violation);
}

TEST_CASE("sync model: a scenario that takes other steps when run again panics") {
  CHECK(vtr::testing::panics([] {
    scheduler search;
    bool violation = false;
    int run = 0;
    search.explore(
        [&run](scheduler& all) {
          ++run;
          for (int i = 0; i < (run == 1 ? 2 : 3); ++i)
            all.spawn([] { step(); });
          return [] { return true; };
        },
        10, &violation);
  }));
}

TEST_CASE("sync model: additions and both forms of compare-exchange are atomic steps") {
  scheduler search;
  bool violation = false;
  search.explore(
      [](scheduler& all) {
        struct state {
          atomic<unsigned> sum{10}, swapped{0};
        };
        auto shared = std::make_shared<state>();
        for (unsigned i = 0; i < 2; ++i)
          all.spawn([=] {
            shared->sum.fetch_add(3);
            shared->sum.fetch_sub(1);
            unsigned seen = shared->swapped.load();
            while (!shared->swapped.compare_exchange_weak(seen, seen + 1, std::memory_order_release,
                                                          std::memory_order_relaxed)) {
            }
          });
        return [=] { return shared->sum.load() == 14 && shared->swapped.load() == 2; };
      },
      1'000'000, &violation);
  CHECK(!violation);
}

TEST_CASE("sync model: under total store order an addition is one step, after earlier stores") {
  scheduler search;
  bool violation = false;
  search.explore(
      [](scheduler& all) {
        struct state {
          tso_atomic<bool> here[2];
          tso_atomic<unsigned> sum{0};
          bool saw_other[2]{};
        };
        auto shared = std::make_shared<state>();
        for (int i = 0; i < 2; ++i)
          all.spawn([=] {
            shared->here[i].store(true, std::memory_order_relaxed);
            shared->sum.fetch_add(1, std::memory_order_relaxed);
            shared->saw_other[i] = shared->here[1 - i].load(std::memory_order_relaxed);
          });
        return [=] {
          return shared->sum.load() == 2 && (shared->saw_other[0] || shared->saw_other[1]);
        };
      },
      1'000'000, &violation);
  CHECK(!violation);
}
