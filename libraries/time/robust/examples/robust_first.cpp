// Throws out the readings of a thermometer that cannot be, a reading each minute, in
// hundredths of a degree.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/robust/rolling.hpp>

namespace robust = vtr::robust;

int main() {
  std::array<std::int64_t, 31> by_time, by_size;
  std::array<std::uint64_t, 31> scratch;
  robust::rolling_window last(by_time, by_size, scratch); // the last 31 readings
  const robust::hampel odd(15, 1); // odd: 15 times as far from the middle as readings usually are

  double all = 0, good = 0;
  int minutes = 0, thrown_out = 0;
  for (long long reading; std::scanf("%lld", &reading) == 1; ++minutes) {
    all += double(reading);
    if (odd.outlier(last, reading)) {
      ++thrown_out;
      std::printf("minute %4d: %.2f C thrown out\n", minutes, double(reading) / 100);
    } else {
      good += double(reading);
    }
    last.push(reading);
  }
  std::printf("average: %.2f C, with all of them %.2f C\n", good / (minutes - thrown_out) / 100,
              all / minutes / 100);
}
