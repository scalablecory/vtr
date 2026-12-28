// What the compiler refuses of a search, by VTR_CASE (simulation_refused_N in CMakeLists.txt,
// which names the words that each has to say): code that would never run, or whose answer
// nobody would read. Case 0 is right.
#include <vtr/sim/search.hpp>

using namespace vtr;

namespace {

#if VTR_CASE == 1
task<void> evening(sim::test_bench& bench) {
  bench.must(false, "never");
  co_return;
}
#elif VTR_CASE == 2
bool evening(sim::test_bench& bench) { return bench.seed() < 5; }
#elif VTR_CASE == 3
void evening(sim::test_bench& bench) {
  bench.after(time::seconds(1), "the plug is pulled", []() -> task<void> { co_return; });
}
#elif VTR_CASE == 4
void evening(sim::test_bench& bench) {
  bench.when([] { return true; }, "the plug is pulled", []() -> task<void> { co_return; });
}
#elif VTR_CASE == 5
bool evening(sim::trial& trial) { return trial.seed() < 5; }
#elif VTR_CASE == 6
void evening(sim::test_bench& bench) { bench.any_weather(); }
#else
void evening(sim::test_bench& bench) {
  bench.after(time::seconds(1), "the plug is pulled", [] {});
  bench.when([] { return true; }, "and put back", [] {});
}
#endif

} // namespace

bool found_nothing() { return static_cast<bool>(sim::search(5, evening)); }
