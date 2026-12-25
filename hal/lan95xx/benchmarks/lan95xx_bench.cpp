// The driver's cost per frame over the simulated host and function model: a 1514-byte
// frame out (command words in the headroom) and one in (status word and FCS trimmed). The
// model's own work is part of the time: a ceiling for the driver, not a board's number.
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/lan95xx/testing/sim_lan95xx.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/enumerate.hpp>

using namespace vtr;

namespace {
using nic_t = lan95xx::device<usb::testing::sim_host, exec::executor, 4>;

struct rig {
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  usb::testing::sim_host hc;
  lan95xx::testing::lan95xx_model fn{[] {
    lan95xx::testing::model_options o;
    o.bulk_packet = 512;
    return o;
  }()};
  fixed_buffer_pool<2048, 8> pool;
  usb::device d;
  nic_t nic{hc, ex};
  rig() {
    hc.attach(&fn);
    run(up(*this));
  }
  ~rig() { hc.shutdown(); }
  static task<void> up(rig& r) {
    auto spd = co_await usb::reset_root_port(r.hc, r.ex, {});
    lease buf = r.pool.try_acquire();
    (void)co_await usb::enumerate(r.hc, r.ex, *spd, 1, buf, r.d, {});
    (void)co_await usb::read_configuration(r.hc, r.ex, r.d, 0, buf, {});
    const auto f = lan95xx::find_function(buf.bytes());
    if (f)
      (void)co_await r.nic.start(r.d, *f, std::move(buf), {});
  }
  void run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    while (!hook.done) {
      bool p = ex.fire_timers() > 0;
      p |= ex.run_ready(16) > 0;
      p |= hc.poll();
      if (!p)
        w.wait(ex.next_timer());
    }
  }
  static task<void> rx(nic_t& n, lease l, std::size_t& got) {
    auto c = co_await n.receive(std::move(l));
    got = c.status ? *c.status : 0;
  }
};
} // namespace

BENCHMARK("lan95xx: 1514-byte frame out and in (driver, host and function model)", n) {
  rig r;
  const usb::testing::bytes frame(1514, std::byte{0x5a});
  for (std::uint64_t i = 0; i < n; ++i) {
    lease l = r.pool.try_acquire();
    l.clear(64);
    std::memcpy(l.append(1514).data(), frame.data(), 1514);
    (void)r.nic.try_transmit(std::move(l));
    r.fn.to_host.push_back(frame);
    std::size_t got = 0;
    r.run(rig::rx(r.nic, r.pool.try_acquire(), got));
    r.fn.from_host.clear();
    bench::do_not_optimize(got);
  }
}

VTR_BENCH_MAIN
