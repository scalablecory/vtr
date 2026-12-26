// What a QR code costs at run time: an address's URL at version 2-M (what hello-web's
// display draws when its lease changes), the same with its mask given (no penalty rules),
// and a 1 KB text at version 40-L's half capacity under the penalty rules.
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/qr/qr.hpp>

namespace qr = vtr::qr;

namespace {

// The smoke run (ctest, possibly unoptimized or under a sanitizer) only proves the cases
// run.
std::uint64_t iterations(std::uint64_t n) {
  return vtr::bench::smoke() ? std::min<std::uint64_t>(n, 3) : n;
}

} // namespace

BENCHMARK("qr: http://192.168.100.31 at 2-M, the mask chosen", n) {
  for (std::uint64_t i = 0, rounds = iterations(n); i < rounds; ++i)
    vtr::bench::do_not_optimize(qr::encode<3>("http://192.168.100.31"));
}

BENCHMARK("qr: http://192.168.100.31 at 2-M, mask 0 given", n) {
  for (std::uint64_t i = 0, rounds = iterations(n); i < rounds; ++i)
    vtr::bench::do_not_optimize(qr::encode<3>("http://192.168.100.31", {.mask = 0}));
}

BENCHMARK("qr: 1,476 bytes at 40-L, the mask chosen", n) {
  const std::vector<std::uint8_t> text(1476, 0x5A);
  for (std::uint64_t i = 0, rounds = iterations(n); i < rounds; ++i)
    vtr::bench::do_not_optimize(qr::encode<40>(std::span<const std::uint8_t>(text),
                                               {.level = qr::ecc::low, .min_version = 40}));
}

VTR_BENCH_MAIN
