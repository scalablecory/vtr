// Boot-time code, measured so a regression shows up: building the platform's identity map
// (RAM in blocks, the image's pages split out) and translating addresses through it.
#include <cstdint>
#include <vector>
#include <vtr/aarch64/page_tables.hpp>
#include <vtr/bench/bench.hpp>

namespace {
struct alignas(4096) aligned_table {
  vtr::aarch64::table t;
};
constexpr std::uint64_t GiB = 1ull << 30, MiB = 1ull << 20;
} // namespace

BENCHMARK("aarch64: identity map of 4 GiB RAM with the image split into pages", n) {
  std::vector<aligned_table> pool(16);
  for (std::uint64_t i = 0; i < n; ++i) {
    for (auto& t : pool)
      for (auto& e : t.t)
        e = 0;
    vtr::aarch64::identity_map m(
        {reinterpret_cast<vtr::aarch64::table*>(pool.data()), pool.size()});
    m.map(GiB, 5 * GiB, {});
    m.map(GiB + 2 * MiB, GiB + 2 * MiB + (1 << 20), {vtr::aarch64::memory::normal, false, true});
    m.unmap(GiB + 8 * MiB, GiB + 8 * MiB + 4096);
    vtr::bench::do_not_optimize(m);
  }
}

BENCHMARK("aarch64: lookup through four levels", n) {
  std::vector<aligned_table> pool(16);
  vtr::aarch64::identity_map m({reinterpret_cast<vtr::aarch64::table*>(pool.data()), pool.size()});
  m.map(GiB, 2 * GiB, {});
  m.unmap(GiB + 4096, GiB + 8192);
  std::uint64_t sum = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    const auto t = m.lookup(GiB + ((i * 4096) & (64 * MiB - 1)));
    sum += t ? t->level : 0;
  }
  vtr::bench::do_not_optimize(sum);
}

VTR_BENCH_MAIN
