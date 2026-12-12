#include <array>
#include <vtr/audio_meter/meter.hpp>
#include <vtr/bench/bench.hpp>
BENCHMARK("audio-meter: stereo float32 frame", n) {
  std::array<vtr::audio_meter::channel_state, 2> state;
  vtr::audio_meter::processor meter;
  if (!meter.bind(2, state))
    return;
  const std::array<float, 2> frame{.25f, -.5f};
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto r = meter.process(frame);
    vtr::bench::do_not_optimize(r);
  }
}
VTR_BENCH_MAIN
