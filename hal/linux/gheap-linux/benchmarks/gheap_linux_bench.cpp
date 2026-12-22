// What a caller of the process's heap pays, thread-local lookup and checks included: an
// allocation and its free, blocks going out and back in rounds of 64.
#include <cstddef>
#include <cstdint>
#include <vtr/bench/bench.hpp>
#include <vtr/gheap/linux.hpp>

namespace {

using heap = vtr::gheap::general_heap;

template <std::size_t Bytes, bool Sized>
void rounds(std::uint64_t n) {
  void* blocks[64];
  for (std::uint64_t i = 0; i < n; i += 64) {
    for (void*& block : blocks) {
      block = heap::allocate(Bytes);
      vtr::bench::do_not_optimize(block);
    }
    for (void* block : blocks)
      if constexpr (Sized)
        heap::deallocate(block, Bytes, 0);
      else
        heap::deallocate(block);
  }
}

} // namespace

BENCHMARK("gheap-linux: 64 bytes, freed without the size", n) { rounds<64, false>(n); }
BENCHMARK("gheap-linux: 64 bytes, freed with the size", n) { rounds<64, true>(n); }
BENCHMARK("gheap-linux: 4 KiB, freed without the size", n) { rounds<4096, false>(n); }
BENCHMARK("gheap-linux: 100 KiB, freed without the size", n) { rounds<100 << 10, false>(n); }

VTR_BENCH_MAIN
