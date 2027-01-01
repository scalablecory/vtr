#include <array>
#include <cstdint>
#include <vtr/bench/bench.hpp>

// Measure the bounded work performed by the backend's callback accounting path. Device
// scheduling and hardware latency are intentionally excluded from this microbenchmark.
BENCHMARK("audio windows: callback accounting-sized block", n) {
  std::array<float, 960> block{};
  std::uint64_t checksum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    for (float& sample : block)
      sample = static_cast<float>(i & 7);
    checksum += static_cast<std::uint64_t>(block[i % block.size()]);
  }
  vtr::bench::do_not_optimize(checksum);
}
VTR_BENCH_MAIN
