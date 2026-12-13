#include <array>
#include <vtr/audio_transition/processor.hpp>
#include <vtr/bench/bench.hpp>
BENCHMARK("audio-transition: idle frame", n) {
  vtr::audio_process::basic_cascade<vtr::audio_process::no_stage, double> bank;
  std::array<double, 1> scratch{}, source{}, target{};
  if (!bank.bind({}, 1, {{}, scratch}))
    return;
  vtr::audio_transition::processor<decltype(bank)> stream;
  if (!stream.bind(bank, 1, {source, target}))
    return;
  const std::array<float, 1> input{.25f};
  std::array<float, 1> output{};
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto r = stream.process(input, output);
    vtr::bench::do_not_optimize(r);
  }
}
VTR_BENCH_MAIN
