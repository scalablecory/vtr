// The sleep of exec::program (program.hpp) under the model of vtr/testing/model.hpp: two
// threads and the loop in every schedule with up to four preemptions.
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vtr/exec/program.hpp>
#include <vtr/testing/model.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace model = vtr::testing::model;

// CMakeLists.txt sets 2 where a sanitizer makes each schedule twenty times as long.
#ifndef VTR_PREEMPTIONS
#define VTR_PREEMPTIONS 4
#endif

namespace {

// A binary semaphore of the model, whose count may never be two.
bool given_twice = false;
struct model_signal {
  explicit model_signal(int first) : count(first) {}
  int count;
  void release() {
    const model::around a;
    model::drain_stores();
    given_twice |= ++count > 1;
    ++model::memory_changes;
  }
  bool try_take() {
    const model::around a;
    if (count == 0)
      return false;
    --count;
    return true;
  }
  void acquire() {
    while (!try_take())
      model::spin_pause();
  }
};
struct consistent {
  using flag = model::atomic<bool>;
  using signal = model_signal;
};
struct store_order {
  using flag = model::tso_atomic<bool>;
  using signal = model_signal;
};

// Two threads leave work and wake the loop; true when it finds both, however they fall.
template <class A>
bool finds_both() {
  struct state {
    std::array<typename A::flag, 2> left{false, false};
    exec::detail::light_sleep<A> sleep;
  };
  model::scheduler schedules;
  schedules.preemption_bound = VTR_PREEMPTIONS;
  bool violation = false;
  const std::uint64_t runs = schedules.explore(
      [](model::scheduler& one) {
        auto all = std::make_shared<state>();
        for (const std::size_t who : {0U, 1U})
          one.spawn([all, who] {
            all->left[who].store(true, std::memory_order_release);
            all->sleep.wake();
          });
        one.spawn([all] {
          for (int found = 0; found < 2;) {
            const int before = found;
            for (auto& flag : all->left)
              if (flag.load(std::memory_order_relaxed) &&
                  flag.exchange(false, std::memory_order_acquire))
                ++found;
            if (found == before)
              all->sleep.sleep();
          }
        });
        // A loop that sleeps for good is a violation by itself.
        return [] { return !given_twice; };
      },
      5'000'000, &violation);
  CHECK(runs < 5'000'000); // all of them
  return !violation;
}

} // namespace

TEST_CASE("executor program: no wake is lost, in any order of two threads and the loop") {
  CHECK(finds_both<consistent>());
  CHECK(finds_both<store_order>());
}
