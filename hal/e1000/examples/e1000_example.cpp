// e1000: the 82574L and 82576 drivers, generic over their register bus and DMA domain. On
// bare metal the bus is BAR0 mapped by pci_function and DMA addresses are physical; here
// the register models from the driver's tests stand in for QEMU's devices, so a frame can
// be received and one transmitted on each chip with nothing else running.
#include "sim_nic.hpp"

#include <cstdio>
#include <cstring>

using namespace vtr;

namespace {
template <class Chip>
bool run(const char* name) {
  using model = e1000::testing::sim_nic<Chip>;
  using driver = e1000::nic_device<typename model::space::bus_type, e1000::testing::host_dma, Chip>;
  alignas(128) static std::byte rings[driver::memory_needed(64, 64)];
  static fixed_buffer_pool<2048, 96> pool; // receive buffers posted to the device, and frames
  e1000::testing::host_dma dma;
  model dev(dma);
  driver drv;
  e1000::nic_config c;
  c.rx_ring = 64;
  c.tx_ring = 64;
  if (!drv.init(dev.bus(), dma, rings, pool, c))
    return false;
  const auto mac = drv.mac();
  std::printf("%s: %02x:%02x:%02x:%02x:%02x:%02x, link %s, %u receive buffers posted\n", name,
              mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3], mac.bytes[4], mac.bytes[5],
              drv.link_up() ? "up" : "down", drv.rx_posted());

  // The device delivers a broadcast frame; a receive completes at once with it.
  std::byte frame[60]{};
  std::memset(frame, 0xff, 6);
  std::memcpy(frame + 14, "hello", 5);
  dev.deliver(frame);
  auto rx = drv.receive(pool.try_acquire());
  if (!rx.await_ready())
    return false;
  auto got = rx.await_resume();
  std::printf("%s: received %u bytes\n", name, got.buffer.size());

  // A frame goes out; the device sends it and the next poll reclaims its descriptor.
  lease out = pool.try_acquire();
  std::memcpy(out.append(60).data(), frame, 60);
  if (!drv.try_transmit(std::move(out)))
    return false;
  drv.poll();
  std::printf("%s: the device sent %zu frame(s), %u in flight\n", name, dev.sent.size(),
              drv.tx_in_flight());
  const bool ok = got.buffer.size() == 60 && dev.sent.size() == 1 && drv.tx_in_flight() == 0;
  got.buffer.reset();
  drv.shutdown();
  return ok && dev.violations.empty() && dev.s.faults() == 0;
}
} // namespace

int main() {
  return run<e1000::e1000e_chip>("82574L") && run<e1000::igb_chip>("82576") ? 0 : 1;
}
