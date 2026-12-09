// Standalone example: why the stability estimators sum in 256 bits. A day of 1 Hz phase
// differences in units of 2^-64 s (the timebase's resolution) squares into 128-bit terms,
// and their sum overflows 128 bits; Int<128> differences squared into a UInt<256> sum
// stay exact, and the mean square is recovered by an exact division.
#include <cstdio>
#include <vtr/wide/wide.hpp>

using namespace vtr::wide;

namespace {
void print(const char* label, const UInt<256>& v) {
  char buf[96];
  char* end = to_chars(buf, buf + sizeof buf, v);
  std::printf("%s %.*s (%zu bits)\n", label, static_cast<int>(end - buf), buf, v.bit_width());
}
} // namespace

int main() {
  // A phase difference of about 10 ms in 2^-64 s units: 1e-2 * 2^64 ~ 1.8e17 (2^57.4); its
  // square is 2^114.8 and a day of them (2^16.4) is 2^131.
  const Int<128> ten_ms = Int<128>::from_decimal("184467440737095516");
  UInt<256> sum;
  constexpr std::uint64_t seconds_per_day = 86400;
  for (std::uint64_t k = 0; k < seconds_per_day; ++k) {
    // Differences that alternate in sign and grow slowly, like a wandering phase.
    const Int<128> d = (k % 2 ? -ten_ms : ten_ms) + Int<128>(static_cast<std::int64_t>(k));
    sum += square(d);
  }
  print("sum of squares:", sum);
  const UInt<256> mean = sum / UInt<256>(seconds_per_day);
  print("mean square:   ", mean);
  // The sum needed more than 128 bits; the mean square fits back in 128.
  return sum.bit_width() > 128 && mean.bit_width() <= 128 ? 0 : 1;
}
