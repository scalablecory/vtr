// Fuzz target: what a LAN95xx sends on its bulk IN endpoint. The driver comes up on the
// function model; the input is cut into transfers (a length byte, then that many bytes,
// sent as one packet each), and the driver receives until they are used up. Whatever the
// device sends, a delivered frame is 14 to 1514 bytes and fits its lease, and the run is
// bounded (no spin on a hostile transfer).
#include <cstdlib>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/lan95xx/testing/sim_lan95xx.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/enumerate.hpp>

using namespace vtr;
using nic_t = lan95xx::device<usb::testing::sim_host, exec::executor, 4>;

namespace {
fixed_buffer_pool<2048, 8> pool;

task<void> body(usb::testing::sim_host& hc, exec::executor& ex, nic_t& nic, usb::device& d,
                lan95xx::testing::lan95xx_model& fn, const std::uint8_t* data, std::size_t size) {
  auto spd = co_await usb::reset_root_port(hc, ex, {});
  lease buf = pool.try_acquire();
  if (!spd || !co_await usb::enumerate(hc, ex, *spd, 1, buf, d, {}) ||
      !co_await usb::read_configuration(hc, ex, d, 0, buf, {}))
    std::abort();
  const auto f = lan95xx::find_function(buf.bytes());
  if (!f || !co_await nic.start(d, *f, std::move(buf), {}))
    std::abort();
  for (std::size_t at = 0; at < size;) {
    const std::size_t want = data[at] % 65;
    ++at;
    const std::size_t n = std::min<std::size_t>(want, size - at);
    fn.raw_to_host.emplace_back(reinterpret_cast<const std::byte*>(data + at),
                                reinterpret_cast<const std::byte*>(data + at + n));
    at += n;
  }
  while (!fn.raw_to_host.empty()) {
    io::cancel_source src;
    exec::executor::deadline dl(ex, src, ex.now() + time::milliseconds(20));
    auto c = co_await nic.receive(pool.try_acquire(), src.token());
    if (c.status && (*c.status < 14 || *c.status > 1514 || c.buffer.size() != *c.status))
      std::abort();
  }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  usb::testing::sim_host hc;
  lan95xx::testing::lan95xx_model fn;
  hc.attach(&fn);
  {
    nic_t nic(hc, ex);
    usb::device d;
    bool done = false;
    struct hook_t : detached_hook {
      bool* done;
    } hook;
    hook.done = &done;
    hook.on_done = [](detached_hook* h) noexcept { *static_cast<hook_t*>(h)->done = true; };
    start_detached(body(hc, ex, nic, d, fn, data, size), &hook);
    for (int i = 0; i < 2'000'000 && !done; ++i) {
      bool p = ex.fire_timers() > 0;
      p |= ex.run_ready(16) > 0;
      p |= hc.poll();
      if (!p)
        w.wait(ex.next_timer());
    }
    if (!done)
      std::abort();
    hc.shutdown();
  }
  return 0;
}
