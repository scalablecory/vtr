// What a C program's malloc and free cost over the shim: gheap_linux_bench's rounds through the
// C names, with the look at whose block each free is given and errno kept.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vtr/bench/bench.hpp>
#include <vtr/malloc_shim/malloc_shim.hpp>

namespace {

void rounds(std::uint64_t n, std::size_t bytes) {
  void* blocks[64];
  for (std::uint64_t i = 0; i < n; i += 64) {
    for (void*& block : blocks) {
      block = std::malloc(bytes);
      vtr::bench::do_not_optimize(block);
    }
    for (void* block : blocks)
      std::free(block);
  }
}

} // namespace

BENCHMARK("malloc-shim: 64 bytes", n) { rounds(n, 64); }
BENCHMARK("malloc-shim: 4 KiB", n) { rounds(n, 4096); }
BENCHMARK("malloc-shim: 100 KiB", n) { rounds(n, 100 << 10); }

VTR_BENCH_MAIN
