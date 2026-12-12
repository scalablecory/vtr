// lan95xx example: a simulated LAN9514 Ethernet function on a simulated USB host. The
// example enumerates it, brings it up, sends one frame and receives one.
#include "sim_lan95xx.hpp"

#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/enumerate.hpp>

using namespace vtr;
using nic_t = lan95xx::device<usb::testing::sim_host, exec::executor, 4>;

namespace {
fixed_buffer_pool<2048, 8> pool;

task<void> demo(usb::testing::sim_host& hc, exec::executor& ex, nic_t& nic, usb::device& d,
                bool& ok) {
  auto spd = co_await usb::reset_root_port(hc, ex, {});
  lease buf = pool.try_acquire();
  if (!spd || !co_await usb::enumerate(hc, ex, *spd, 1, buf, d, {}) ||
      !lan95xx::is_lan95xx(d.descriptor) ||
      !co_await usb::read_configuration(hc, ex, d, 0, buf, {}))
    co_return;
  const auto f = lan95xx::find_function(buf.bytes());
  if (!f || !co_await nic.start(d, *f, std::move(buf), {}))
    co_return;
  lease out = pool.try_acquire();
  std::memset(out.append(60).data(), 0xff, 60);
  if (!nic.try_transmit(std::move(out)))
    co_return;
  auto c = co_await nic.receive(pool.try_acquire());
  ok = c.status && *c.status == 64;
}
} // namespace

int main() {
  sim::world w;
  sim::virtual_clock clock{w};
  exec::fixed_executor<16> ex{time::clock_ref(clock)};
  usb::testing::sim_host hc;
  lan95xx::testing::lan95xx_model fn;
  hc.attach(&fn);
  fn.to_host.push_back(usb::testing::bytes(64, std::byte{0x42}));
  nic_t nic(hc, ex);
  usb::device d;
  bool ok = false, done = false;
  struct hook_t : detached_hook {
    bool* done;
  } hook;
  hook.done = &done;
  hook.on_done = [](detached_hook* h) noexcept { *static_cast<hook_t*>(h)->done = true; };
  start_detached(demo(hc, ex, nic, d, ok), &hook);
  for (int i = 0; i < 1'000'000 && !done; ++i) {
    bool p = ex.fire_timers() > 0;
    p |= ex.run_ready(16) > 0;
    p |= hc.poll();
    if (!p)
      w.wait(ex.next_timer());
  }
  const auto m = nic.mac();
  std::printf("lan95xx: chip %04x, MAC %02x:%02x:%02x:%02x:%02x:%02x, link %s, %zu frame(s) "
              "sent, receive %s\n",
              nic.chip_id(), m.bytes[0], m.bytes[1], m.bytes[2], m.bytes[3], m.bytes[4], m.bytes[5],
              nic.link_up() ? "up" : "down", fn.from_host.size(), ok ? "ok" : "FAILED");
  hc.shutdown();
  return ok && fn.from_host.size() == 1 ? 0 : 1;
}
