// How well do 86,400 clocks agree? The average and the spread of what they showed at New
// Year, in nanoseconds since 1970: from exact sums, and from the same formula in double.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vtr/wide/wide.hpp>

using vtr::wide::int128;
using vtr::wide::uint256;

// guide: spread
class spread {
public:
  void add(std::int64_t value) {
    sum_ += value;
    squares_ += square(int128(value));
    ++count_;
  }
  std::int64_t average() const { return (sum_ / count_).low64(); }
  // The standard deviation: sqrt(count * squares - sum * sum) / count.
  double deviation() const {
    const uint256 difference = squares_ * count_ - square(sum_); // exact, and never negative
    return std::sqrt(difference.to_double()) / static_cast<double>(count_);
  }

private:
  int128 sum_;
  uint256 squares_;
  std::uint64_t count_ = 0;
};
// guide: end

int main() {
  spread exact;
  double sum = 0, squares = 0;
  constexpr int clocks = 86400;
  constexpr std::int64_t new_year = 1'767'225'600'000'000'000; // 2026
  for (int i = 0; i < clocks; ++i) { // half of them 2 ns early, half 2 ns late
    const std::int64_t stamp = new_year + (i % 2 == 0 ? 2 : -2);
    exact.add(stamp);
    const auto x = static_cast<double>(stamp);
    sum += x;
    squares += x * x;
  }
  std::printf("exact:  average %lld, spread %.3f ns\n", static_cast<long long>(exact.average()),
              exact.deviation());
  const double average = sum / clocks;
  std::printf("double: average %.0f, spread squared %.0f\n", average,
              squares / clocks - average * average);
}
