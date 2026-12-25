#include <array>
#include <vtr/audio_meter/loudness.hpp>
#include <vtr/audio_meter/meter.hpp>
#include <vtr/audio_meter/true_peak.hpp>
#include <vtr/bench/bench.hpp>

namespace {
// A hundredth of a second in stereo, at up to 96 kHz: a saw that never repeats a sample.
std::array<float, std::size_t{2} * 960> sound() {
  std::array<float, std::size_t{2} * 960> made;
  for (std::size_t i = 0; i < made.size(); ++i)
    made[i] = static_cast<float>(i * 37 % 1920) / 1920 - 0.5f;
  return made;
}
template <class Meter>
void run(Meter heard, std::uint64_t n, std::size_t frames) {
  const auto block = sound();
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto replaced = heard.process(std::span(block).first(2 * frames));
    vtr::bench::do_not_optimize(replaced);
  }
  vtr::bench::do_not_optimize(heard);
}
} // namespace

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
BENCHMARK("audio-meter: meter, 10 ms of stereo at 48 kHz", n) {
  run(vtr::audio_meter::meter(vtr::audio_meter::stereo(48000)), n, 480);
}
BENCHMARK("audio-meter: loudness, 10 ms of stereo at 48 kHz", n) {
  run(vtr::audio_meter::loudness(vtr::audio_meter::stereo(48000)), n, 480);
}
BENCHMARK("audio-meter: loudness, 10 ms of stereo at 96 kHz", n) {
  run(vtr::audio_meter::loudness(vtr::audio_meter::stereo(96000)), n, 960);
}
BENCHMARK("audio-meter: true peak, 10 ms of stereo at 48 kHz", n) {
  run(vtr::audio_meter::true_peak(vtr::audio_meter::stereo(48000)), n, 480);
}
VTR_BENCH_MAIN
