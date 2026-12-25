#include <array>
#include <vtr/bench/bench.hpp>
#include <vtr/signal_resample/resampler.hpp>

namespace {
// Blocks of 10 ms at the new rate, as a sound card asks for them.
template <unsigned Channels>
void run(double from, double to, std::uint64_t n) {
  vtr::signal_resample::resampler<Channels> made(from, to);
  std::array<float, std::size_t{Channels} * 2400> in; // the first block needs the window too
  for (std::size_t i = 0; i < in.size(); ++i)
    in[i] = static_cast<float>(i * 37 % 1920) / 1920 - 0.5f;
  std::array<float, std::size_t{Channels} * 480> out;
  const auto block = std::span(out).first(static_cast<std::size_t>(to / 100) * Channels);
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto need = static_cast<std::size_t>(made.needed(block.size() / Channels));
    const auto done = made.process(std::span(in).first(need * Channels), block);
    vtr::bench::do_not_optimize(done);
    vtr::bench::do_not_optimize(out);
  }
}
} // namespace

BENCHMARK("signal-resample: 44100 to 48000, 10 ms of stereo", n) { run<2>(44100, 48000, n); }
BENCHMARK("signal-resample: 48000 to 44100, 10 ms of stereo", n) { run<2>(48000, 44100, n); }
BENCHMARK("signal-resample: 192000 to 48000, 10 ms of stereo", n) { run<2>(192000, 48000, n); }
BENCHMARK("signal-resample: 48000 to 16000, 10 ms of one channel", n) { run<1>(48000, 16000, n); }
VTR_BENCH_MAIN
