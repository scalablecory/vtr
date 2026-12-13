#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/signal_filter/section.hpp>

using namespace vtr::signal_filter;
BENCHMARK("signal-filter: prepared section arithmetic", n) {
  const section_coefficients c{.125, .0625, .03125, -1.5, .5625};
  section_state state{};
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(state);
    const auto result = evaluate(c, state, i % 2 ? .25 : -.25);
    state = result.next;
    vtr::bench::do_not_optimize(result.output);
  }
}
BENCHMARK("signal-filter: checked section advance", n) {
  const section_coefficients c{.125, .0625, .03125, -1.5, .5625};
  section_state state{};
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(state);
    const auto result = advance(c, state, i % 2 ? .25 : -.25);
    vtr::bench::do_not_optimize(result);
  }
}
VTR_BENCH_MAIN
