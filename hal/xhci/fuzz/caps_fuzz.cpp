// Fuzz target: the capability registers and the extended capability list. The input
// supplies the register window's size and contents; init, the port calls, a poll and the
// shutdown then run over it. Wherever the controller says its register sets are, no access
// may leave the window or be unaligned (on hardware: another device's registers, or a
// fault), and the domain gets its mapping back.
//
// Input: two bytes, the window's size in dwords (14 bits, little-endian), then the window's
// contents from offset 0 (what the input does not reach is zero).
#include "caps_model.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vtr/xhci/testing/sim_xhci.hpp>
#include <vtr/xhci/xhci.hpp>

using namespace vtr;

namespace {
using model = xhci::testing::caps_model;
// 10 ms a read: a bounded wait that cannot end takes a hundred polls.
struct ticking_clock {
  time::instant at{};
  time::instant now() noexcept {
    at = at + time::milliseconds(10);
    return at;
  }
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 2)
    return 0;
  const std::uint32_t dwords = (data[0] | (std::uint32_t{data[1]} << 8)) & 0x3fff;
  model m(dwords * 4);
  for (std::size_t at = 2, off = 0; at + 4 <= size && off + 4 <= m.window(); at += 4, off += 4) {
    std::uint32_t v = 0;
    std::memcpy(&v, data + at, 4);
    m.set(static_cast<std::uint32_t>(off), v);
  }
  xhci::testing::host_dma dma;
  ticking_clock clock;
  {
    xhci::host<model::bus_type, xhci::testing::host_dma> drv;
    if (drv.init(m.bus(), m.window(), dma, time::clock_ref(clock))) {
      for (unsigned p = 0; p <= drv.ports() + 1; ++p) {
        (void)drv.port(p);
        (void)drv.port_major(p);
        drv.set_port_reset(p, true);
      }
      (void)drv.poll();
    }
  }
  if (m.outside != 0 || dma.live() != 0 || dma.mismatched != 0)
    std::abort();
  return 0;
}
