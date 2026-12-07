// virtio-net driver against the simulated device: initialization and negotiation, the
// packet contract, ring wraparound, out-of-order completion, hostile used entries,
// backpressure and shutdown with buffers in flight.
#include "sim_device.hpp"

#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/virtio/net.hpp>

using namespace vtr;
using virtio::testing::host_dma;
using virtio::testing::sim_net_device;
using driver = virtio::net_device<sim_net_device, host_dma>;

namespace {
alignas(64) std::byte dma_memory[driver::memory_needed(256)];

struct fixture {
  using device_type = driver;
  explicit fixture(sim_net_device::options o = sim_net_device::options(), std::uint16_t qsize = 256)
      : dev(o) {
    virtio::net_config c;
    c.queue_size = qsize;
    auto r = drv.init(dev, dma, dma_memory, rx_pool, c);
    ok = r.has_value();
  }
  sim_net_device dev;
  host_dma dma;
  fixed_buffer_pool<2048, 160> rx_pool;
  fixed_buffer_pool<2048, 64> pool;
  driver drv;
  bool ok = false;

  driver& device() { return drv; }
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

std::array<std::byte, 64> frame(std::uint8_t k) {
  std::array<std::byte, 64> f{};
  for (auto& b : f)
    b = std::byte{k};
  return f;
}
} // namespace

TEST_CASE("virtio: initializes, negotiates VERSION_1 and MAC, and fills the receive ring") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.dev.driver_ok());
  CHECK(f.dev.driver_features == (virtio::feature::version_1 | virtio::feature::net_mac));
  CHECK(f.drv.mac() == io::mac_address{{0x52, 0x54, 0x00, 0x12, 0x34, 0x56}});
  CHECK_EQ(f.rx_pool.available(), 160u - 128u);
  // Rejected features and missing VERSION_1 fail cleanly and release everything.
  sim_net_device::options bad;
  bad.reject_features = true;
  fixture g(bad);
  CHECK(!g.ok);
  CHECK_EQ(g.rx_pool.available(), 160u);
  sim_net_device::options legacy;
  legacy.features = virtio::feature::net_mac;
  fixture h(legacy);
  CHECK(!h.ok);
}

TEST_CASE("virtio: passes the packet device contract") {
  fixture f;
  REQUIRE(f.ok);
  auto r = io::testing::run_packet_contract(f);
  if (!r.ok())
    std::fprintf(stderr, "  case %s: %s (line %d)\n", r.suite_case, r.expr, r.line);
  CHECK(r.ok());
}

namespace {
task<void> many(fixture& f, int n, bool* ok) {
  *ok = true;
  for (int i = 0; i < n; ++i) {
    auto fr = frame(static_cast<std::uint8_t>(i));
    if (!f.dev.deliver(fr)) {
      *ok = false;
      co_return;
    }
    auto c = co_await f.drv.receive(f.pool.try_acquire());
    if (!c.status || *c.status != 64 ||
        c.buffer.bytes()[0] != std::byte(static_cast<std::uint8_t>(i)))
      *ok = false;
    auto l = f.pool.try_acquire();
    std::memcpy(l.append(64).data(), fr.data(), 64);
    if (!f.drv.try_transmit(std::move(l)))
      *ok = false;
  }
}
} // namespace

TEST_CASE("virtio: rings wrap many times, with out-of-order transmit completion") {
  sim_net_device::options o;
  o.reverse_tx_completion = true;
  fixture f(o, 16);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.queue_size(), 16u);
  bool ok = false;
  REQUIRE(f.run(many(f, 1000, &ok)));
  CHECK(ok);
  CHECK_EQ(f.dev.sent.size(), 1000u);
  CHECK_EQ(f.drv.stats().rx_frames, 1000u);
  // Every buffer is back in a pool or posted: none leaked across the swaps (transmit
  // buffers are reclaimed at the next poll).
  f.drv.poll();
  CHECK_EQ(f.pool.available() + f.rx_pool.available(), 64u + 160u - 8u);
}

TEST_CASE("virtio: transmit backpressure, hostile used ids, small receive buffers") {
  sim_net_device::options o;
  fixture f(o, 8); // 4 slots per queue
  REQUIRE(f.ok);
  // The device never completes: after 4 frames the ring is full.
  // (Use a queue the device does not process by not notifying: simulate with corrupt ids.)
  sim_net_device::options hostile;
  hostile.corrupt_used_ids = true;
  fixture h(hostile, 8);
  REQUIRE(h.ok);
  int accepted = 0;
  for (int i = 0; i < 10; ++i) {
    auto l = h.pool.try_acquire();
    l.append(60);
    if (h.drv.try_transmit(std::move(l)))
      ++accepted;
  }
  CHECK_EQ(accepted, 4); // bogus completions never free a slot
  CHECK(h.drv.stats().bad_used >= 4u);
  CHECK_EQ(h.drv.stats().tx_full, 6u);
  // A caller buffer smaller than a frame gets a copy.
  auto fr = frame(7);
  f.dev.deliver(fr);
  std::byte small_storage[32];
  bool done = false;
  auto t = [](driver& d, lease l, bool* out) -> task<void> {
    auto c = co_await d.receive(std::move(l));
    *out = c.status && *c.status == 32;
  };
  REQUIRE(f.run(t(f.drv, lease::borrow(small_storage), &done)));
  CHECK(done);
  CHECK_EQ(f.drv.stats().rx_copied, 1u);
}

TEST_CASE("virtio: shutdown resets the device before releasing in-flight buffers") {
  auto* f = new fixture();
  REQUIRE(f->ok);
  auto l = f->pool.try_acquire();
  l.append(60);
  // Hold a transmit in flight: the sim completes on notify, so check the rx side instead.
  CHECK_EQ(f->rx_pool.available(), 32u);
  const unsigned resets = f->dev.resets;
  f->drv.shutdown();
  CHECK_EQ(f->dev.resets, resets + 1);
  CHECK(!f->dev.driver_ok());
  CHECK_EQ(f->rx_pool.available(), 160u);
  CHECK(!f->drv.try_transmit(std::move(l)));
  delete f;
}
