// Fuzzes enumeration, BAR sizing and the capability walk against a configuration space a
// hostile device (or device model) controls. The input supplies the registers of up to
// four functions (devices 0 to 3, any of them a bridge; every bus shows the same four) and
// the masks BAR sizing writes read back. Checks that each bus is scanned once (bridges
// naming the same bus once made the scan exponential) and that everything stays in bounds.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vtr/pci/pci.hpp>

namespace {
struct fuzz_space {
  std::uint32_t cfg[4][64]{};
  std::uint32_t size_mask[4][6]{};
  unsigned accesses = 0;
  int which(vtr::pci::address a) const noexcept {
    return a.function == 0 && a.device < 4 ? a.device : -1;
  }
  std::uint32_t read32(vtr::pci::address a, std::uint16_t off) noexcept {
    ++accesses;
    const int f = which(a);
    return f < 0 || off >= 256 ? 0xffffffffu : cfg[f][off / 4];
  }
  void write32(vtr::pci::address a, std::uint16_t off, std::uint32_t v) noexcept {
    const int f = which(a);
    if (f < 0 || off >= 256)
      return;
    const unsigned i = off / 4;
    if (i >= 4 && i < 10 && v == ~0u)
      v = size_mask[f][i - 4]; // the device answers a sizing write as it likes
    if (i == 1)                // the status half is not writable: the capability-list bit stays
      v = (v & 0xffffu) | (cfg[f][1] & 0xffff0000u);
    cfg[f][i] = v;
  }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  fuzz_space s;
  std::size_t n = std::min(size, sizeof s.cfg);
  std::memcpy(s.cfg, data, n);
  if (size > n)
    std::memcpy(s.size_mask, data + n, std::min(size - n, sizeof s.size_mask));
  unsigned functions = 0;
  vtr::pci::enumerate(s, [&functions](vtr::pci::device<fuzz_space>& d) {
    ++functions;
    for (unsigned b = 0; b < 6; ++b)
      (void)d.read_bar(b);
    std::uint8_t cap = 0;
    for (int hops = 0; hops < 64 && (cap = d.find_capability(0x05, cap)) != 0; ++hops) {
    }
    vtr::pci::msix_info m;
    (void)d.read_msix(m);
    // Masking writes inside or past the capability, never the header below it.
    vtr::pci::msi_info msi;
    if (d.read_msi(msi)) {
      const std::uint32_t header = d.read32(vtr::pci::reg::command);
      (void)d.mask_msi(msi, 0, true);
      if (d.read32(vtr::pci::reg::command) != header)
        __builtin_trap();
    }
  });
  if (functions > 4 * 256) // each of at most 256 buses once
    __builtin_trap();
  return 0;
}
