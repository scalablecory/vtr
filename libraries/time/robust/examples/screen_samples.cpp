// Standalone example: screening a stream of offset measurements (ns) the way a time
// source monitor does. A rolling median and MAD flag the outliers (Hampel test), exact
// moments summarize the accepted samples, and a CUSUM on the standardized values finds
// the small step the source takes halfway through.
#include <cstdint>
#include <cstdio>
#include <vector>

#include <vtr/robust/change.hpp>
#include <vtr/robust/moments.hpp>
#include <vtr/robust/rolling.hpp>

using namespace vtr::robust;

namespace {
// A deterministic, roughly uniform +-8 ns jitter.
std::int64_t jitter(std::uint64_t i) {
  std::uint64_t z = (i + 1) * 0x9e3779b97f4a7c15ull;
  z = (z ^ (z >> 31)) * 0xbf58476d1ce4e5b9ull;
  return static_cast<std::int64_t>((z >> 40) % 17) - 8;
}
} // namespace

int main() {
  std::vector<std::int64_t> ring(31), sorted(31);
  std::vector<std::uint64_t> scratch(31);
  rolling_window w(ring, sorted, scratch);
  const hampel h; // 4.4478 MAD: 3 sigma for normal data
  exact_moments accepted;
  cusum detector(0.5, 8.0); // in standard deviations
  int outliers = 0;
  std::uint64_t step_at = 0;
  for (std::uint64_t i = 0; i < 2000; ++i) {
    std::int64_t x = 100 + jitter(i);
    if (i >= 1000)
      x += 6; // the source steps by 6 ns (1.2 sd: invisible sample by sample)
    if (i % 97 == 50)
      x += 5000; // a glitch
    // The window sees every raw sample (a glitch cannot move a median); only accepted
    // samples reach the statistics.
    const bool outlier = w.full() && h.outlier(w, x);
    w.push(x);
    if (outlier) {
      ++outliers;
      continue;
    }
    accepted.add(x);
    // Standardize against the first 500 accepted samples' statistics.
    if (i == 500)
      std::printf("first 500: mean %.3f ns, sd %.3f ns\n", accepted.mean().to_double(),
                  vtr::fmath::sqrt(accepted.variance().to_double()));
    if (i > 500) {
      const auto a = detector.add((static_cast<double>(x) - 100.0) / 4.9, i);
      if (a.direction != 0 && step_at == 0) {
        step_at = a.onset;
        std::printf("CUSUM: shift of %+.1f sd beginning near sample %llu\n", a.shift,
                    static_cast<unsigned long long>(a.onset));
      }
    }
  }
  std::printf("%d outliers refused; %llu accepted, mean %.3f ns\n", outliers,
              static_cast<unsigned long long>(accepted.count()), accepted.mean().to_double());
  // All 21 glitches refused (and little else); the step found within a few samples of 1000.
  return outliers >= 21 && outliers <= 30 && step_at >= 990 && step_at <= 1010 ? 0 : 1;
}
