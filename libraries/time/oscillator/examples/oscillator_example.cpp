// Standalone example: two oscillators measured against one PPS. Their windowed Allan
// deviations at 1 s and 64 s, and the one the selector picks for each averaging time: a
// clock with little short-term noise that wanders, and a steadier but noisier one.
#include <array>
#include <cstdint>
#include <cstdio>

#include <vtr/oscillator/statistics.hpp>

using namespace vtr;

namespace {
// A deterministic phase record (ps): white FM from a linear congruential generator, plus
// a slow random walk of frequency for the first oscillator.
struct source {
  std::uint64_t s;
  double white, walk, y = 0, x = 0;
  double uniform() {
    s = s * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<double>(s >> 11) * 0x1p-53 - 0.5;
  }
  std::int64_t next() {
    y += walk * uniform();
    x += y + white * uniform();
    return static_cast<std::int64_t>(x);
  }
};
} // namespace

int main() {
  static oscillator::pps_statistics<7, 1024> a, b;
  source sa{1, 2.0, 5.0}, sb{2, 50.0, 0.0};
  for (int k = 0; k < 3000; ++k) {
    a.push(sa.next());
    b.push(sb.next());
  }
  const std::array<const oscillator::pps_statistics<7, 1024>*, 2> both{&a, &b};
  oscillator::selector at1, at64;
  const int best1 = at1.choose(both, 0), best64 = at64.choose(both, 6);
  std::printf("ADEV(1 s): a %.2e b %.2e -> %c\n", *a.adev(0), *b.adev(0), best1 == 0 ? 'a' : 'b');
  std::printf("ADEV(64 s): a %.2e b %.2e -> %c\n", *a.adev(6), *b.adev(6), best64 == 0 ? 'a' : 'b');
  return best1 == 0 && best64 == 1 ? 0 : 1;
}
