// What a caller of the process's heap pays beside the C library's malloc: an allocation and
// its free, blocks going out and back in rounds of 64.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vtr/bench/bench.hpp>
#include <vtr/gheap/windows.hpp>

namespace {

struct c_library {
  static void* allocate(std::size_t bytes) noexcept { return std::malloc(bytes); }
  static void deallocate(void* block) noexcept { std::free(block); }
};
using heap = vtr::gheap::general_heap;

template <class Heap, std::size_t Bytes>
void rounds(std::uint64_t n) {
  void* blocks[64];
  for (std::uint64_t i = 0; i < n; i += 64) {
    for (void*& block : blocks) {
      block = Heap::allocate(Bytes);
      vtr::bench::do_not_optimize(block);
    }
    for (void* block : blocks)
      Heap::deallocate(block);
  }
}

} // namespace

BENCHMARK("gheap-windows: 64 bytes", n) { rounds<heap, 64>(n); }
BENCHMARK("malloc: 64 bytes", n) { rounds<c_library, 64>(n); }
BENCHMARK("gheap-windows: 4 KiB", n) { rounds<heap, 4096>(n); }
BENCHMARK("malloc: 4 KiB", n) { rounds<c_library, 4096>(n); }
BENCHMARK("gheap-windows: 100 KiB", n) { rounds<heap, 100 << 10>(n); }
BENCHMARK("malloc: 100 KiB", n) { rounds<c_library, 100 << 10>(n); }

VTR_BENCH_MAIN
