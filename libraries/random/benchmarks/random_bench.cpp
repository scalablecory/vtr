#include <vtr/bench/bench.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/siphash.hpp>

using namespace vtr;

BENCHMARK("random: siphash24 of a 12-byte four-tuple (ISN, port key)", n) {
  const random::key k{0x0123456789abcdefull, 0xfedcba9876543210ull};
  std::uint64_t acc = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const std::uint64_t w[2] = {0xc0a80001c0a80002ull ^ i, 0x00500000c350ull};
    acc += random::siphash24_words(k, w);
  }
  bench::do_not_optimize(acc);
}

BENCHMARK("random: generator next()", n) {
  random::generator g(random::key{1, 2});
  std::uint64_t acc = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    acc += g.next();
  bench::do_not_optimize(acc);
}

BENCHMARK("random: generator below(2001)", n) {
  random::generator g(random::key{1, 2});
  std::uint64_t acc = 0;
  for (std::uint64_t i = 0; i < n; ++i)
    acc += g.below(2001);
  bench::do_not_optimize(acc);
}

VTR_BENCH_MAIN
