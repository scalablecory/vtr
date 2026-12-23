// xhci: the host driver brought up on its register model (tests/sim_xhci.hpp) with a
// simulated USB 3 CDC-ECM function on root port 1, as kernel_xhci_net_virt_qemu does on
// QEMU's virt with qemu-xhci and usb-net: reset the port (through its port_view, a
// usb::root_hub), enumerate, find the ECM configuration, start the function, then send
// one frame and receive one. On a board the bus is regs::mmio_bus over BAR 0 and the
// domain the platform's PCI DMA domain.
#include "sim_xhci.hpp"

#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/recovery.hpp>
#include <vtr/xhci/xhci.hpp>

using namespace vtr;
using driver = xhci::host<xhci::testing::sim_xhci::bus_type, xhci::testing::host_dma>;
using ecm = usb::cdc::ecm_device<driver, exec::executor>;

namespace {
fixed_buffer_pool<4096, 8> pool; // an ECM receive at 1024-byte packets needs 3 KiB

struct ticking {
  time::instant t{};
  time::instant now() noexcept {
    t = t + time::microseconds(1);
    return t;
  }
};

task<void> bring_up(driver& hc, exec::executor& ex, usb::device& d, ecm& e, int& status) {
  status = 1;
  auto port = hc.root_port(1);
  auto spd = co_await usb::reset_root_port(port, ex, {});
  lease scratch = pool.try_acquire();
  if (!spd || !co_await usb::enumerate(hc, ex, *spd, 1, scratch, d, {}))
    co_return;
  auto f = co_await usb::cdc::find_function(hc, ex, d, scratch, {});
  if (!f || !co_await e.start(d, *f, std::move(scratch), {}))
    co_return;
  lease out = pool.try_acquire();
  auto frame = out.append(60);
  std::memset(frame.data(), 0xff, 6); // broadcast
  if (!e.try_transmit(std::move(out)))
    co_return;
  auto in = co_await e.receive(pool.try_acquire());
  status = in.status && *in.status == 64 ? 0 : 2;
}
} // namespace

int main() {
  xhci::testing::host_dma dma;
  xhci::testing::sim_xhci dev(dma);
  usb::testing::ecm_model::options o;
  o.bulk_packet = 1024;
  usb::testing::ecm_model fn(o);
  fn.speed = usb::speed::super;
  fn.max_packet0 = 512;
  fn.device_descriptor[2] = std::byte{0x00}; // bcdUSB 3.0
  fn.device_descriptor[3] = std::byte{0x03};
  fn.device_descriptor[7] = std::byte{9}; // 2^9
  fn.to_host.push_back(usb::testing::bytes(64, std::byte{0x5a}));
  dev.attach(1, &fn);
  ticking tick;
  driver hc;
  if (!hc.init(dev.bus(), xhci::testing::sim_xhci::window, dma, time::clock_ref(tick)))
    return 1;
  sim::world w;
  sim::virtual_clock clock(w);
  exec::executor ex{time::clock_ref(clock)};
  usb::device d;
  ecm e(hc, ex);
  int status = -1;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(bring_up(hc, ex, d, e, status), &hook);
  for (int i = 0; i < 1'000'000 && !hook.done; ++i) {
    bool p = ex.fire_timers() > 0;
    p |= ex.run_ready(16) > 0;
    p |= dev.step();
    p |= hc.poll();
    if (!p)
      w.wait(ex.next_timer());
  }
  const auto m = e.mac();
  std::printf("ECM %02x:%02x:%02x:%02x:%02x:%02x at address %u (slot %u) on a %u-port xHC: "
              "%llu TDs, %llu commands, %llu frame sent (%zu on the wire), status %d\n",
              m.bytes[0], m.bytes[1], m.bytes[2], m.bytes[3], m.bytes[4], m.bytes[5], d.address,
              hc.slot_of(d.address), hc.ports(), static_cast<unsigned long long>(hc.stats().tds),
              static_cast<unsigned long long>(hc.stats().commands),
              static_cast<unsigned long long>(e.stats().tx_frames), fn.from_host.size(), status);
  hc.shutdown();
  return status == 0 && fn.from_host.size() == 1 ? 0 : 1;
}
