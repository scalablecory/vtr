// dwc2: the host driver brought up on its register model (tests/sim_dwc2.hpp) with a
// simulated CDC-ECM function on the root port, as kernel_usb_raspi3b_qemu does on QEMU's
// raspi3b with usb-net: reset the port, enumerate, find the ECM configuration, start the
// function, then send one frame and receive one. On a board the bus is regs::mmio_bus at
// the tree's address and the domain the board's (bus addresses through dma-ranges).
#include "sim_dwc2.hpp"

#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>

using namespace vtr;
using driver = dwc2::host<dwc2::testing::sim_dwc2::space::bus_type, dwc2::testing::host_dma>;
using ecm = usb::cdc::ecm_device<driver, exec::executor>;

namespace {
fixed_buffer_pool<2048, 8> pool;

task<void> bring_up(driver& hc, exec::executor& ex, usb::device& d, ecm& e, int& status) {
  status = 1;
  auto spd = co_await usb::reset_root_port(hc, ex, {});
  lease scratch = pool.try_acquire();
  if (!spd || !co_await usb::enumerate(hc, ex, *spd, 1, scratch, d, {}))
    co_return;
  std::optional<usb::cdc::ecm_function> f;
  for (std::uint8_t i = 0; i < d.descriptor.configurations && !f; ++i)
    if (co_await usb::read_configuration(hc, ex, d, i, scratch, {}))
      f = usb::cdc::find_ecm(scratch.bytes());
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
  dwc2::testing::host_dma dma;
  dwc2::testing::sim_dwc2 dev(dma);
  usb::testing::ecm_model fn;
  fn.to_host.push_back(usb::testing::bytes(64, std::byte{0x5a}));
  dev.attach(&fn);
  driver hc;
  if (!hc.init(dev.bus(), dma))
    return 1;
  sim::world w;
  sim::virtual_clock clock(w);
  exec::fixed_executor<16> ex{time::clock_ref(clock)};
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
  std::printf("ECM %02x:%02x:%02x:%02x:%02x:%02x at address %u over %u channels: "
              "%llu stages, %llu frame sent (%zu on the wire), status %d\n",
              m.bytes[0], m.bytes[1], m.bytes[2], m.bytes[3], m.bytes[4], m.bytes[5], d.address,
              hc.channels(), static_cast<unsigned long long>(hc.stats().stages),
              static_cast<unsigned long long>(e.stats().tx_frames), fn.from_host.size(), status);
  hc.shutdown();
  return status == 0 && fn.from_host.size() == 1 ? 0 : 1;
}
