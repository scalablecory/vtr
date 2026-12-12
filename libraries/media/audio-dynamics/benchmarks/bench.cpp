#include <array>
#include <vtr/audio_dynamics/band.hpp>
#include <vtr/bench/bench.hpp>
BENCHMARK("audio-dynamics: linked stereo frame", n) {
  vtr::audio_dynamics::config cfg;
  cfg.amount = 1;
  cfg.curve.threshold_db = -60;
  auto p = vtr::audio_dynamics::prepare(48000, cfg);
  std::array<vtr::signal_filter::section_state, 2> states{};
  std::array<vtr::audio_dynamics::group_state, 1> groups{};
  std::array<vtr::audio_dynamics::group_geometry, 1> links{};
  std::array<double, 2> bands{};
  std::array<double, 1> energy{};
  vtr::audio_dynamics::processor node;
  auto bound = node.bind(*p, {2}, {states, groups, links, bands, energy});
  vtr::bench::do_not_optimize(bound);
  for (std::uint64_t i = 0; i < n; ++i) {
    std::array<double, 2> frame{static_cast<double>(i % 31) / 32, -.2};
    auto r = node.process(frame);
    vtr::bench::do_not_optimize(frame);
    vtr::bench::do_not_optimize(r);
  }
}
VTR_BENCH_MAIN
