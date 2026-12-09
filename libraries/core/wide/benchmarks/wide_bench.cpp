// What the stability estimators pay per sample: squaring a 128-bit difference into a
// 256-bit sum, plus the general multiply and divide at 256 bits.
#include <vtr/bench/bench.hpp>
#include <vtr/wide/wide.hpp>

using namespace vtr::wide;

BENCHMARK("wide: square a 128-bit value and add it to a 256-bit sum", n) {
  Int<128> x(0x123456789abcdefll);
  UInt<256> sum;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    sum += square(x);
    x += Int<128>(static_cast<std::int64_t>(i));
  }
  vtr::bench::do_not_optimize(sum);
}

BENCHMARK("wide: 256 x 256 truncated multiply", n) {
  UInt<256> a = UInt<256>::max() / UInt<256>(7u), b = UInt<256>::max() / UInt<256>(13u);
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(a);
    a = a * b + UInt<256>(i);
  }
  vtr::bench::do_not_optimize(a);
}

BENCHMARK("wide: 256 / 128 divide", n) {
  UInt<256> a = UInt<256>::max() / UInt<256>(3u);
  const UInt<256> d = (UInt<256>(0x123456789abcdefull) << 64) | UInt<256>(0xfedcba9876543210ull);
  UInt<256> q;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(a);
    q = a / d;
    a.w[0] ^= q.w[0] | 1u;
  }
  vtr::bench::do_not_optimize(q);
}

BENCHMARK("wide: 256 / 64 divide", n) {
  UInt<256> a = UInt<256>::max() / UInt<256>(3u);
  UInt<256> q;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(a);
    q = a / UInt<256>(1'000'000'007u);
    a.w[0] ^= q.w[0] | 1u;
  }
  vtr::bench::do_not_optimize(q);
}

VTR_BENCH_MAIN
