#include <vtr/bench/bench.hpp>
#include <vtr/core/endian.hpp>

BENCHMARK("core: load_be32 over 4 KiB", n) {
  alignas(64) static std::byte buf[4096]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    std::uint32_t sum = 0;
    for (std::size_t off = 0; off + 4 <= sizeof buf; off += 4)
      sum += vtr::load_be32(buf + off);
    vtr::bench::do_not_optimize(sum);
  }
}

VTR_BENCH_MAIN
