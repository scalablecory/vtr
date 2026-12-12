#include <array>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/bench/bench.hpp>
BENCHMARK("audio-sample: representative operation", n) {
  std::array<std::byte, 512> bytes{};
  std::array<float, 256> output{};
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = vtr::audio_sample::decode(vtr::audio_sample::format::pcm_s16, bytes, output);
    vtr::bench::do_not_optimize(r);
    vtr::bench::do_not_optimize(output);
  }
}
VTR_BENCH_MAIN
