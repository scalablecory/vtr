// virtio-net driver against the simulated device: initialization and negotiation, the
// packet contract, ring wraparound, out-of-order completion, hostile used entries,
// backpressure and shutdown with buffers in flight.
#include "sim_device.hpp"

#include <vtr/core/endian.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/virtio/net.hpp>

#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

using namespace vtr;
using virtio::testing::host_dma;
using virtio::testing::sim_net_device;
using driver = virtio::net_device<sim_net_device, host_dma>;

namespace {
alignas(64) std::byte dma_memory[driver::memory_needed(256)];

struct fixture {
  using device_type = driver;
  explicit fixture(sim_net_device::options o = sim_net_device::options(), std::uint16_t qsize = 256,
                   virtio::net_config c = {})
      : dev(o) {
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
  // Everything we use, nothing else (bit 15, MRG_RXBUF, is offered and declined).
  CHECK(f.dev.driver_features == (virtio::feature::version_1 | virtio::feature::net_mac |
                                  virtio::feature::net_status | virtio::feature::ring_event_idx |
                                  virtio::feature::net_csum | virtio::feature::net_guest_csum));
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
  // VIRTIO 1.2: a queue size that is not a power of two is rounded down (4.1.4.3.2); a
  // configuration change while the MAC is read makes the driver read it again (2.5.1); an
  // MSI-X vector the device does not take fails initialization (4.1.5.1.2.2).
  sim_net_device::options moving;
  moving.config_changes_once = true;
  fixture m(moving, 200);
  REQUIRE(m.ok);
  CHECK_EQ(m.rx_pool.available(), 160u - 64u); // 128 entries, 64 receive slots
  CHECK_EQ(m.dev.generation_reads, 4u);
  CHECK(m.drv.mac() == io::mac_address{{0x52, 0x54, 0x00, 0x12, 0x34, 0x56}});
  sim_net_device::options few;
  few.msix_vectors = 0;
  fixture v(few);
  CHECK(!v.ok);
  CHECK_EQ(v.rx_pool.available(), 160u);
}

TEST_CASE("virtio: initialization failures release what they took; no MAC feature") {
  // A device without queues, too little memory for a ring, too few receive buffers.
  sim_net_device::options noq;
  noq.queue_max = 0;
  fixture a(noq);
  CHECK(!a.ok);
  CHECK(!a.dev.driver_ok());
  fixture b({}, 1); // a one-entry ring cannot hold a two-descriptor chain
  CHECK(!b.ok);
  {
    sim_net_device dev;
    host_dma dma;
    fixed_buffer_pool<2048, 4> few;
    driver d;
    virtio::net_config c;
    c.queue_size = 64; // 32 receive slots, 4 buffers
    auto r = d.init(dev, dma, dma_memory, few, c);
    CHECK(!r && r.error() == virtio::init_error::no_buffers);
    CHECK_EQ(few.available(), 4u);
  }
  // Without VIRTIO_NET_F_MAC the driver picks a locally administered address (5.1.4.2).
  sim_net_device::options nomac;
  nomac.features &= ~virtio::feature::net_mac;
  fixture m(nomac);
  REQUIRE(m.ok);
  CHECK(m.drv.mac() == io::mac_address{{0x02, 0x76, 0x74, 0x72, 0x00, 0x00}});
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
  // A caller buffer too small to post gets a copy of a frame that fits it.
  std::byte small_storage[80];
  io::completion<std::size_t> got{};
  auto t = [](driver& d, lease l, io::completion<std::size_t>* out) -> task<void> {
    *out = co_await d.receive(std::move(l));
  };
  auto fr = frame(7);
  f.dev.deliver(fr);
  REQUIRE(f.run(t(f.drv, lease::borrow(small_storage), &got)));
  REQUIRE(got.status.has_value());
  CHECK_EQ(*got.status, fr.size());
  CHECK_EQ(f.drv.stats().rx_copied, 1u);
}

TEST_CASE("virtio: a frame larger than a small caller buffer is reported, not truncated") {
  fixture f;
  REQUIRE(f.ok);
  auto fr = frame(9); // 64 bytes
  f.dev.deliver(fr);
  std::byte small_storage[32];
  io::completion<std::size_t> got{};
  auto t = [](driver& d, lease l, io::completion<std::size_t>* out) -> task<void> {
    *out = co_await d.receive(std::move(l));
  };
  REQUIRE(f.run(t(f.drv, lease::borrow(small_storage), &got)));
  REQUIRE(!got.status.has_value());
  CHECK(got.status.error() == io::error::message_too_long);
  CHECK_EQ(got.buffer.size(), 0u); // the caller's buffer comes back unfilled
  CHECK_EQ(f.drv.stats().rx_too_long, 1u);
  CHECK_EQ(f.drv.stats().rx_copied, 0u);
  // The ring slot was reposted: the next frame arrives as usual.
  f.dev.deliver(fr);
  REQUIRE(f.run(t(f.drv, f.pool.try_acquire(), &got)));
  REQUIRE(got.status.has_value());
  CHECK_EQ(*got.status, fr.size());
}

TEST_CASE("virtio: a device that does not reset fails initialization and takes nothing") {
  sim_net_device::options o;
  o.never_resets = true;
  fixture f(o);
  CHECK(!f.ok);
  CHECK_EQ(f.rx_pool.available(), 160u);
  CHECK(!f.dev.driver_ok());
}

TEST_CASE("virtio: a device that does not reset at shutdown is fatal, not a use-after-free") {
  // Its in-flight receive buffers may still be written by the device: releasing them
  // would be a silent memory corruption.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(5);
    fixture f;
    if (!f.ok)
      ::_exit(2);
    f.dev.stuck_reset = true;
    f.drv.shutdown();
    ::_exit(0);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(WIFSIGNALED(status));
  CHECK_EQ(WIFSIGNALED(status) ? WTERMSIG(status) : 0, SIGABRT);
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

namespace {
// An IPv4 frame with a UDP or TCP header whose checksum field holds `partial` (the
// pseudo-header sum, as the stack writes it under offload).
std::vector<std::byte> l4_frame(std::uint8_t proto, std::uint16_t partial, bool fragment = false) {
  const std::size_t l4 = proto == 6 ? 20 : 8, payload = 37;
  std::vector<std::byte> f(14 + 20 + l4 + payload);
  f[12] = std::byte{0x08};
  f[14] = std::byte{0x45};
  store_be16(f.data() + 16, static_cast<std::uint16_t>(20 + l4 + payload));
  if (fragment)
    f[20] = std::byte{0x20}; // MF
  f[23] = std::byte{proto};
  for (std::size_t i = 0; i < payload; ++i)
    f[14 + 20 + l4 + i] = std::byte(static_cast<std::uint8_t>(i * 7));
  store_be16(f.data() + 14 + 20 + (proto == 6 ? 16 : 6), partial);
  return f;
}
// Ones' complement sum of f[from..] folded: 0xffff when a stored checksum is right.
std::uint16_t sum_from(const std::vector<std::byte>& f, std::size_t from, std::uint32_t seed) {
  std::uint32_t s = seed;
  for (std::size_t i = from; i < f.size(); i += 2)
    s += (std::to_integer<std::uint32_t>(f[i]) << 8) |
         (i + 1 < f.size() ? std::to_integer<std::uint32_t>(f[i + 1]) : 0);
  while (s >> 16)
    s = (s & 0xffff) + (s >> 16);
  return static_cast<std::uint16_t>(s);
}
} // namespace

TEST_CASE("virtio: checksum offload marks TCP and UDP frames; the device completes them") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.drv.capabilities().tx_checksum_offload);
  for (std::uint8_t proto : {std::uint8_t{6}, std::uint8_t{17}}) {
    auto fr = l4_frame(proto, 0x1234);
    auto l = f.pool.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(fr.size())).data(), fr.data(), fr.size());
    REQUIRE(f.drv.try_transmit(std::move(l)).has_value());
    REQUIRE(!f.dev.sent.empty());
    auto out = std::move(f.dev.sent.back());
    // A receiver adds the pseudo-header sum (0x1234 here) to the segment: all ones.
    CHECK_EQ(sum_from(out, 34, 0x1234), 0xffffu);
  }
  CHECK_EQ(f.dev.csum_completed, 2u);
  CHECK_EQ(f.drv.stats().tx_csum_offloaded, 2u);
  // Fragments and other protocols are left alone.
  for (auto fr : {l4_frame(17, 0x1234, true), l4_frame(1, 0)}) {
    auto l = f.pool.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(fr.size())).data(), fr.data(), fr.size());
    REQUIRE(f.drv.try_transmit(std::move(l)).has_value());
  }
  CHECK_EQ(f.dev.csum_completed, 2u);
  // Turned off in the config: not negotiated, no capability.
  virtio::net_config off;
  off.checksum_offload = false;
  fixture g({}, 256, off);
  REQUIRE(g.ok);
  CHECK(!g.drv.capabilities().tx_checksum_offload);
  CHECK(!(g.dev.driver_features & virtio::feature::net_csum));
}

TEST_CASE("virtio: the device's checksum verdict on received frames is reported per frame") {
  fixture f;
  REQUIRE(f.ok);
  auto get = [](driver& d, lease l, bool* ok_csum) -> task<void> {
    auto c = co_await d.receive(std::move(l));
    *ok_csum = c.status && d.rx_checksum_ok();
  };
  bool v = false;
  f.dev.rx_flags = virtio::net_hdr::data_valid;
  f.dev.deliver(frame(1));
  REQUIRE(f.run(get(f.drv, f.pool.try_acquire(), &v)));
  CHECK(v);
  f.dev.rx_flags = virtio::net_hdr::needs_csum;
  f.dev.deliver(frame(2));
  REQUIRE(f.run(get(f.drv, f.pool.try_acquire(), &v)));
  CHECK(v);
  f.dev.rx_flags = 0;
  f.dev.deliver(frame(3));
  REQUIRE(f.run(get(f.drv, f.pool.try_acquire(), &v)));
  CHECK(!v);
  CHECK_EQ(f.drv.stats().rx_csum_valid, 1u);
  CHECK_EQ(f.drv.stats().rx_csum_partial, 1u);
}

TEST_CASE("virtio: event indexes suppress notifications and interrupts") {
  // Five frames arrive before the driver looks: one interrupt. Consuming re-arms it.
  fixture f;
  REQUIRE(f.ok);
  for (int i = 0; i < 5; ++i)
    f.dev.deliver(frame(static_cast<std::uint8_t>(i)));
  CHECK_EQ(f.dev.interrupts, 1u);
  auto drain = [](driver& d, buffer_pool& p, int n) -> task<void> {
    for (int i = 0; i < n; ++i)
      (void)co_await d.receive(p.try_acquire());
  };
  REQUIRE(f.run(drain(f.drv, f.pool, 5)));
  f.dev.deliver(frame(9));
  CHECK_EQ(f.dev.interrupts, 2u);
  // Reposting receive buffers does not notify a device that is not short of them.
  const unsigned before = f.dev.notifications;
  REQUIRE(f.run(drain(f.drv, f.pool, 1)));
  CHECK_EQ(f.dev.notifications, before);
  // Without EVENT_IDX every frame interrupts and every repost notifies.
  virtio::net_config plain;
  plain.event_idx = false;
  fixture g({}, 256, plain);
  REQUIRE(g.ok);
  for (int i = 0; i < 5; ++i)
    g.dev.deliver(frame(static_cast<std::uint8_t>(i)));
  CHECK_EQ(g.dev.interrupts, 5u);
  const unsigned gb = g.dev.notifications;
  REQUIRE(g.run(drain(g.drv, g.pool, 5)));
  CHECK_EQ(g.dev.notifications, gb + 5);
  // With EVENT_IDX the whole contract still holds (rings wrap with suppression on).
  bool ok = false;
  sim_net_device::options o;
  fixture h(o, 16);
  REQUIRE(h.run(many(h, 500, &ok)));
  CHECK(ok);
}

namespace {
task<void> receive_into(driver& d, lease l, io::completion<std::size_t>* out) {
  *out = co_await d.receive(std::move(l));
}
} // namespace

TEST_CASE("virtio: a device that needs a reset is stopped and its buffers released") {
  // DEVICE_NEEDS_RESET was never read: the driver kept using a device that had given up,
  // the link stayed up and the posted receive buffers were never returned.
  fixture f;
  REQUIRE(f.ok);
  const std::size_t free_before = f.rx_pool.available(); // the rest are posted to the device
  REQUIRE(free_before < 160u);
  io::completion<std::size_t> got{std::unexpected(io::error::io_failure), {}};
  auto t = receive_into(f.drv, f.pool.try_acquire(), &got);
  t.handle().resume(); // waits: nothing received yet
  CHECK(!got.status && got.status.error() == io::error::io_failure);

  f.dev.enter_needs_reset();
  CHECK(f.drv.link_changed() == std::optional<bool>(false)); // reported as link down
  CHECK(!f.drv.link_up());
  CHECK(!f.drv.ready());
  CHECK_EQ(f.drv.stats().needs_reset, 1u);
  CHECK_EQ(f.drv.stats().link_changes, 1u);
  CHECK(f.dev.resets >= 2u);             // init, then this reset
  CHECK_EQ(f.rx_pool.available(), 160u); // every posted buffer came back
  f.drv.poll();                          // the waiting receive completes
  CHECK(!got.status && got.status.error() == io::error::closed);
  CHECK(!got.buffer.empty()); // with the caller's lease
  CHECK(!f.drv.try_transmit(f.pool.try_acquire()).has_value());
  CHECK(!f.drv.link_changed().has_value()); // stopped: nothing more to report
}

TEST_CASE("virtio: link state comes from the status field when negotiated") {
  fixture f;
  REQUIRE(f.ok);
  CHECK(f.drv.link_up());
  CHECK(!f.drv.link_changed().has_value());
  f.dev.link = false;
  CHECK(f.drv.link_changed() == std::optional<bool>(false));
  CHECK(!f.drv.link_up());
  CHECK(!f.drv.link_changed().has_value());
  f.dev.link = true;
  CHECK(f.drv.link_changed() == std::optional<bool>(true));
  CHECK_EQ(f.drv.stats().link_changes, 2u);
  sim_net_device::options nostatus;
  nostatus.features &= ~virtio::feature::net_status;
  fixture g(nostatus);
  REQUIRE(g.ok);
  g.dev.link = false;
  CHECK(g.drv.link_up()); // no STATUS feature: always up
  CHECK(!g.drv.link_changed().has_value());
}
