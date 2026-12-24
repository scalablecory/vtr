// 52 of 100 people prefer tea. What does that say about everybody? And 520 of 1000?
#include <cstdio>
#include <vtr/fmath/fmath.hpp>

// guide: poll
struct range {
  double from, to;
};

// Where the share among everybody lies, in 95 of 100 such polls (Wilson's interval).
range share(double yes, double asked) {
  const double z = vtr::fmath::normal_quantile(0.975); // 2.5 of 100 on each side
  const double seen = yes / asked, more = z * z / asked;
  const double middle = seen + more / 2;
  const double half = z * vtr::fmath::sqrt((seen * (1 - seen) + more / 4) / asked);
  const double from = (middle - half) / (1 + more), to = (middle + half) / (1 + more);
  return {from < 0 ? 0 : from, to > 1 ? 1 : to}; // rounding can put them just outside
}
// guide: end

void show(int yes, int asked) {
  const auto [from, to] = share(yes, asked);
  std::printf("%4d of %4d: between %2.0f%% and %2.0f%%\n", yes, asked, 100 * from, 100 * to);
}

int main() {
  show(52, 100);
  show(520, 1000);
  show(5200, 10000);
  show(3, 3);
}
