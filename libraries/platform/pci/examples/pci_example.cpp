// pci: enumerating functions through any configuration-space accessor and reading their
// identity and BARs. The bare-metal platform passes port 0xcf8/0xcfc access; here a small
// array stands in for one virtio-net function at 00:03.0.
#include <cstdio>
#include <vtr/pci/pci.hpp>

namespace {
struct one_function {
  std::uint32_t cfg[64]{};
  std::uint32_t bar0_size = 0x1000;
  std::uint32_t read32(vtr::pci::address a, std::uint16_t off) {
    return a.bus == 0 && a.device == 3 && a.function == 0 ? cfg[off / 4] : 0xffffffffu;
  }
  void write32(vtr::pci::address a, std::uint16_t off, std::uint32_t v) {
    if (a.bus != 0 || a.device != 3 || a.function != 0)
      return;
    if (off == 0x10 && v == ~0u) // BAR sizing: the device answers with its size mask
      v = ~(bar0_size - 1);
    cfg[off / 4] = v;
  }
};
} // namespace

int main() {
  one_function c;
  c.cfg[0] = 0x10411af4; // vendor 1af4 (virtio), device 1041 (network, modern)
  c.cfg[1] = 0x0002;     // command: memory decoding on
  c.cfg[2] = 0x02000001; // class 02: network controller
  c.cfg[4] = 0xfebd1000; // BAR0: 32-bit memory
  int found = 0;
  vtr::pci::enumerate(c, [&](vtr::pci::device<one_function>& d) {
    const auto b = d.read_bar(0);
    std::printf("%02x:%02x.%x %04x:%04x class %02x, BAR0 %s at %llx, %llu bytes\n", d.addr().bus,
                d.addr().device, d.addr().function, d.vendor(), d.device_id(), d.class_code(),
                b.memory ? "memory" : "I/O", static_cast<unsigned long long>(b.base.value),
                static_cast<unsigned long long>(b.size));
    ++found;
  });
  return found == 1 ? 0 : 1;
}
