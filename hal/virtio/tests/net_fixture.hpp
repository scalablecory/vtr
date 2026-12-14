// The virtio-net driver over the simulated device (sim_device.hpp), as the packet and
// segmentation contracts' fixture: virtio_test.cpp and net_errors_test.cpp share it.
#pragma once

#include "sim_device.hpp"

#include <cstdio>
#include <cstring>
#include <span>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/virtio/net.hpp>

namespace vtr::virtio::testing {

using net_driver = net_device<sim_net_device, host_dma>;

alignas(64) inline std::byte net_dma_memory[net_driver::memory_needed(256)];
// The fixture's receive pool: a 256-entry queue posts 256 buffers with MRG_RXBUF.
inline constexpr std::size_t rx_count = 288;

struct net_fixture {
  using device_type = net_driver;
  // The contract's converted cases (decision 0096): failures throw, leases go back.
  static constexpr bool throws_failures = true;
  explicit net_fixture(sim_net_device::options o = sim_net_device::options(),
                       std::uint16_t qsize = 256, net_config c = {})
      : dev(o) {
    c.queue_size = qsize;
    auto r = drv.init(dev, dma, net_dma_memory, rx_pool, c);
    ok = r.has_value();
  }
  // Every test also checks that the driver kept the device rules the simulated device
  // monitors (VIRTIO 1.2 2.1-2.7, 3.1, 4.1).
  ~net_fixture() {
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  driver broke a device rule: %s\n", v);
    CHECK(dev.violations.empty());
  }
  net_fixture(const net_fixture&) = delete;
  net_fixture& operator=(const net_fixture&) = delete;
  sim_net_device dev;
  host_dma dma;
  fixed_buffer_pool<2048, rx_count> rx_pool;
  fixed_buffer_pool<2048, 64> pool;
  fixed_buffer_pool<4096, 4> large; // the segmentation contract's frames
  net_driver drv;
  bool ok = false;

  net_driver& device() { return drv; }
  lease large_buffer() { return large.try_acquire(); }
  task<void> inject(std::span<const std::byte> f) {
    dev.deliver(f);
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    if (dev.sent.empty())
      co_return 0;
    auto f = std::move(dev.sent.front());
    dev.sent.pop_front();
    std::memcpy(out.data(), f.data(), f.size());
    co_return f.size();
  }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  // The device sets DEVICE_NEEDS_RESET and the composition sees it (link_changed() on its
  // config-change interrupt): the driver resets and stops the device.
  void fail_device() {
    dev.enter_needs_reset();
    (void)drv.link_changed();
  }
  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (int i = 0; i < 100000 && !hook.done; ++i)
      drv.poll();
    return hook.done;
  }
};

// What an operation threw (decision 0096): its kind and code, kind `none` if it returned.
struct caught {
  io::testing::thrown kind = io::testing::thrown::none;
  io::error code{};
  friend bool operator==(const caught&, const caught&) = default;
};
template <class Op>
caught caught_from(Op&& op) {
  try {
    op();
  } catch (const vtr::failure& f) {
    return {io::testing::kind_of(f), f.code()};
  }
  return {};
}
// A receive on `d` into `buffer`: its completion in `out`, or what it threw in `out_caught`.
template <class D>
task<void> receive_caught(D& d, lease buffer, io::completion<std::size_t>* out,
                          caught* out_caught) {
  try {
    *out = co_await d.receive(std::move(buffer));
  } catch (const vtr::failure& f) {
    *out_caught = {io::testing::kind_of(f), f.code()};
  }
}

} // namespace vtr::virtio::testing
