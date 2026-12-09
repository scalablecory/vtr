// Standalone example: a streaming stability report. Phase samples (ps, one per second)
// of a clock with white phase noise are pushed into a history; the overlapping Allan
// deviation is kept at eight octave-spaced averaging times, exactly, as the samples
// arrive. At the end each point gets its noise type (lag-1 autocorrelation), its
// equivalent degrees of freedom and a 68% confidence interval.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <vtr/stability/confidence.hpp>
#include <vtr/stability/streaming.hpp>

using namespace vtr::stability;

namespace {
// Deterministic white phase noise: the sum of four uniform draws, about +-1 ns.
std::int64_t white_ps(std::uint64_t i) {
  std::int64_t s = 0;
  for (std::uint64_t j = 0; j < 4; ++j) {
    std::uint64_t z = (4 * i + j + 1) * 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 31)) * 0xbf58476d1ce4e5b9ull;
    z ^= z >> 29;
    s += static_cast<std::int64_t>(z >> 54) - 512; // [-512, 512) ps
  }
  return s;
}
} // namespace

int main() {
  constexpr std::size_t n = 8192;
  std::vector<history<>::entry> storage(n);
  history<> h(storage);
  adev<8> a(octaves<8>(), 1'000'000'000'000); // tau0 = 1 s in ps
  std::vector<std::int64_t> record(n);
  for (std::size_t i = 0; i < n; ++i) {
    record[i] = white_ps(i);
    h.push(record[i]);
    a.update(h); // per sample: what a live loop does
  }
  std::vector<double> scratch(n);
  int bad = 0;
  double previous = 0;
  std::printf("   tau   ADEV        68%% interval            noise  edf\n");
  for (std::size_t i = 0; i < 8; ++i) {
    const auto dev = a.deviation(i);
    const auto var = a.variance(i);
    if (!dev || !var)
      return 1;
    const auto id = identify_noise(record, a.m(i), scratch);
    const int alpha = id.ok ? id.alpha : 2;
    const double edf = edf_avar(n, a.m(i), alpha);
    const auto ci = chi2_interval(var->to_double(), edf);
    std::printf("%6llu  %.3e  [%.3e, %.3e]  %+d    %.0f\n", static_cast<unsigned long long>(a.m(i)),
                *dev, vtr::fmath::sqrt(ci.low), vtr::fmath::sqrt(ci.high), alpha, edf);
    // White PM: ADEV falls as 1/tau, by about half per octave.
    if (i > 0 && !(*dev < 0.6 * previous && *dev > 0.4 * previous))
      ++bad;
    previous = *dev;
  }
  return bad;
}
