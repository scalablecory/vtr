#include <vtr/bench/bench.hpp>
#include <vtr/signal_envelope/envelope.hpp>
BENCHMARK("signal-envelope: power sample", n) {
  auto c = vtr::signal_envelope::smoothing::prepare(48000, .02);
  vtr::signal_envelope::power_state state{};
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = vtr::signal_envelope::evaluate(*c, state, static_cast<double>(i % 31) / 32);
    state = *r;
    vtr::bench::do_not_optimize(state);
  }
}
VTR_BENCH_MAIN
