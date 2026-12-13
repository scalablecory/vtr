#include <array>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/bench/bench.hpp>
BENCHMARK("audio-process: representative operation", n) {
  std::array<vtr::signal_filter::section_coefficients, 1> co{};
  std::array<vtr::signal_filter::section_state, 2> s{};
  std::array<double, 2> w{};
  std::array<float, 2> x{.1f, .2f}, y{};
  vtr::audio_process::cascade c;
  auto bound = c.bind(co, 2, {s, w});
  vtr::bench::do_not_optimize(bound);
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = c.process(x, y);
    vtr::bench::do_not_optimize(r);
    vtr::bench::do_not_optimize(y);
  }
}
VTR_BENCH_MAIN
