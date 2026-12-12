// cadence: the GEM driver, generic over its register bus and DMA domain, with the PHY
// drivers on its MDIO port. On a board the bus is the mapped block (0xff0b0000 on QEMU's
// xlnx-zcu102) and DMA addresses are physical; here the register model from the driver's
// tests stands in for QEMU's device, so the PHY is found and negotiated, the MAC set to its
// mode, and a frame received and one transmitted with nothing else running.
#include "sim_gem.hpp"

#include <cstdio>
#include <cstring>

using namespace vtr;

int main() {
  using driver = cadence::gem_device<cadence::testing::sim_gem::space::bus_type,
                                     cadence::testing::host_dma>;
  alignas(64) static std::byte rings[driver::memory_needed(64, 64)];
  static fixed_buffer_pool<2048, 96> pool; // receive buffers posted to the device, and frames
  cadence::testing::host_dma dma;
  cadence::testing::sim_gem dev(dma);
  driver drv;
  cadence::gem_config c;
  c.rx_ring = 64;
  c.tx_ring = 64;
  if (!drv.init(dev.bus(), dma, rings, pool, c))
    return 1;
  auto mdio = drv.mdio();
  const auto addr = phy::find_c22(mdio);
  if (!addr)
    return 1;
  phy::c22_phy p(mdio, *addr);
  if (!p.start_autoneg())
    return 1;
  const auto link = p.link_changed();
  if (!link || !*link || !(*link)->up)
    return 1;
  drv.set_link(**link);
  const auto mac = drv.mac();
  std::printf("gem: %02x:%02x:%02x:%02x:%02x:%02x, PHY at %u, link %u Mb/s %s duplex, %u "
              "receive buffers posted\n",
              mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3], mac.bytes[4], mac.bytes[5],
              *addr, (*link)->mbps, (*link)->full_duplex ? "full" : "half", drv.rx_posted());

  std::byte frame[60]{};
  std::memset(frame, 0xff, 6);
  dev.deliver(frame);
  auto a = drv.receive(pool.try_acquire());
  if (!a.await_ready())
    return 1;
  auto got = a.await_resume();
  if (!got.status)
    return 1;
  std::printf("received %zu bytes\n", *got.status);
  // Echo it back.
  if (!drv.try_transmit(std::move(got.buffer)))
    return 1;
  std::printf("sent %zu frame(s)\n", dev.sent.size());
  return dev.sent.size() == 1 ? 0 : 1;
}
