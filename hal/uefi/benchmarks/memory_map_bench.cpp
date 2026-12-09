// Boot-time cost of reading the firmware's memory map: OVMF with 256 MiB reports about 100
// descriptors; a large server a few hundred.
#include <cstring>
#include <vector>
#include <vtr/bench/bench.hpp>
#include <vtr/uefi/memory_map.hpp>

using namespace vtr;

namespace {
std::vector<std::byte> make_map(unsigned n) {
  std::vector<std::byte> b(std::size_t{n} * 48);
  for (unsigned i = 0; i < n; ++i) {
    const uefi::memory_descriptor d{i % 3 ? uefi::conventional : uefi::loader_data,
                                    (std::uint64_t{i} << 24) + (1u << 20), 0, (i * 37u) % 4096 + 1,
                                    0};
    std::memcpy(b.data() + std::size_t{i} * 48, &d, sizeof d);
  }
  return b;
}
} // namespace

BENCHMARK("uefi: validate and select 32 regions from a 300-descriptor map", n) {
  const auto bytes = make_map(300);
  const uefi::memory_map m{bytes.data(), bytes.size(), 48};
  std::uint64_t acc = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(m);
    const auto s = uefi::validate(m);
    acc += s ? s->ram_end : 0;
    acc += uefi::select_conventional<32>(m).count;
  }
  bench::do_not_optimize(acc);
}

VTR_BENCH_MAIN
