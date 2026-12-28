// What a login costs a program on one core, and what its other tasks see meanwhile. "In one go" is
// the same check by crypto::check_password, so the difference is what the slices cost.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <print>
#include <string>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/passwords/keeper.hpp>
#include <vtr/random/system.hpp>
#include <vtr/time/system_clock.hpp>

using namespace vtr;

namespace {

crypto::weak_cost cost() {
  return {bench::size(crypto::argon2_cost{.memory_kib = 1024, .passes = 1},
                      crypto::argon2_cost::small_machine())};
}

struct place {
  time::system_clock clock;
  exec::executor ex{clock};
  random::system_source chance;
  passwords::keeper passwords{ex, cost(), chance};
  std::string line{crypto::keep_password("correct horse", cost(), chance).view()};
};

task<void> logins(place& at, std::uint64_t times) {
  for (std::uint64_t i = 0; i < times; ++i) {
    const auto answer = co_await at.passwords.check({.typed = "correct horse", .kept = at.line});
    VTR_ASSERT(bool(answer));
  }
}

// A task that is always ready, as one whose data has come: each turn waits for a slice.
task<void> turns(place& at, std::uint64_t times, io::cancel_source& over) {
  std::vector<std::int64_t> waited;
  waited.reserve(times);
  for (std::uint64_t i = 0; i < times; ++i) {
    const auto before = at.ex.now();
    co_await at.ex.yield();
    waited.push_back((at.ex.now() - before).ns);
  }
  over.request_cancel();
  std::ranges::sort(waited);
  if (times >= 1000 && std::getenv("PASSWORDS_BENCH_WAITS") != nullptr)
    std::println("  of {} turns: half within {} us, 99 of 100 within {} us, the worst {} us", times,
                 waited[times / 2] / 1000, waited[times * 99 / 100] / 1000, waited.back() / 1000);
}
task<void> one_of_ten(place& at, io::cancel_token over) {
  while (!over.requested())
    (void)bool(co_await at.passwords.check({.typed = "correct horse", .kept = at.line}, over));
}
task<void> beside_ten(place& at, std::uint64_t times) {
  io::cancel_source over;
  exec::task_scope all(at.ex);
  for (int i = 0; i < 10; ++i)
    all.spawn(one_of_ten(at, over.token()));
  all.spawn(turns(at, times, over));
  co_await all.join();
}

} // namespace

BENCHMARK("passwords: a login in slices, on a loop with nothing else to do", n) {
  static place at;
  exec::run(at.ex, logins(at, n));
}

BENCHMARK("passwords: the same check in one go", n) {
  static place at;
  static std::vector<crypto::argon2_block> memory(cost().cost.blocks());
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(
        bool(crypto::check_password({.typed = "correct horse", .kept = at.line}, cost(), memory)));
}

BENCHMARK("passwords: a turn of another task, while ten logins wait", n) {
  static place at;
  exec::run(at.ex, beside_ten(at, n));
}

VTR_BENCH_MAIN
