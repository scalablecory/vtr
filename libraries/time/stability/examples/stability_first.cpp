// Says how steady a clock is, from how far it was off, in nanoseconds, a line each second.
#include <array>
#include <cstdio>
#include <vtr/stability/streaming.hpp>

namespace stability = vtr::stability;

int main() {
  // The Allan deviation over 1 second to 10000, of samples a second (1e9 ns) apart.
  stability::adev<5> steadiness({1, 10, 100, 1000, 10000}, 1'000'000'000);

  static std::array<stability::history<>::entry, 32768> storage;
  stability::history<> history(storage);
  for (long long off; std::scanf("%lld", &off) == 1;) {
    history.push(off);
    steadiness.update(history);
  }

  std::puts("over        rate changes by");
  for (std::size_t i = 0; i < 5; ++i) {
    std::printf("%5d s     ", int(steadiness.m(i)));
    if (const auto change = steadiness.deviation(i))
      std::printf("%.1e\n", *change);
    else
      std::puts("(too few samples)");
  }
}
