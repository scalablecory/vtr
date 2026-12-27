// The portable C functions beside this machine's C library: what a program without an operating
// system pays for having them small.
#include <cstring>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/c_functions/c_functions.hpp>

namespace {

namespace functions = vtr::c_functions;

template <void* (*Copy)(void*, const void*, std::size_t)>
void copies(std::uint64_t rounds, std::size_t size) {
  const std::vector<unsigned char> from(size, 1);
  std::vector<unsigned char> to(size);
  for (std::uint64_t i = 0; i < rounds; ++i) {
    vtr::bench::do_not_optimize(size);
    vtr::bench::do_not_optimize(Copy(to.data(), from.data(), size));
  }
}
void* theirs(void* to, const void* from, std::size_t size) { return std::memcpy(to, from, size); }

void compares(std::uint64_t rounds, std::size_t size) {
  const std::vector<unsigned char> one(size, 1), same(size, 1);
  for (std::uint64_t i = 0; i < rounds; ++i) {
    vtr::bench::do_not_optimize(size);
    vtr::bench::do_not_optimize(functions::compare(one.data(), same.data(), size));
  }
}

} // namespace

BENCHMARK("c-functions: copy 16 bytes", n) { copies<&functions::copy>(n, 16); }
BENCHMARK("c-functions: copy 1500 bytes", n) { copies<&functions::copy>(n, 1500); }
BENCHMARK("the C library's: copy 16 bytes", n) { copies<&theirs>(n, 16); }
BENCHMARK("the C library's: copy 1500 bytes", n) { copies<&theirs>(n, 1500); }
BENCHMARK("c-functions: compare 1500 bytes", n) { compares(n, 1500); }

VTR_BENCH_MAIN
