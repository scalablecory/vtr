// A number of 256 bits as text and back, and the short number that most of them are.
#include <cstdint>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/wide/text.hpp>

namespace wide = vtr::wide;

namespace {

void write(std::uint64_t rounds, wide::uint256 value) {
  for (std::uint64_t i = 0; i < rounds; ++i) {
    vtr::bench::do_not_optimize(value);
    auto written = wide::text(value);
    vtr::bench::do_not_optimize(written);
  }
}

void read(std::uint64_t rounds, std::string_view digits) {
  for (std::uint64_t i = 0; i < rounds; ++i) {
    vtr::bench::do_not_optimize(digits);
    auto value = wide::from_text<wide::uint256>(digits);
    vtr::bench::do_not_optimize(value);
  }
}

constexpr auto longest = wide::text(wide::uint256::max());

} // namespace

BENCHMARK("wide: write 256 bits, 78 digits", n) { write(n, wide::uint256::max()); }
BENCHMARK("wide: write 256 bits, 5 digits", n) { write(n, wide::uint256(86'400u)); }
BENCHMARK("wide: read 256 bits, 78 digits", n) { read(n, longest); }
BENCHMARK("wide: read 256 bits, 5 digits", n) { read(n, "86400"); }

VTR_BENCH_MAIN
