// What usb_test's files share: a simulated bus in virtual time (the simulated host with an
// ECM function on its port), root-port enumeration, and an ECM device brought up on it.
#pragma once

#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/testing/sim_host.hpp>

#include <cstring>
#include <optional>

namespace usb_tests {

using namespace vtr;
using namespace vtr::usb;
using testing_bytes = usb::testing::bytes;
using usb::testing::ecm_model;
using usb::testing::sim_host;

// A simulated bus: virtual time, an executor, the host, an ECM function on its port.
struct bench {
  explicit bench(ecm_model::options o = {}, unsigned channels = 4) : hc(channels), fn(o) {
    hc.attach(&fn);
  }
  ~bench() { hc.shutdown(); }
  sim::world w;
  sim::virtual_clock clock{w};
  exec::executor ex{time::clock_ref(clock)};
  sim_host hc;
  ecm_model fn;
  fixed_buffer_pool<2048, 32> pool;

  // Runs until `t` finishes; false on a stall (nothing to do, no timer), after `limit`
  // of virtual time, or after `max_spins` turns of the loop (a spin).
  bool run(task<void> t, time::duration limit = time::seconds(60), int max_spins = 1'000'000) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    const time::instant end = w.now() + limit;
    for (int spins = 0; !hook.done; ++spins) {
      if (spins > max_spins)
        return false;
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= hc.poll();
      if (progress)
        continue;
      const time::instant d = ex.next_timer();
      if (d == time::instant::max() || d > end)
        return false;
      w.wait(d);
    }
    return true;
  }
};

inline task<void> do_enumerate(bench& b, std::uint8_t address, device& d, io::result<void>& out) {
  auto s = co_await reset_root_port(b.hc, b.ex, {});
  if (!s) {
    out = std::unexpected(s.error());
    co_return;
  }
  lease scratch = b.pool.try_acquire();
  out = co_await enumerate(b.hc, b.ex, *s, address, scratch, d, {});
}

using ecm = cdc::ecm_device<sim_host, exec::executor, 8>;

inline task<void> bring_up(bench& b, device& d, ecm& e, io::result<void>& out) {
  io::result<void> r{};
  co_await do_enumerate(b, 1, d, r);
  if (!r) {
    out = r;
    co_return;
  }
  lease buf = b.pool.try_acquire();
  std::optional<cdc::ecm_function> f;
  for (std::uint8_t i = 0; i < d.descriptor.configurations && !f; ++i) {
    auto h = co_await read_configuration(b.hc, b.ex, d, i, buf, {});
    if (h)
      f = cdc::find_ecm(buf.bytes());
  }
  if (!f) {
    out = std::unexpected(io::error::unsupported);
    co_return;
  }
  out = co_await e.start(d, *f, std::move(buf), {});
}

struct ecm_fixture {
  explicit ecm_fixture(ecm_model::options o = {}) : b(o), e(b.hc, b.ex) {
    io::result<void> r = std::unexpected(io::error::closed);
    ok = b.run(bring_up(b, d, e, r)) && r.has_value();
    if (!r)
      err = r.error();
  }
  bench b;
  usb::device d;
  ecm e;
  bool ok = false;
  io::error err{};

  // packet contract: converted (decision 0096), failures throw and leases go back; the
  // function's wMaxSegmentSize (1514, find_ecm's limit) has no room for a VLAN tag.
  using device_type = ecm;
  static constexpr bool throws_failures = true;
  static constexpr bool refuses_vlan_tag = true;
  ecm& device() { return e; }
  std::size_t buffers_free() const noexcept { return b.pool.available(); }
  // The function is unplugged: its transfers fail with not_connected from now on.
  void fail_device() { b.hc.detach(); }
  task<void> inject(std::span<const std::byte> f) {
    b.fn.to_host.emplace_back(f.begin(), f.end());
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    for (int i = 0; i < 1000 && b.fn.from_host.empty(); ++i)
      co_await b.ex.sleep_for(time::milliseconds(1));
    if (b.fn.from_host.empty())
      co_return 0;
    auto f = b.fn.from_host.front();
    b.fn.from_host.erase(b.fn.from_host.begin());
    std::memcpy(out.data(), f.data(), f.size());
    co_return f.size();
  }
  lease buffer() { return b.pool.try_acquire(); }
  bool run(task<void> t) { return b.run(std::move(t)); }

  // One receive within `limit`: its completion, or (status empty) what it threw in `thrown`.
  io::completion<std::size_t> receive_now(time::duration limit = time::milliseconds(50)) {
    io::completion<std::size_t> out{std::unexpected(io::error::closed), {}};
    thrown = {};
    REQUIRE(b.run(receive_for(b.ex, e, b.pool.try_acquire(), limit, out, thrown)));
    return out;
  }
  io::testing::caught thrown; // what the last receive_now threw
  static task<void> receive_for(exec::executor& ex, ecm& dev, lease buffer, time::duration limit,
                                io::completion<std::size_t>& out, io::testing::caught& out_caught) {
    io::cancel_source src;
    exec::executor::deadline dl(ex, src, ex.now() + limit);
    co_await io::testing::receive_caught(dev, std::move(buffer), &out, &out_caught, src.token());
    if (out_caught.kind != io::testing::thrown::none)
      out = {std::unexpected(out_caught.code), {}};
  }
  static task<void> idle(exec::executor& ex) { co_await ex.sleep_for(time::milliseconds(20)); }
  testing_bytes frame(std::size_t n, std::uint8_t k) {
    testing_bytes f(n);
    for (std::size_t i = 0; i < n; ++i)
      f[i] = static_cast<std::byte>(k + i);
    return f;
  }
  bool send(std::size_t n, std::uint8_t k) {
    lease l = b.pool.try_acquire();
    auto f = frame(n, k);
    std::memcpy(l.append(static_cast<std::uint32_t>(n)).data(), f.data(), n);
    return e.try_transmit(std::move(l)).has_value();
  }
  void settle() { REQUIRE(b.run(idle(b.ex))); }
};

} // namespace usb_tests
