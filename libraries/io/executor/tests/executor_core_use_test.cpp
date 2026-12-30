// core_use.hpp: what a core is busy with is counted up to the moment that is asked for.
#include <atomic>
#include <cstdint>
#include <thread>
#include <vtr/exec/core_use.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

time::instant at(time::duration since) { return time::instant{} + since; }

// A clock that goes on when the test says so.
struct made_up_loop {
  time::instant is{};
  [[nodiscard]] time::instant now() const noexcept { return is; }
};

template <class Watch>
void counts_up_to_the_moment() {
  Watch core;
  CHECK(core.at(at(3_s)) == (exec::core_use{0_s, 3_s})); // it has not begun
  core.wakes(at(3_s));
  CHECK(core.at(at(3_s)) == (exec::core_use{0_s, 3_s}));
  // Busy without a pause: nothing changes for an hour, and the count goes on.
  CHECK(core.at(at(3603_s)) == (exec::core_use{3600_s, 3603_s}));
  core.wakes(at(3604_s)); // it was awake
  CHECK(core.at(at(3605_s)) == (exec::core_use{3602_s, 3605_s}));
  // Asleep for another hour, and still.
  core.sleeps(at(3605_s));
  CHECK(core.at(at(7205_s)) == (exec::core_use{3602_s, 7205_s}));
  core.sleeps(at(7206_s)); // it was asleep
  CHECK(core.at(at(7207_s)) == (exec::core_use{3602_s, 7207_s}));
  core.wakes(at(7207_s));
  CHECK(core.at(at(7208_s)) == (exec::core_use{3603_s, 7208_s}));
}

template <class Watch>
void leaves_out_the_waits() {
  Watch core;
  made_up_loop loop;
  core.wakes(loop.now());
  loop.is = at(2_ms);                                           // computes for 2 ms,
  core.around(loop, [&] { loop.is = at(8_ms); });               // sleeps for 6,
  loop.is = at(10_ms);                                          // computes for 2 more,
  core.around(loop, [&] {                                       // and sleeps for 10
    CHECK(core.at(at(15_ms)) == (exec::core_use{4_ms, 15_ms})); // asked by another core meanwhile
    loop.is = at(20_ms);
  });
  CHECK(core.at(loop.now()) == (exec::core_use{4_ms, 20_ms}));
}

} // namespace

TEST_CASE("core use: a core that sleeps or computes for long is counted up to now") {
  counts_up_to_the_moment<exec::core_watch>();
  counts_up_to_the_moment<exec::shared_core_watch>();
}
TEST_CASE("core use: what a core does around its waits is busy, and the waits are not") {
  leaves_out_the_waits<exec::core_watch>();
  leaves_out_the_waits<exec::shared_core_watch>();
}
TEST_CASE("core use: a core that changes after the clock was read is never busier than time went") {
  exec::shared_core_watch core;
  core.wakes(at(0_s));
  core.sleeps(at(5_s)); // the one who asks read its clock at 4 s
  CHECK(core.at(at(4_s)) == (exec::core_use{4_s, 4_s}));
  exec::shared_core_watch other;
  other.wakes(at(5_s));
  CHECK(other.at(at(4_s)) == (exec::core_use{0_s, 4_s}));
}
TEST_CASE("core use: another thread reads whole numbers while the core goes on") {
  // At each step the core has been busy for half of the time, or is half a step off.
  constexpr std::int64_t step = std::int64_t{1} << 31; // so both halves of the word change
  constexpr int steps = 20'000;
  exec::shared_core_watch core;
  std::atomic<std::int64_t> clock{0};
  std::atomic<bool> over{false};
  int wrong = 0;
  int looks = 0;
  std::thread reader([&] {
    do {
      const std::int64_t before = clock.load();
      const exec::core_use seen = core.at(time::instant{before});
      const std::int64_t after = clock.load();
      const std::int64_t most = after / 2 + 2 * step;
      wrong += seen.busy > seen.elapsed ||
                       seen.busy.ns < before / 2 - (after - before) - 2 * step ||
                       seen.busy.ns > most
                   ? 1
                   : 0;
      ++looks;
    } while (!over.load());
  });
  for (int i = 0; i < steps; ++i) {
    clock.store(clock.load() + step);
    if (i % 2 == 0)
      core.wakes(time::instant{clock.load()});
    else
      core.sleeps(time::instant{clock.load()});
  }
  over.store(true);
  reader.join();
  CHECK_EQ(wrong, 0);
  CHECK(looks > 0);
  CHECK_EQ(core.at(time::instant{clock.load()}).busy.ns, step * steps / 2);
}
