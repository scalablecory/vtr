// Boot-time code, measured so a regression in the bus scan shows up. Each configuration
// read is a port access on hardware (hundreds of ns under KVM), so the count of reads is
// what matters there; this measures the scan's own cost over a fake space.
#include <vtr/bench/bench.hpp>
#include <vtr/pci/pci.hpp>

namespace {
struct fake_bus { // functions at devices 1..4 of bus 0
  std::uint32_t cfg[5][64]{};
  std::uint64_t reads = 0;
  std::uint32_t read32(vtr::pci::address a, std::uint16_t off) {
    ++reads;
    return a.bus == 0 && a.function == 0 && a.device >= 1 && a.device <= 4 ? cfg[a.device][off / 4]
                                                                           : 0xffffffffu;
  }
  void write32(vtr::pci::address a, std::uint16_t off, std::uint32_t v) {
    if (a.bus == 0 && a.function == 0 && a.device >= 1 && a.device <= 4)
      cfg[a.device][off / 4] = v;
  }
};
} // namespace

BENCHMARK("pci: enumerate bus 0 (4 functions)", n) {
  fake_bus b;
  for (unsigned d = 1; d <= 4; ++d) {
    b.cfg[d][0] = 0x10411af4;
    b.cfg[d][2] = 0x02000001;
  }
  for (std::uint64_t i = 0; i < n; ++i) {
    unsigned found = 0;
    vtr::pci::enumerate(b, [&found](vtr::pci::device<fake_bus>&) { ++found; });
    vtr::bench::do_not_optimize(found);
  }
}

VTR_BENCH_MAIN
