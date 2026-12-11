// virtio-net driver against the simulated device: initialization and negotiation, the
// packet contract, ring wraparound, out-of-order completion, hostile used entries,
// backpressure and shutdown with buffers in flight.
#include "sim_device.hpp"

#include <vtr/core/endian.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/io/testing/segmentation_contract.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/virtio/net.hpp>
#include <vtr/virtio/pci_transport.hpp>

#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

using namespace vtr;
using virtio::testing::host_dma;
using virtio::testing::sim_net_device;
using driver = virtio::net_device<sim_net_device, host_dma>;

namespace {
alignas(64) std::byte dma_memory[driver::memory_needed(256)];
// The fixture's receive pool: a 256-entry queue posts 256 buffers with MRG_RXBUF.
constexpr std::size_t rx_count = 288;

struct fixture {
  using device_type = driver;
  explicit fixture(sim_net_device::options o = sim_net_device::options(), std::uint16_t qsize = 256,
                   virtio::net_config c = {})
      : dev(o) {
    c.queue_size = qsize;
    auto r = drv.init(dev, dma, dma_memory, rx_pool, c);
    ok = r.has_value();
  }
  // Every test also checks that the driver kept the device rules the simulated device
  // monitors (VIRTIO 1.2 2.1-2.7, 3.1, 4.1).
  ~fixture() {
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  driver broke a device rule: %s\n", v);
    CHECK(dev.violations.empty());
  }
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;
  sim_net_device dev;
  host_dma dma;
  fixed_buffer_pool<2048, rx_count> rx_pool;
  fixed_buffer_pool<2048, 64> pool;
  fixed_buffer_pool<4096, 4> large; // the segmentation contract's frames
  driver drv;
  bool ok = false;

  driver& device() { return drv; }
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
  // Everything we use, nothing else.
  CHECK(f.dev.driver_features == (virtio::feature::version_1 | virtio::feature::net_mac |
                                  virtio::feature::net_status | virtio::feature::ring_event_idx |
                                  virtio::feature::net_csum | virtio::feature::net_guest_csum |
                                  virtio::feature::net_mrg_rxbuf | virtio::feature::indirect_desc |
                                  virtio::feature::net_host_tso4 | virtio::feature::net_host_tso6));
  CHECK(f.drv.mac() == io::mac_address{{0x52, 0x54, 0x00, 0x12, 0x34, 0x56}});
  CHECK_EQ(f.rx_pool.available(), rx_count - 256u); // one buffer per descriptor
  // Rejected features and missing VERSION_1 fail cleanly and release everything.
  sim_net_device::options bad;
  bad.reject_features = true;
  fixture g(bad);
  CHECK(!g.ok);
  CHECK_EQ(g.rx_pool.available(), rx_count);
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
  CHECK_EQ(m.rx_pool.available(), rx_count - 128u); // 128 entries, 128 receive buffers
  CHECK_EQ(m.dev.generation_reads, 4u);
  CHECK(m.drv.mac() == io::mac_address{{0x52, 0x54, 0x00, 0x12, 0x34, 0x56}});
  sim_net_device::options few;
  few.msix_vectors = 0;
  fixture v(few);
  CHECK(!v.ok);
  CHECK_EQ(v.rx_pool.available(), rx_count);
}

TEST_CASE("virtio: a configuration generation that never settles fails init, bounded") {
  // A wait on a device register has a bound: before, the MAC was read until the
  // generation held still, forever if it never did.
  sim_net_device::options unstable;
  unstable.config_never_settles = true;
  fixture u(unstable);
  CHECK(!u.ok);
  CHECK_EQ(u.dev.generation_reads, 2u * virtio::config_read_attempts);
  CHECK_EQ(u.rx_pool.available(), rx_count); // nothing posted, nothing kept
}

TEST_CASE("virtio: a device without queues fails initialization, never DRIVER_OK") {
  sim_net_device::options noq;
  noq.queue_max = 0;
  fixture a(noq);
  CHECK(!a.ok);
  CHECK(!a.dev.driver_ok());
}

TEST_CASE("virtio: a ring too small for a two-descriptor chain fails initialization") {
  fixture b({}, 1);
  CHECK(!b.ok);
  CHECK(!b.dev.driver_ok());
}

TEST_CASE("virtio: initialization without enough receive buffers releases what it took") {
  sim_net_device dev;
  host_dma dma;
  fixed_buffer_pool<2048, 4> few;
  driver d;
  virtio::net_config c;
  c.queue_size = 64; // 64 receive slots, 4 buffers
  auto r = d.init(dev, dma, dma_memory, few, c);
  CHECK(!r && r.error() == virtio::init_error::no_buffers);
  CHECK_EQ(few.available(), 4u);
  CHECK(!dev.driver_ok());
}

TEST_CASE("virtio: without the MAC feature the driver uses a local address (VIRTIO 1.2 5.1.4.2)") {
  sim_net_device::options nomac;
  nomac.features &= ~virtio::feature::net_mac;
  fixture m(nomac);
  REQUIRE(m.ok);
  CHECK(m.drv.mac() == io::mac_address{{0x02, 0x76, 0x74, 0x72, 0x00, 0x00}});
  CHECK(!m.drv.mac().is_multicast());
}

namespace {
bool contract_case(const char* name, virtio::net_config c = {}) {
  fixture f({}, 256, c);
  if (!f.ok)
    return false;
  auto r = io::testing::run_packet_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  case %s: %s (line %d)\n", r.suite_case, r.expr, r.line);
  return r.ok();
}
} // namespace

// The shared packet contract, one test case per contract case.
TEST_CASE("virtio: contract: a unicast address and an MTU of at least 1500") {
  CHECK(contract_case("identity"));
}
TEST_CASE("virtio: contract: transmitted frames reach the device unchanged") {
  CHECK(contract_case("transmit"));
}
TEST_CASE("virtio: contract: frames from the device are received unchanged") {
  CHECK(contract_case("receive"));
}
TEST_CASE("virtio: contract: a canceled receive returns its buffer; receiving goes on") {
  CHECK(contract_case("cancel_receive"));
}

// The shared segmentation contract (review P9R-3): the device model cuts what the driver
// describes (HOST_TSO4/6), as the Linux TAP's kernel and the simulator's offload port do.
namespace {
bool segmentation_case(const char* name) {
  fixture f;
  if (!f.ok)
    return false;
  auto r = io::testing::run_segmentation_case(f, name);
  if (!r.ok())
    std::fprintf(stderr, "  case %s: %s (line %d)\n", r.suite_case, r.expr, r.line);
  // Each sending case went through the device's segmentation; CWR the driver refuses.
  const std::string_view n = name;
  const unsigned want = n == "tso_capabilities" || n == "segmented_cwr" ? 0 : 1;
  return r.ok() && f.dev.gso_frames == want;
}
} // namespace

TEST_CASE("virtio: segmentation contract: every case") {
  for (const char* name : io::testing::segmentation_case_names) {
    const bool ok = segmentation_case(name);
    if (!ok)
      std::fprintf(stderr, "  segmentation case %s failed\n", name);
    CHECK(ok);
  }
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
  CHECK_EQ(f.pool.available() + f.rx_pool.available(), 64u + rx_count - 16u);
  // With MSI-X vectors (the device takes four), the ISR is never read (VIRTIO 1.2 4.1.4.5.2).
  CHECK_EQ(f.dev.isr_reads, 0u);
}

TEST_CASE("virtio: each DMA mapping ends when the device gives its buffer back") {
  // Phase 7 review: mappings were made per transfer and never ended, so an IOMMU or
  // bounce-buffer mapper leaked one per frame.
  fixture f({}, 16);
  REQUIRE(f.ok);
  const long posted = f.dma.live; // the receive ring's buffers
  CHECK(posted > 0);
  bool ok = false;
  REQUIRE(f.run(many(f, 200, &ok)));
  CHECK(ok);
  f.drv.poll();                 // transmit buffers come back
  CHECK_EQ(f.dma.live, posted); // only what the device holds now: the reposted ring
  CHECK_EQ(f.dma.live_static, 1);
  f.drv.shutdown();
  CHECK_EQ(f.dma.live, 0);
  CHECK_EQ(f.dma.live_static, 0); // the rings' mapping ends after the reset
  CHECK_EQ(f.dma.mismatched, 0);  // every unmap matched its map's direction
}

TEST_CASE("virtio: a send the DMA domain cannot map is refused and counted; the slot stays "
          "free") {
  fixture f({}, 16);
  REQUIRE(f.ok);
  f.dma.capacity = f.dma.live; // every mapping in use: the domain is exhausted
  const auto fr = frame(7);
  lease l = f.buffer();
  std::memcpy(l.append(fr.size()).data(), fr.data(), fr.size());
  CHECK(f.drv.try_transmit(std::move(l)).error() == io::error::no_buffer_space);
  CHECK_EQ(f.drv.stats().dma_map_failures, 1u);
  CHECK_EQ(f.drv.stats().tx_frames, 0u);
  CHECK(f.dev.sent.empty());
  CHECK_EQ(f.pool.available(), 64u); // the refused lease went back to its pool
  // Mappings again: the next send uses the same, still free, slot and gets out.
  f.dma.capacity = -1;
  for (int i = 0; i < 16; ++i) { // 16 slots (indirect chains): all of them still free
    lease m = f.buffer();
    std::memcpy(m.append(fr.size()).data(), fr.data(), fr.size());
    CHECK(f.drv.try_transmit(std::move(m)).has_value());
  }
  CHECK_EQ(f.dev.sent.size(), 16u);
  f.drv.shutdown();
  CHECK_EQ(f.dma.live, 0);
  CHECK_EQ(f.dma.mismatched, 0);
}

namespace {
task<void> receive_into(driver& d, lease l, io::completion<std::size_t>* out) {
  *out = co_await d.receive(std::move(l));
}
} // namespace

TEST_CASE("virtio: a receive buffer the domain cannot map waits unposted until a later poll") {
  for (const bool mergeable : {true, false}) {
    virtio::net_config c;
    c.mergeable_rx = mergeable;
    fixture f({}, 4, c);
    REQUIRE(f.ok);
    const long slots = mergeable ? 4 : 2; // receive buffers posted
    REQUIRE(f.dma.live == slots);
    f.dma.capacity = slots - 1; // after the next unmap, none is left
    const auto fr = frame(3);
    REQUIRE(f.dev.deliver(fr));
    io::completion<std::size_t> got{std::unexpected(io::error::closed), {}};
    REQUIRE(f.run(receive_into(f.drv, f.pool.try_acquire(), &got)));
    CHECK(got.status.has_value()); // the frame arrived; its replacement could not be posted
    CHECK_EQ(f.drv.stats().dma_map_failures, 1u);
    CHECK_EQ(f.dma.live, slots - 1);
    // The device's other buffers take a frame each, and with no mapping at all their
    // replacements are parked too, so the next frame finds none.
    f.dma.capacity = 0;
    for (long k = 1; k < slots; ++k) {
      REQUIRE(f.dev.deliver(fr));
      REQUIRE(f.run(receive_into(f.drv, f.pool.try_acquire(), &got)));
      CHECK(got.status.has_value());
    }
    CHECK_EQ(f.drv.stats().dma_map_failures, static_cast<std::uint64_t>(slots));
    CHECK_EQ(f.dma.live, 0);
    CHECK(!f.dev.deliver(fr));
    // Each poll tries the parked buffers; while the domain refuses, they stay parked and
    // the poll stops at the first refusal (bounded work, no loop).
    f.drv.poll();
    CHECK_EQ(f.drv.stats().dma_map_failures, static_cast<std::uint64_t>(slots) + 1);
    // Mappings again: the next poll posts them all and tells the device, and frames land.
    f.dma.capacity = -1;
    CHECK(f.drv.poll());
    CHECK_EQ(f.dma.live, slots);
    CHECK(f.dev.deliver(fr));
    f.drv.shutdown();
    CHECK_EQ(f.dma.live, 0);
    CHECK_EQ(f.dma.mismatched, 0);
    // Only the frame `got` still holds is out of its pool.
    CHECK_EQ(f.rx_pool.available() + f.pool.available(), rx_count + 64u - 1u);
  }
}

TEST_CASE("virtio: init fails with no_memory when the device cannot reach the ring memory") {
  sim_net_device dev;
  host_dma dma;
  dma.refuse_static = true;
  fixed_buffer_pool<2048, 160> rx;
  driver d;
  CHECK(d.init(dev, dma, dma_memory, rx, {}).error() == virtio::init_error::no_memory);
  CHECK(!d.memory_mapped());
  CHECK_EQ(dma.live, 0);
  CHECK_EQ(rx.available(), 160u); // nothing posted
  CHECK(dev.violations.empty());
}

TEST_CASE("virtio: transmit backpressure, hostile used ids, small receive buffers") {
  {
    // The device never completes: after 8 frames (one indirect descriptor each) the ring
    // is full. (Use a queue the device does not process by not notifying: simulate with
    // corrupt ids.)
    sim_net_device::options hostile;
    hostile.corrupt_used_ids = true;
    fixture h(hostile, 8); // 8 descriptors per queue
    REQUIRE(h.ok);
    int accepted = 0;
    for (int i = 0; i < 10; ++i) {
      auto l = h.pool.try_acquire();
      l.append(60);
      if (h.drv.try_transmit(std::move(l)))
        ++accepted;
    }
    CHECK_EQ(accepted, 8); // bogus completions never free a slot
    CHECK(h.drv.stats().bad_used >= 8u);
    CHECK_EQ(h.drv.stats().tx_full, 2u);
  }
  // (Fixtures share the ring memory: one at a time.)
  fixture f({}, 8);
  REQUIRE(f.ok);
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
  CHECK_EQ(f.rx_pool.available(), rx_count);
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
      vtr::testing::exit_child(2);
    f.dev.stuck_reset = true;
    f.drv.shutdown();
    vtr::testing::exit_child(0);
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
  CHECK_EQ(f->rx_pool.available(), rx_count);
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

TEST_CASE("virtio: a device that needs a reset is stopped and its buffers released") {
  // DEVICE_NEEDS_RESET was never read: the driver kept using a device that had given up,
  // the link stayed up and the posted receive buffers were never returned.
  fixture f;
  REQUIRE(f.ok);
  const std::size_t free_before = f.rx_pool.available(); // the rest are posted to the device
  REQUIRE(free_before < rx_count);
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
  CHECK(f.dev.resets >= 2u);                 // init, then this reset
  CHECK_EQ(f.rx_pool.available(), rx_count); // every posted buffer came back
  f.drv.poll();                              // the waiting receive completes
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

// --- mergeable receive buffers and indirect descriptors (phase 9) --------------------------
namespace {
std::vector<std::byte> patterned(std::size_t n, std::size_t seed) {
  std::vector<std::byte> v(n);
  for (std::size_t i = 0; i < n; ++i)
    v[i] = std::byte(static_cast<std::uint8_t>(i * 7 + seed));
  return v;
}
} // namespace

TEST_CASE("virtio: MRG_RXBUF doubles the receive buffers, INDIRECT_DESC the frames in flight") {
  for (const bool mergeable : {true, false})
    for (const bool indirect : {true, false}) {
      virtio::net_config c;
      c.mergeable_rx = mergeable;
      c.indirect_desc = indirect;
      fixture f({}, 16, c);
      REQUIRE(f.ok);
      CHECK_EQ((f.dev.driver_features & virtio::feature::net_mrg_rxbuf) != 0, mergeable);
      CHECK_EQ((f.dev.driver_features & virtio::feature::indirect_desc) != 0, indirect);
      const std::size_t rx_buffers = mergeable ? 16 : 8, tx_frames = indirect ? 16 : 8;
      CHECK_EQ(rx_count - f.rx_pool.available(), rx_buffers);
      CHECK_EQ(f.drv.rx_buffer_bytes(), mergeable ? 1526u : 1514u);
      // The device fills every posted buffer, one frame each, and then has none.
      std::size_t landed = 0;
      while (landed < 64 && f.dev.deliver(frame(static_cast<std::uint8_t>(landed))))
        ++landed;
      CHECK_EQ(landed, rx_buffers);
      // A device that holds its transmit queue: frames stay in flight until the ring is full.
      f.dev.hold_tx = true;
      std::size_t accepted = 0;
      for (int i = 0; i < 64; ++i) {
        lease l = f.buffer();
        const auto fr = frame(static_cast<std::uint8_t>(100 + i));
        std::memcpy(l.append(64).data(), fr.data(), 64);
        if (!f.drv.try_transmit(std::move(l)))
          break;
        ++accepted;
      }
      CHECK_EQ(accepted, tx_frames);
      CHECK_EQ(f.drv.stats().tx_full, 1u);
      f.dev.release_tx();
      REQUIRE(f.dev.sent.size() == tx_frames);
      CHECK_EQ(std::size_t{f.dev.indirect_sent}, indirect ? tx_frames : 0);
      for (std::size_t i = 0; i < tx_frames; ++i) {
        CHECK_EQ(f.dev.sent[i].size(), 64u);
        CHECK(f.dev.sent[i][0] == std::byte(static_cast<std::uint8_t>(100 + i)));
      }
      // Each frame comes out alone, zero-copy: a ring buffer whose active region is the
      // frame (after the header the device wrote into it, with MRG_RXBUF).
      for (std::size_t i = 0; i < landed; ++i) {
        io::completion<std::size_t> got{};
        REQUIRE(f.run(receive_into(f.drv, f.pool.try_acquire(), &got)));
        REQUIRE(got.status.has_value());
        CHECK_EQ(*got.status, 64u);
        CHECK_EQ(got.buffer.size(), 64u);
        CHECK_EQ(got.buffer.offset(), mergeable ? 12u : 0u);
        CHECK(std::memcmp(got.buffer.bytes().data(), frame(static_cast<std::uint8_t>(i)).data(),
                          64) == 0);
      }
      CHECK_EQ(f.drv.stats().rx_copied, 0u);
      f.drv.poll(); // reclaims the transmits
      CHECK_EQ(f.pool.available() + f.rx_pool.available(), 64u + rx_count - rx_buffers);
      // The rings wrap with the feature on or off, and nothing leaks.
      bool ok = false;
      REQUIRE(f.run(many(f, 300, &ok)));
      CHECK(ok);
      f.drv.poll();
      CHECK_EQ(f.pool.available() + f.rx_pool.available(), 64u + rx_count - rx_buffers);
      CHECK_EQ(f.dma.mismatched, 0);
    }
}

TEST_CASE("virtio: contract: the two-descriptor chains, MRG_RXBUF and INDIRECT_DESC off") {
  virtio::net_config c;
  c.mergeable_rx = false;
  c.indirect_desc = false;
  for (const char* name : {"identity", "transmit", "receive", "cancel_receive"})
    CHECK(contract_case(name, c));
}

TEST_CASE("virtio: mergeable receive buffers hold the header too") {
  // Posted buffers need 1526 bytes with MRG_RXBUF (1514 without); a caller's buffer
  // smaller than that is copied into rather than posted.
  {
    sim_net_device dev;
    host_dma dma;
    fixed_buffer_pool<1520, 32> small;
    driver d;
    virtio::net_config c;
    c.queue_size = 16;
    CHECK(d.init(dev, dma, dma_memory, small, c).error() == virtio::init_error::no_buffers);
    CHECK_EQ(small.available(), 32u);
    c.mergeable_rx = false;
    CHECK(d.init(dev, dma, dma_memory, small, c).has_value());
    CHECK_EQ(small.available(), 32u - 8u);
    d.shutdown();
    CHECK(dev.violations.empty());
  }
  fixture f({}, 16);
  REQUIRE(f.ok);
  static std::byte storage[1520];
  REQUIRE(f.dev.deliver(frame(4)));
  io::completion<std::size_t> got{};
  REQUIRE(f.run(receive_into(f.drv, lease::borrow(storage), &got)));
  REQUIRE(got.status.has_value());
  CHECK_EQ(*got.status, 64u);
  CHECK(got.buffer.storage() == storage); // the caller's buffer, filled by copying
  CHECK_EQ(f.drv.stats().rx_copied, 1u);
}

TEST_CASE("virtio: a frame over two or three mergeable buffers is gathered; every one reposted") {
  fixture f({}, 16);
  REQUIRE(f.ok);
  const long posted = f.dma.live;
  REQUIRE(posted == 16);
  // At most 1000, then 600, bytes per buffer: 1526 bytes take two, then three.
  for (const std::size_t limit : {std::size_t{1000}, std::size_t{600}}) {
    f.dev.rx_buffer_limit = limit;
    f.dev.rx_flags = virtio::net_hdr::data_valid;
    const auto fr = patterned(1514, limit);
    REQUIRE(f.dev.deliver(fr));
    io::completion<std::size_t> got{};
    REQUIRE(f.run(receive_into(f.drv, f.pool.try_acquire(), &got)));
    REQUIRE(got.status.has_value());
    CHECK_EQ(*got.status, 1514u);
    CHECK_EQ(got.buffer.size(), 1514u);
    CHECK(std::memcmp(got.buffer.bytes().data(), fr.data(), fr.size()) == 0);
    CHECK(f.drv.rx_checksum_ok());                   // the first buffer's header
    CHECK_EQ(f.dma.live, posted);                    // every buffer it used went back
    CHECK_EQ(f.rx_pool.available(), rx_count - 16u); // none left the ring
  }
  CHECK_EQ(f.drv.stats().rx_merged, 2u);
  CHECK_EQ(f.drv.stats().rx_frames, 2u);
  CHECK_EQ(f.drv.stats().bad_used, 0u);
  // The ring is whole: frames in one buffer each wrap it several times.
  f.dev.rx_buffer_limit = 0;
  f.dev.rx_flags = 0;
  bool ok = false;
  REQUIRE(f.run(many(f, 40, &ok)));
  CHECK(ok);
  f.drv.poll(); // the last transmit comes back
  // A merged frame larger than the caller's buffer is dropped and reported, not cut short,
  // and its buffers are posted again.
  f.dev.rx_buffer_limit = 1000;
  REQUIRE(f.dev.deliver(patterned(1514, 3)));
  static std::byte small[1200];
  io::completion<std::size_t> got{};
  REQUIRE(f.run(receive_into(f.drv, lease::borrow(small), &got)));
  CHECK(!got.status && got.status.error() == io::error::message_too_long);
  CHECK_EQ(got.buffer.size(), 0u);
  CHECK_EQ(f.drv.stats().rx_too_long, 1u);
  CHECK_EQ(f.dma.live, posted);
  f.drv.poll();
  f.drv.shutdown();
  CHECK_EQ(f.rx_pool.available() + f.pool.available(), rx_count + 64u);
  CHECK_EQ(f.dma.live, 0);
  CHECK_EQ(f.dma.mismatched, 0);
}

namespace {
// The next receive finds only a packet the driver must drop: it completes with io_failure
// (nothing left to deliver), and every buffer is back with the device.
void receive_dropped(fixture& f, std::uint64_t bad_used, std::uint64_t rx_short = 0) {
  io::completion<std::size_t> got{};
  CHECK(f.run(receive_into(f.drv, f.pool.try_acquire(), &got)));
  CHECK(!got.status && got.status.error() == io::error::io_failure);
  CHECK_EQ(f.drv.stats().bad_used, bad_used);
  CHECK_EQ(f.drv.stats().rx_short, rx_short);
  CHECK_EQ(f.drv.stats().rx_frames, 0u);
  CHECK_EQ(f.dma.live, 16);
  CHECK_EQ(f.rx_pool.available(), rx_count - 16u);
  CHECK_EQ(f.dma.mismatched, 0);
}
} // namespace

TEST_CASE("virtio: a num_buffers of 0, or past the used entries, is counted and dropped") {
  fixture f({}, 16);
  REQUIRE(f.ok);
  f.dev.force_num_buffers = 0; // names no buffer at all
  REQUIRE(f.dev.deliver(frame(1)));
  receive_dropped(f, 1);
  f.dev.force_num_buffers = 3; // one buffer used, three claimed
  REQUIRE(f.dev.deliver(frame(2)));
  receive_dropped(f, 2);
  f.dev.rx_buffer_limit = 1000; // two used, three claimed: both are dropped, and neither
  REQUIRE(f.dev.deliver(patterned(1514, 1))); // is read as a packet of its own
  receive_dropped(f, 3);
  // Claimed by a packet that says it has more: the next packet goes with it, as one.
  f.dev.rx_buffer_limit = 0;
  REQUIRE(f.dev.deliver(frame(3)));
  f.dev.force_num_buffers = -1;
  REQUIRE(f.dev.deliver(frame(4)));
  receive_dropped(f, 4);
  // A part naming no buffer in flight: counted, and the packet dropped.
  f.dev.force_num_buffers = 2;
  REQUIRE(f.dev.deliver(frame(5)));
  f.dev.inject_used(0, 0xffff, 100);
  receive_dropped(f, 5);
  // Frames the device describes truthfully arrive again.
  f.dev.force_num_buffers = -1;
  REQUIRE(f.dev.deliver(frame(6)));
  io::completion<std::size_t> got{};
  REQUIRE(f.run(receive_into(f.drv, f.pool.try_acquire(), &got)));
  REQUIRE(got.status.has_value());
  CHECK(got.buffer.bytes()[0] == std::byte{6});
}

TEST_CASE("virtio: a used index skewed past the ring counts a queue's worth at most") {
  // The packet claims 40 buffers and the device's index says 100 entries follow: at most
  // a queue's worth (16) is believed, so the claim is still too large and it is dropped.
  fixture f({}, 16);
  REQUIRE(f.ok);
  f.dev.force_num_buffers = 40;
  REQUIRE(f.dev.deliver(frame(1)));
  f.dev.skew_used(0, 100);
  io::completion<std::size_t> got{};
  REQUIRE(f.run(receive_into(f.drv, f.pool.try_acquire(), &got)));
  CHECK(!got.status.has_value());
  CHECK_EQ(f.drv.stats().rx_frames, 0u);
  CHECK(f.drv.stats().bad_used >= 1u);
  CHECK_EQ(f.dma.live, 16);
  CHECK_EQ(f.dma.mismatched, 0);
}

TEST_CASE("virtio: a used id inside a two-descriptor chain, not its head, is refused") {
  virtio::net_config c;
  c.mergeable_rx = false;
  c.indirect_desc = false;
  fixture f({}, 16, c);
  REQUIRE(f.ok);
  f.dev.hold_tx = true;
  lease l = f.buffer();
  l.append(60);
  REQUIRE(f.drv.try_transmit(std::move(l)).has_value());
  const std::size_t free_tx = f.pool.available();
  // Every odd id is the second descriptor of some chain (frame or receive buffer).
  for (std::uint16_t id = 1; id < 16; id += 2) {
    f.dev.inject_used(1, id, 0);
    f.dev.inject_used(0, id, 76);
  }
  f.drv.poll();
  CHECK_EQ(f.drv.stats().bad_used, 8u);  // the transmit side; the receive side is not read
  CHECK_EQ(f.pool.available(), free_tx); // the frame is still the device's
  io::completion<std::size_t> got{};
  REQUIRE(f.run(receive_into(f.drv, f.pool.try_acquire(), &got)));
  CHECK(!got.status.has_value());
  CHECK_EQ(f.drv.stats().bad_used, 16u);
  CHECK_EQ(f.drv.stats().rx_frames, 0u);
  CHECK_EQ(f.dma.live, 8 + 1); // the receive buffers and the frame in flight
  f.dev.release_tx();
}

TEST_CASE("virtio: the rings, headers and indirect tables fit in memory_needed") {
  // Everything past memory_needed(16) is left alone, with every transmit slot in flight.
  std::memset(dma_memory, 0xab, sizeof dma_memory);
  {
    fixture f({}, 16);
    REQUIRE(f.ok);
    f.dev.hold_tx = true;
    for (int i = 0; i < 16; ++i) {
      lease l = f.buffer();
      l.append(60);
      REQUIRE(f.drv.try_transmit(std::move(l)).has_value());
    }
    f.dev.release_tx();
    CHECK_EQ(f.dev.sent.size(), 16u);
    CHECK_EQ(f.dev.indirect_sent, 16u);
  }
  bool untouched = true;
  for (std::size_t i = driver::memory_needed(16); i < sizeof dma_memory; ++i)
    untouched = untouched && dma_memory[i] == std::byte{0xab};
  CHECK(untouched);
}

TEST_CASE("virtio: a mergeable part longer than its buffer drops the packet, never overreads") {
  fixture f({}, 16);
  REQUIRE(f.ok);
  f.dev.force_num_buffers = 2;
  REQUIRE(f.dev.deliver(frame(1)));
  // The second part names a posted buffer (slot 5) with more bytes than it holds. The
  // device then has slot 5 twice in its ring, so this fixture delivers nothing more.
  f.dev.inject_used(0, 5, 5000);
  receive_dropped(f, 0, 1);
  // A first buffer shorter than the header, or longer than the buffer, likewise.
  f.dev.inject_used(0, 6, 11);
  receive_dropped(f, 0, 2);
  f.dev.inject_used(0, 7, 2049);
  receive_dropped(f, 0, 3);
}

// Review P9D-6: a mergeable packet whose first entry is refused leaves its other parts
// in the used ring; read as packets, their frame bytes would be taken as headers.
TEST_CASE("virtio: a mergeable packet whose first entry is refused drops its parts too") {
  fixture f({}, 16);
  REQUIRE(f.ok);
  // 1514 bytes over three buffers of 600 (header included). Parts two and three each read,
  // as a header, num_buffers 1 and flags DATA_VALID: as packets of their own they would
  // be delivered, checksum vouched for.
  f.dev.rx_buffer_limit = 600;
  auto fr = patterned(1514, 9);
  for (const std::size_t part : {std::size_t{600}, std::size_t{1200}}) {
    const std::size_t at = part - virtio::net_hdr_size; // the part's first byte, in the frame
    fr[at + virtio::net_hdr::flags] = std::byte{virtio::net_hdr::data_valid};
    fr[at + virtio::net_hdr::num_buffers] = std::byte{1};
    fr[at + virtio::net_hdr::num_buffers + 1] = std::byte{0};
  }
  f.dev.overlong_first_len = true; // the first entry's length is past its buffer
  REQUIRE(f.dev.deliver(fr));
  receive_dropped(f, 0, 1);
  CHECK_EQ(f.drv.stats().rx_discarded, 2u);
  // The same with a first entry whose id names no buffer (that buffer stays the device's).
  f.dev.bad_first_id = true;
  REQUIRE(f.dev.deliver(fr));
  receive_dropped(f, 1, 1);
  CHECK_EQ(f.drv.stats().rx_discarded, 4u);
  // The next packet is read from its own first buffer.
  REQUIRE(f.dev.deliver(fr));
  io::completion<std::size_t> got{};
  REQUIRE(f.run(receive_into(f.drv, f.pool.try_acquire(), &got)));
  REQUIRE(got.status.has_value());
  CHECK_EQ(*got.status, 1514u);
  CHECK(std::memcmp(got.buffer.bytes().data(), fr.data(), fr.size()) == 0);
}

namespace {
bool flagged(const sim_net_device& d, const char* what) {
  for (const char* v : d.violations)
    if (std::strstr(v, what))
      return true;
  return false;
}
} // namespace

TEST_CASE("virtio: the simulated device catches a driver that breaks the device rules") {
  // The monitor every fixture checks: each rule, broken on purpose, is reported.
  using namespace virtio;
  sim_net_device d;
  d.set_status(status::driver); // without ACKNOWLEDGE
  CHECK(flagged(d, "out of order"));
  d.notify(1);
  CHECK(flagged(d, "before DRIVER_OK"));
  alignas(16) static std::byte raw[256];
  (void)d.setup_queue(1, 6, host_dma::address_of(raw + 1), host_dma::address_of(raw + 129),
                      host_dma::address_of(raw + 194), no_vector);
  CHECK(flagged(d, "power of two"));
  CHECK(flagged(d, "misaligned"));
  d.set_driver_features(1ull << 62);
  CHECK(flagged(d, "did not offer"));
  d.set_status(status::acknowledge); // DRIVER cleared
  CHECK(flagged(d, "was cleared"));
  d.set_status(status::acknowledge | status::failed);
  d.set_status(status::acknowledge | status::failed | status::driver);
  CHECK(flagged(d, "after FAILED"));

  // A live receive queue fed bad chains and a backward available index.
  sim_net_device e;
  alignas(16) static desc table[4];
  alignas(4) static std::uint16_t avail[2 + 4 + 1], used[2 + 4 * 4 + 1];
  alignas(8) static std::byte buf[128];
  REQUIRE(e.setup_queue(0, 4, host_dma::address_of(table), host_dma::address_of(avail),
                        host_dma::address_of(used), no_vector));
  e.enable_queue(0);
  e.set_status(status::acknowledge);
  e.set_status(status::acknowledge | status::driver);
  e.set_driver_features(feature::version_1);
  e.set_status(status::acknowledge | status::driver | status::features_ok);
  e.set_driver_features(feature::version_1);
  CHECK(flagged(e, "after FEATURES_OK"));
  e.set_status(status::acknowledge | status::driver | status::features_ok | status::driver_ok);
  const std::byte frame64[64]{};
  table[0] = {host_dma::address_of(buf).value, 64, desc_write | desc_next, 1};
  table[1] = {host_dma::address_of(buf + 64).value, 64, 0, 0};
  avail[2] = 0;
  avail[1] = 1;
  (void)e.deliver(frame64);
  CHECK(flagged(e, "readable descriptor after a writable"));
  table[2] = {host_dma::address_of(buf).value, 128, desc_write | 4, 0};
  avail[3] = 2;
  avail[1] = 2;
  (void)e.deliver(frame64);
  CHECK(flagged(e, "INDIRECT"));
  table[3] = {host_dma::address_of(buf).value, 128, desc_write | desc_next, 3}; // loops
  avail[4] = 3;
  avail[1] = 3;
  (void)e.deliver(frame64);
  CHECK(flagged(e, "loops"));
  avail[1] = 1; // moved back
  (void)e.deliver(frame64);
  CHECK(flagged(e, "moved back"));

  // With VIRTIO_F_INDIRECT_DESC: tables are followed, and their rules checked (2.7.5.3.1).
  sim_net_device g;
  alignas(16) static desc gtable[8];
  alignas(16) static desc itable[2];
  alignas(4) static std::uint16_t gavail[2 + 8 + 1], gused[2 + 4 * 8 + 1];
  REQUIRE(g.setup_queue(0, 8, host_dma::address_of(gtable), host_dma::address_of(gavail),
                        host_dma::address_of(gused), no_vector));
  g.enable_queue(0);
  g.set_status(status::acknowledge);
  g.set_status(status::acknowledge | status::driver);
  g.set_driver_features(feature::version_1 | feature::indirect_desc);
  g.set_status(status::acknowledge | status::driver | status::features_ok);
  g.set_status(status::acknowledge | status::driver | status::features_ok | status::driver_ok);
  std::memset(buf, 0, sizeof buf);
  std::byte frame16[16];
  std::memset(frame16, 0x5a, sizeof frame16);
  itable[0] = {host_dma::address_of(buf).value, 12, desc_write | desc_next, 1};
  itable[1] = {host_dma::address_of(buf + 12).value, 100, desc_write, 0};
  gtable[0] = {host_dma::address_of(itable).value, 32, desc_indirect, 0};
  gavail[2] = 0;
  gavail[1] = 1;
  CHECK(g.deliver(frame16)); // through the table: header, then the frame
  CHECK(buf[12] == std::byte{0x5a} && buf[27] == std::byte{0x5a} && buf[28] == std::byte{0});
  CHECK(g.violations.empty());
  gtable[1] = {host_dma::address_of(itable).value, 24, desc_indirect, 0};
  gavail[3] = 1;
  gavail[1] = 2;
  CHECK(!g.deliver(frame16));
  CHECK(flagged(g, "multiple of 16"));
  gtable[2] = {host_dma::address_of(itable).value, 32, desc_indirect | desc_next, 3};
  gavail[4] = 2;
  gavail[1] = 3;
  CHECK(!g.deliver(frame16));
  CHECK(flagged(g, "with NEXT"));
  itable[1].flags = desc_write | desc_indirect;
  gtable[3] = {host_dma::address_of(itable).value, 32, desc_indirect, 0};
  gavail[5] = 3;
  gavail[1] = 4;
  CHECK(!g.deliver(frame16));
  CHECK(flagged(g, "nested"));
}

namespace {
// One PCI function with a 16 KiB memory BAR 0 at `bar_base`; BAR sizing as a device does.
constexpr std::uint64_t bar_base = 0x10000;
struct one_function {
  std::uint32_t cfg[64]{};
  std::uint32_t read32(pci::address, std::uint16_t off) { return cfg[off / 4]; }
  void write32(pci::address, std::uint16_t off, std::uint32_t v) {
    if (off == 0x04) // the status half is read-only here (no error bits to clear)
      v = (v & 0xffffu) | (cfg[1] & 0xffff0000u);
    cfg[off / 4] = off == 0x10 && v == ~0u ? ~(0x4000u - 1) : v;
  }
  void put(std::uint16_t off, const void* p, std::size_t n) {
    std::memcpy(reinterpret_cast<std::byte*>(cfg) + off, p, n);
  }
  // A virtio vendor capability (VIRTIO 1.2 4.1.4) at `at`, linked to `next`.
  void virtio_cap(std::uint8_t at, std::uint8_t next, std::uint8_t type, std::uint8_t bar,
                  std::uint32_t offset, std::uint32_t length, std::uint32_t extra = 0) {
    const std::uint8_t head[8] = {pci::cap::vendor, next, 20, type, bar, 0, 0, 0};
    put(at, head, 8);
    put(static_cast<std::uint16_t>(at + 8), &offset, 4);
    put(static_cast<std::uint16_t>(at + 12), &length, 4);
    put(static_cast<std::uint16_t>(at + 16), &extra, 4);
  }
};
struct mapping {
  std::uint64_t phys, size;
};
alignas(4096) std::byte bar0[0x4000];
std::vector<mapping> mappings;
// Where the CPU sees BAR 0: at its bus address, unless a test's bridge moves it.
std::uint64_t bar_phys = bar_base;
void* map_bar0(vtr::phys_addr phys, std::uint64_t size) {
  mappings.push_back({phys.value - bar_phys + bar_base, size});
  return bar0 + (phys.value - bar_phys);
}
const pci::host_bridge pc_bridge = pci::host_bridge::identity();
bool mapped_at(std::uint64_t off) {
  for (const auto& m : mappings)
    if (m.phys == bar_base + off)
      return true;
  return false;
}
std::uint64_t mapped_size(std::uint64_t off) {
  for (const auto& m : mappings)
    if (m.phys == bar_base + off)
      return m.size;
  return 0;
}
using pci_driver = virtio::net_device<virtio::pci_transport, host_dma>;
alignas(64) std::byte pci_dma_memory[pci_driver::memory_needed(256)];
} // namespace

namespace {
std::uint64_t refuse_offset = ~0ull; // the BAR 0 offset the mapper refuses
void* map_refusing(vtr::phys_addr phys, std::uint64_t size) {
  return phys.value == bar_phys + refuse_offset ? nullptr : map_bar0(phys, size);
}
void minimal_function(one_function& fn) {
  fn.cfg[0] = 0x10411af4;
  fn.cfg[1] = (1u << 20) | 0x0002;
  fn.cfg[4] = bar_base;
  fn.cfg[0x34 / 4] = 0x40;
  fn.virtio_cap(0x40, 0x54, 1, 0, 0x0000, 0x100);
  fn.virtio_cap(0x54, 0x68, 2, 0, 0x1000, 0x100, 4);
  fn.virtio_cap(0x68, 0x7c, 3, 0, 0x2000, 0x10);
  fn.virtio_cap(0x7c, 0xcc, 4, 0, 0x2100, 0x100);
  fn.cfg[0xcc / 4] = (3u << 16) | 0x11; // MSI-X: four entries, table at 0x2800
  fn.cfg[0xd0 / 4] = 0x2800;
  fn.cfg[0xd4 / 4] = 0x2c00;
}
} // namespace

// M3 review M3A-1: notify offsets were kept in eight slots indexed by `q & 7`, so a
// four-pair device's control queue (index 8) took queue 0's, and every kick of pair 0's
// receive queue rang the control queue. As QEMU does, queue_notify_off reads as the
// selected queue's index here.
TEST_CASE("virtio: the PCI transport kicks each queue at its own doorbell, past index 7") {
  static one_function fn;
  minimal_function(fn);
  std::memset(bar0, 0, sizeof bar0);
  mappings.clear();
  pci::device<one_function> dev(fn, {0, 3, 0});
  virtio::basic_pci_transport<3> t;
  REQUIRE(t.probe(dev, pc_bridge, &map_bar0));
  for (std::uint16_t q : {std::uint16_t{0}, std::uint16_t{1}, std::uint16_t{8}}) {
    std::memcpy(bar0 + 30, &q, 2);
    (void)t.setup_queue(q, 4, vtr::dma_addr{0}, vtr::dma_addr{0}, vtr::dma_addr{0},
                        virtio::no_vector);
  }
  const auto doorbell = [](std::uint16_t q) {
    std::uint16_t v = 0;
    std::memcpy(&v, bar0 + 0x1000 + q * 4u, 2); // multiplier 4
    return v;
  };
  for (std::uint16_t q : {std::uint16_t{0}, std::uint16_t{1}, std::uint16_t{8}}) {
    std::memset(bar0 + 0x1000, 0xff, 0x100);
    t.notify(q);
    CHECK_EQ(doorbell(q), q); // the queue's own doorbell, holding its index
    for (std::uint16_t other : {std::uint16_t{0}, std::uint16_t{1}, std::uint16_t{8}})
      if (other != q)
        CHECK_EQ(doorbell(other), 0xffffu); // no other rung
  }
  // A fourth queue is past the capacity: refused, and never kicked.
  const std::uint16_t q2 = 2;
  std::memcpy(bar0 + 30, &q2, 2);
  CHECK(!t.setup_queue(q2, 4, vtr::dma_addr{0}, vtr::dma_addr{0}, vtr::dma_addr{0},
                       virtio::no_vector));
  std::memset(bar0 + 0x1000, 0xff, 0x100);
  t.notify(q2);
  CHECK_EQ(doorbell(q2), 0xffffu);
}

TEST_CASE("virtio: the PCI transport treats what the mapper cannot map as absent") {
  // Phase 7 review: the mapper's nullptr was used as an address.
  {
    static one_function fn;
    minimal_function(fn);
    mappings.clear();
    refuse_offset = 0x2800; // the MSI-X table: the device is used without MSI-X
    pci::device<one_function> dev(fn, {0, 3, 0});
    virtio::pci_transport t;
    CHECK(t.probe(dev, pc_bridge, &map_refusing));
    CHECK_EQ(t.map_failures(), 1u);
    CHECK(!t.set_msix(0, vtr::dma_addr{0xfee00000}, 0x30)); // no table to program
    CHECK_EQ(fn.cfg[0xcc / 4] >> 31, 0u);                   // MSI-X left disabled
  }
  {
    static one_function fn;
    minimal_function(fn);
    mappings.clear();
    refuse_offset = 0x2000; // the ISR structure, which the driver needs: no device
    pci::device<one_function> dev(fn, {0, 3, 0});
    virtio::pci_transport t;
    CHECK(!t.probe(dev, pc_bridge, &map_refusing));
    CHECK_EQ(t.map_failures(), 1u);
  }
  refuse_offset = ~0ull;
}

TEST_CASE("virtio: the PCI transport maps BARs where the host bridge puts them (decision 0039)") {
  // BAR 0 is at bus 0x10000; the bridge shows bus 0x10000..0x12fff to the CPU at
  // 0x5_0001_0000 and nothing past it, so the MSI-X table at 0x2800 is reachable and the
  // rest of the BAR (0x3000 on) is not.
  static one_function fn;
  minimal_function(fn);
  fn.cfg[0xd0 / 4] = 0x3800; // MSI-X table moved out of the window
  mappings.clear();
  bar_phys = 0x5'0001'0000;
  pci::host_bridge bridge;
  REQUIRE(bridge.add({vtr::bus_addr{bar_base}, vtr::phys_addr{bar_phys}, 0x3000}));
  pci::device<one_function> dev(fn, {0, 3, 0});
  virtio::pci_transport t;
  CHECK(t.probe(dev, bridge, &map_bar0));
  // Every structure was mapped at its translated address (map_bar0 records it back in bus
  // terms), and the table outside the window counts as a map failure: no MSI-X.
  CHECK(mapped_at(0x0000) && mapped_at(0x1000) && mapped_at(0x2000) && mapped_at(0x2100));
  CHECK(!mapped_at(0x3800));
  CHECK_EQ(t.map_failures(), 1u);
  CHECK(!t.set_msix(0, vtr::dma_addr{0xfee00000}, 0x30));
  // Without a window for BAR 0 at all, the device is unusable.
  {
    static one_function fn2;
    minimal_function(fn2);
    pci::device<one_function> dev2(fn2, {0, 3, 0});
    virtio::pci_transport t2;
    CHECK(!t2.probe(dev2, pci::host_bridge{}, &map_bar0));
    CHECK_EQ(t2.map_failures(), 4u); // the four structures; probe stops before MSI-X
  }
  bar_phys = bar_base;
}

TEST_CASE("virtio: the PCI transport takes the first usable structures and maps what it uses "
          "(VIRTIO 1.2 4.1.4)") {
  static one_function fn;
  fn.cfg[0] = 0x10411af4;          // virtio-net, modern
  fn.cfg[1] = (1u << 20) | 0x0002; // capability list; memory decoding
  fn.cfg[4] = bar_base;            // BAR 0: 32-bit memory
  fn.cfg[0x34 / 4] = 0x40;
  // Structures, in order: a reserved type, then common, notify (multiplier 4), ISR and
  // device; then a second common one and one in a reserved BAR, both to be passed over.
  // Every capability is 20 octets long, and every structure longer than what is used.
  fn.virtio_cap(0x40, 0x54, 9, 0, 0x3000, 0x100);
  fn.virtio_cap(0x54, 0x68, 1, 0, 0x0000, 0x100);
  fn.virtio_cap(0x68, 0x7c, 2, 0, 0x1000, 0x100, 4);
  fn.virtio_cap(0x7c, 0x90, 3, 0, 0x2000, 0x10);
  fn.virtio_cap(0x90, 0xa4, 4, 0, 0x2100, 0x100);
  fn.virtio_cap(0xa4, 0xb8, 1, 0, 0x3800, 0x100);
  fn.virtio_cap(0xb8, 0xcc, 1, 7, 0x3c00, 0x100);
  fn.cfg[0xcc / 4] = (3u << 16) | 0x11; // MSI-X: four entries
  fn.cfg[0xd0 / 4] = 0x2800;            // table in BAR 0
  fn.cfg[0xd4 / 4] = 0x2c00;            // PBA in BAR 0
  std::uint32_t caps_before[(0xcc - 0x40) / 4];
  std::memcpy(caps_before, &fn.cfg[0x40 / 4], sizeof caps_before);

  // The common structure's read-only fields hold values the driver must leave alone
  // (4.1.4.3.2): device_feature (VERSION_1, MAC, CSUM in both halves), num_queues,
  // config_generation, queue_notify_off.
  std::memset(bar0, 0, sizeof bar0);
  const std::uint32_t features = 1u | (1u << 5);
  std::memcpy(bar0 + 4, &features, 4);
  const std::uint16_t num_queues = 2, queue_size = 256, notify_off = 1;
  std::memcpy(bar0 + 18, &num_queues, 2);
  bar0[21] = std::byte{7};
  std::memcpy(bar0 + 24, &queue_size, 2);
  std::memcpy(bar0 + 30, &notify_off, 2);
  std::memset(bar0 + 0x1000, 0xff, 0x100); // notifications land here
  const std::byte mac[6] = {std::byte{2}, {}, {}, {}, {}, std::byte{9}};
  std::memcpy(bar0 + 0x2100, mac, 6);

  mappings.clear();
  pci::device<one_function> dev(fn, {0, 3, 0});
  virtio::pci_transport t;
  const bool probed = t.probe(dev, pc_bridge, &map_bar0);
  if (!probed) {
    const pci::bar b = dev.read_bar(0);
    std::fprintf(stderr, "bar0 base %llx size %llx mem %d; cap %x; mapped:",
                 (unsigned long long)b.base.value, (unsigned long long)b.size, b.memory,
                 dev.find_capability(pci::cap::vendor));
    for (auto& m : mappings)
      std::fprintf(stderr, " %llx/%llx", (unsigned long long)m.phys, (unsigned long long)m.size);
    std::fprintf(stderr, "\n");
  }
  REQUIRE(probed);
  host_dma dma;
  static fixed_buffer_pool<2048, 160> rx;
  {
    pci_driver d;
    REQUIRE(d.init(t, dma, pci_dma_memory, rx, {}).has_value());
    CHECK(d.mac() == io::mac_address{{2, 0, 0, 0, 0, 9}});
    // The first common structure is the one used: it holds DRIVER_OK; the second does not.
    CHECK_EQ(std::to_integer<int>(bar0[20]) & virtio::status::driver_ok, virtio::status::driver_ok);
    CHECK_EQ(std::to_integer<int>(bar0[0x3800 + 20]), 0);
    // The receive queue's notification went to queue_notify_off * multiplier.
    std::uint16_t note = 0xffff;
    std::memcpy(&note, bar0 + 0x1000 + 4, 2);
    CHECK_EQ(note, 0u);
    d.shutdown();
  }
  // Read-only fields and the capabilities are as they were.
  std::uint32_t f = 0;
  std::uint16_t nq = 0, no = 0;
  std::memcpy(&f, bar0 + 4, 4);
  std::memcpy(&nq, bar0 + 18, 2);
  std::memcpy(&no, bar0 + 30, 2);
  CHECK_EQ(f, features);
  CHECK_EQ(nq, num_queues);
  CHECK_EQ(std::to_integer<int>(bar0[21]), 7);
  CHECK_EQ(no, notify_off);
  CHECK(std::memcmp(caps_before, &fn.cfg[0x40 / 4], sizeof caps_before) == 0);
  // The reserved type and the reserved BAR are not mapped; what is mapped is what is used:
  // common through queue_device (56), one ISR octet, the device configuration up to 64,
  // the notification structure whole, and the MSI-X table.
  CHECK(!mapped_at(0x3000));
  CHECK(!mapped_at(0x3c00));
  CHECK_EQ(mapped_size(0x0000), 56u);
  CHECK_EQ(mapped_size(0x2000), 1u);
  CHECK_EQ(mapped_size(0x2100), 64u);
  CHECK_EQ(mapped_size(0x1000), 0x100u);
  CHECK_EQ(mapped_size(0x2800), 64u);
}

// --- several queue pairs (VIRTIO_NET_F_MQ, decision 0037) ----------------------------------
namespace {
using driver4 = virtio::net_device<sim_net_device, host_dma, 4>;
alignas(64) std::byte mq_memory[driver4::memory_needed(32)];

struct mq_fixture {
  explicit mq_fixture(sim_net_device::options o, std::uint16_t max_pairs = 0) : dev(o) {
    virtio::net_config c;
    c.queue_size = 32; // 32 receive buffers per pair (MRG_RXBUF)
    c.max_pairs = max_pairs;
    auto r = drv.init(dev, dma, mq_memory, pools[0], c);
    ok = r.has_value();
    error = r ? virtio::init_error{} : r.error();
  }
  ~mq_fixture() {
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  driver broke a device rule: %s\n", v);
    CHECK(dev.violations.empty());
  }
  mq_fixture(const mq_fixture&) = delete;
  mq_fixture& operator=(const mq_fixture&) = delete;
  sim_net_device dev;
  host_dma dma;
  fixed_buffer_pool<2048, 48> pools[4]; // one per core, as a composition has
  driver4 drv;
  bool ok = false;
  virtio::init_error error{};
  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (int i = 0; i < 100000 && !hook.done; ++i)
      for (unsigned p = 0; p < drv.pairs(); ++p)
        drv.queue(p).poll();
    return hook.done;
  }
};
sim_net_device::options with_pairs(std::uint16_t n) {
  sim_net_device::options o;
  o.pairs = n;
  return o;
}

// Each pair receives what was delivered to it and transmits on its own queue.
task<void> echo_on(driver4::net_queue& q, fixed_buffer_pool<2048, 48>& pool, std::uint8_t k,
                   bool* ok) {
  auto c = co_await q.receive(pool.try_acquire());
  *ok = c.status && *c.status == 64 && c.buffer.bytes()[0] == std::byte{k};
  if (*ok)
    *ok = q.try_transmit(std::move(c.buffer)).has_value();
}
} // namespace

TEST_CASE("virtio: several pairs are negotiated and set through the control queue") {
  mq_fixture f(with_pairs(4));
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.pairs(), 4u);
  CHECK_EQ(f.dev.active_pairs, 4u);
  CHECK_EQ(f.dev.control_commands, 1u);
  constexpr auto mq = virtio::net_feature::ctrl_vq | virtio::net_feature::mq;
  CHECK((f.dev.driver_features & mq) == mq);
  // Pair i's receive interrupts use rx_vector + i (each core its own); transmit and the
  // control queue are polled.
  for (std::uint16_t i = 0; i < 4; ++i) {
    CHECK_EQ(f.dev.vector_of(static_cast<std::uint16_t>(2 * i)), i);
    CHECK_EQ(f.dev.vector_of(static_cast<std::uint16_t>(2 * i + 1)), virtio::no_vector);
  }
  CHECK_EQ(f.dev.vector_of(8), virtio::no_vector);
  // Pair 0 is started by init with pools[0]; the others take nothing until started.
  CHECK_EQ(f.pools[0].available(), 48u - 32u);
  for (unsigned i = 1; i < 4; ++i)
    CHECK_EQ(f.pools[i].available(), 48u);
  CHECK(!f.dev.deliver(frame(1), 1)); // no buffers posted on pair 1 yet
  for (unsigned i = 1; i < 4; ++i)
    REQUIRE(f.drv.queue(i).start(f.pools[i]).has_value());
  for (unsigned i = 1; i < 4; ++i)
    CHECK_EQ(f.pools[i].available(), 48u - 32u);
  // A second start, or one of a pair past pairs(), is refused.
  CHECK(f.drv.queue(1).start(f.pools[1]).error() == virtio::init_error::bad_queue);
}

TEST_CASE("virtio: each pair receives its own frames and transmits on its own queue") {
  mq_fixture f(with_pairs(4));
  REQUIRE(f.ok);
  // Traffic that arrives before a pair is started finds its queue empty: the device then
  // waits for start()'s notification before it fills the buffers.
  for (std::uint16_t p = 1; p < 4; ++p)
    CHECK(!f.dev.deliver(frame(1), p));
  for (unsigned i = 1; i < 4; ++i)
    REQUIRE(f.drv.queue(i).start(f.pools[i]).has_value());
  for (std::uint16_t p = 0; p < 4; ++p) {
    REQUIRE(f.dev.deliver(frame(static_cast<std::uint8_t>(10 + p)), p));
    bool ok = false;
    REQUIRE(f.run(echo_on(f.drv.queue(p), f.pools[p], static_cast<std::uint8_t>(10 + p), &ok)));
    CHECK(ok);
    // Only this pair saw a frame; it went out on this pair's transmit queue.
    CHECK_EQ(f.drv.queue(p).stats().rx_frames, 1u);
    REQUIRE(!f.dev.sent_pair.empty());
    CHECK_EQ(f.dev.sent_pair.back(), p);
    CHECK(f.dev.sent.back()[0] == std::byte{static_cast<std::uint8_t>(10 + p)});
  }
  for (unsigned p = 0; p < 4; ++p)
    CHECK_EQ(f.drv.queue(p).stats().tx_frames, 1u);
  // Shutdown releases every pair's buffers into its own pool.
  f.drv.queue(0).poll();
  f.drv.shutdown();
  for (unsigned p = 0; p < 4; ++p)
    CHECK_EQ(f.pools[p].available(), 48u);
  CHECK_EQ(f.dma.live, 0);
}

namespace {
task<void> receive_on(driver4::net_queue& q, lease l, io::completion<std::size_t>* out) {
  *out = co_await q.receive(std::move(l));
}
} // namespace

// M3 review M3A-3: core 0 must not release the other cores' buffers into their pools
// while those cores use their queues; each pair's own poll does, on its own core.
TEST_CASE("virtio: a device that needs a reset stops every pair, each releasing its own") {
  mq_fixture f(with_pairs(4));
  REQUIRE(f.ok);
  for (unsigned i = 1; i < 4; ++i)
    REQUIRE(f.drv.queue(i).start(f.pools[i]).has_value());
  const std::size_t posted_left = f.pools[1].available();
  REQUIRE(posted_left < 48u);
  io::completion<std::size_t> got{std::unexpected(io::error::io_failure), {}};
  auto t = receive_on(f.drv.queue(1), f.pools[1].try_acquire(), &got);
  t.handle().resume(); // pair 1's core waits for a frame
  const auto resets = f.dev.resets;

  f.dev.enter_needs_reset();
  CHECK(f.drv.link_changed() == std::optional<bool>(false)); // core 0
  CHECK(f.dev.resets > resets); // DMA stopped before anything is released
  CHECK(!f.drv.ready());
  CHECK_EQ(f.pools[0].available(), 48u);              // pair 0 is core 0's own
  CHECK_EQ(f.pools[1].available(), posted_left - 1u); // untouched by core 0
  CHECK_EQ(f.pools[2].available(), posted_left);
  // Pair 1's core: its next poll releases its buffers and fails the waiting receive.
  f.drv.queue(1).poll();
  CHECK(!got.status && got.status.error() == io::error::closed);
  got.buffer.reset();
  CHECK_EQ(f.pools[1].available(), 48u);
  CHECK(!f.drv.queue(2).try_transmit(f.pools[2].try_acquire()).has_value());
  f.drv.queue(2).poll();
  CHECK_EQ(f.pools[2].available(), 48u);
  CHECK(!f.drv.link_changed().has_value()); // stopped: nothing more to report
  // Once every core is done, shutdown releases the rest (pair 3) and the ring memory.
  f.drv.shutdown();
  CHECK_EQ(f.pools[3].available(), 48u);
  CHECK_EQ(f.dma.live, 0);
}

TEST_CASE("virtio: a device with fewer pairs, or without MQ, gets what it has") {
  mq_fixture two(with_pairs(2));
  REQUIRE(two.ok);
  CHECK_EQ(two.drv.pairs(), 2u);
  CHECK_EQ(two.dev.active_pairs, 2u);
  CHECK(two.drv.queue(2).start(two.pools[2]).error() == virtio::init_error::bad_queue);
  mq_fixture one(with_pairs(1)); // MQ not offered: no control queue, one pair
  REQUIRE(one.ok);
  CHECK_EQ(one.drv.pairs(), 1u);
  CHECK_EQ(one.dev.control_commands, 0u);
  CHECK_EQ(one.dev.driver_features & virtio::net_feature::mq, 0u);
}

// The control queue is at 2 * the device's max_virtqueue_pairs (VIRTIO 1.2 5.1.2), not
// after the pairs the driver uses (M3 review M3A-1, test gap).
TEST_CASE("virtio: a device with more pairs than the driver uses is driven by its control queue") {
  mq_fixture f(with_pairs(8)); // control queue 16; the driver uses 4 pairs
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.pairs(), 4u);
  CHECK_EQ(f.dev.active_pairs, 4u);
  CHECK_EQ(f.dev.control_commands, 1u);
}

// Review P9D-1: with fewer cores than pairs, the pairs no core starts must not be enabled
// at the device, or the host spreads flows onto queues that never get a buffer.
TEST_CASE("virtio: max_pairs caps the pairs the device enables at the cores that start them") {
  mq_fixture f(with_pairs(4), 2);
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.pairs(), 2u);
  CHECK_EQ(f.dev.active_pairs, 2u); // VQ_PAIRS_SET(2): the device spreads over two
  CHECK_EQ(f.dev.control_commands, 1u);
  for (std::uint16_t q = 0; q < 4; ++q)
    CHECK(f.dev.enabled(q));
  for (std::uint16_t q = 4; q < 8; ++q)
    CHECK(!f.dev.enabled(q)); // pairs 2 and 3: never set up
  CHECK(f.drv.queue(2).start(f.pools[2]).error() == virtio::init_error::bad_queue);
  REQUIRE(f.drv.queue(1).start(f.pools[1]).has_value());
  CHECK(!f.dev.deliver(frame(1), 2)); // the device does not use pair 2
  // One pair asked for: MQ is not negotiated, no control queue, no command.
  mq_fixture one(with_pairs(4), 1);
  REQUIRE(one.ok);
  CHECK_EQ(one.drv.pairs(), 1u);
  CHECK_EQ(one.dev.control_commands, 0u);
  CHECK_EQ(one.dev.driver_features & virtio::net_feature::mq, 0u);
  // More than the device has: the device's count.
  mq_fixture more(with_pairs(2), 3);
  REQUIRE(more.ok);
  CHECK_EQ(more.drv.pairs(), 2u);
  CHECK_EQ(more.dev.active_pairs, 2u);
}

// Review P9D-2: the control queue is at 2 * max_virtqueue_pairs; from 0x8000 that has no
// 16-bit index (it wrapped onto queue 0). Such a count, or one outside 1..0x8000, is not
// taken: the device is driven without MQ.
TEST_CASE("virtio: a max_virtqueue_pairs past 0x7fff, or 0, is driven as one pair without MQ") {
  for (const std::uint16_t reported : {std::uint16_t{0x8000}, std::uint16_t{0x8001},
                                       std::uint16_t{0xffff}, std::uint16_t{0}}) {
    auto o = with_pairs(4);
    o.reported_pairs = reported;
    mq_fixture f(o);
    REQUIRE(f.ok);
    CHECK_EQ(f.drv.pairs(), 1u);
    CHECK_EQ(f.dev.driver_features & virtio::net_feature::mq, 0u);
    CHECK_EQ(f.dev.control_commands, 0u);
    for (std::uint16_t q = 2; q < 9; ++q)
      CHECK(!f.dev.enabled(q));
    CHECK(f.dev.deliver(frame(1), 0)); // pair 0 works
  }
}

TEST_CASE("virtio: a refused pair count leaves one pair; an unanswered one fails init") {
  auto refused = with_pairs(4);
  refused.refuse_pairs = true;
  mq_fixture r(refused);
  REQUIRE(r.ok);
  CHECK_EQ(r.drv.pairs(), 1u);
  CHECK_EQ(r.drv.stats().control_rejected, 1u);
  CHECK(r.drv.queue(1).start(r.pools[1]).error() == virtio::init_error::bad_queue);
  // Nothing goes out on a pair past the count (5.1.6.5.5), and nothing is received there:
  // its rings are never touched.
  auto l = r.pools[1].try_acquire();
  l.append(64);
  CHECK(r.drv.queue(1).try_transmit(std::move(l)).error() == io::error::closed);
  CHECK(r.dev.sent.empty());
  CHECK_EQ(r.pools[1].available(), 48u);
  CHECK(!r.drv.queue(1).poll());
  // A device that never answers: init ends (bounded), resets it and releases pair 0.
  auto silent = with_pairs(4);
  silent.ignore_control = true;
  mq_fixture s(silent);
  CHECK(!s.ok);
  CHECK(s.error == virtio::init_error::control_timeout);
  CHECK_EQ(s.pools[0].available(), 48u);
  CHECK_EQ(s.dma.live, 0);
}

namespace {
// The shared packet contract on pair 2 of a four-pair device.
struct pair_fixture {
  using device_type = driver4::net_queue;
  pair_fixture() : m(with_pairs(4)) { ok = m.ok && m.drv.queue(2).start(m.pools[2]).has_value(); }
  // Before the device: receive posts these buffers, so they outlive its shutdown.
  fixed_buffer_pool<2048, 64> pool;
  mq_fixture m;
  bool ok = false;
  device_type& device() { return m.drv.queue(2); }
  task<void> inject(std::span<const std::byte> f) {
    m.dev.deliver(f, 2);
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    if (m.dev.sent.empty())
      co_return 0;
    if (m.dev.sent_pair.front() != 2)
      co_return 0; // went out on another pair's queue
    auto f = std::move(m.dev.sent.front());
    m.dev.sent.pop_front();
    m.dev.sent_pair.pop_front();
    std::memcpy(out.data(), f.data(), f.size());
    co_return f.size();
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return m.run(std::move(t)); }
};
static_assert(io::packet_device<driver4::net_queue>);
} // namespace

TEST_CASE("virtio: contract: one pair of several is a packet device") {
  for (const char* name : {"identity", "transmit", "receive", "cancel_receive"}) {
    pair_fixture f;
    REQUIRE(f.ok);
    auto r = io::testing::run_packet_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  case %s: %s (line %d)\n", r.suite_case, r.expr, r.line);
    CHECK(r.ok());
  }
}

TEST_CASE("virtio: one pair costs no control queue") {
  // The single-pair driver has no control-queue state (the member is empty).
  using one = virtio::net_device<sim_net_device, host_dma>;
  struct control_free {
    sim_net_device* t;
    host_dma* d;
    std::span<std::byte> mem; // the ring memory's mapping (decision 0039)
    vtr::dma_addr mem_dma;
    one::net_queue q[1];
    std::uint16_t rx_slots, tx_slots;
    std::uint8_t rx_shift, tx_shift;
    std::uint16_t pairs;
    std::uint64_t f;
    io::mac_address m;
    bool r, l;
  };
  CHECK_EQ(sizeof(one), sizeof(control_free));
  CHECK_EQ(one::memory_needed(256), one::pair_memory(256));
}

static_assert(io::segmenting_packet_device<driver>);

namespace {
// A TCP frame of `payload` bytes (byte i is i * 7), over IPv4 or IPv6, its checksum field
// the pseudo-header sum a stack writes for the device (ip::partial_checksum).
std::vector<std::byte> tcp_frame(bool v6, std::size_t payload, std::uint8_t flags = 0x18,
                                 std::uint8_t proto = 6) {
  const std::size_t ip = 14, iph = v6 ? 40 : 20, tcp = ip + iph, hdrs = tcp + 20;
  std::vector<std::byte> f(hdrs + payload);
  store_be16(f.data() + 12, v6 ? 0x86dd : 0x0800);
  const auto len = static_cast<std::uint16_t>(f.size() - tcp);
  if (v6) {
    f[ip] = std::byte{0x60};
    store_be16(f.data() + ip + 4, len);
    f[ip + 6] = std::byte{proto};
    f[ip + 7] = std::byte{64};
    for (int i = 0; i < 32; ++i)
      f[ip + 8 + i] = std::byte(static_cast<unsigned char>(0xa0 + i));
  } else {
    f[ip] = std::byte{0x45};
    store_be16(f.data() + ip + 2, static_cast<std::uint16_t>(f.size() - ip));
    f[ip + 8] = std::byte{64};
    f[ip + 9] = std::byte{proto};
    store_be32(f.data() + ip + 12, 0x0a000001);
    store_be32(f.data() + ip + 16, 0x0a000002);
    store_be16(f.data() + ip + 10, ip::checksum(std::span(f).subspan(ip, 20)));
  }
  store_be32(f.data() + tcp + 4, 1000); // sequence
  f[tcp + 12] = std::byte{0x50};
  f[tcp + 13] = std::byte{flags};
  for (std::size_t i = 0; i < payload; ++i)
    f[hdrs + i] = std::byte(static_cast<unsigned char>(i * 7));
  const auto a = [&](std::size_t at) {
    io::ipv6_address x;
    for (int i = 0; i < 16; ++i)
      x.bytes[i] = std::to_integer<std::uint8_t>(f[at + i]);
    return x;
  };
  store_be16(f.data() + tcp + 16, v6 ? ip::v6::partial_checksum(a(ip + 8), a(ip + 24), 6, len)
                                     : ip::partial_checksum(io::ipv4_address{0x0a000001},
                                                            io::ipv4_address{0x0a000002}, 6, len));
  return f;
}
lease copy_into(buffer_pool& p, const std::vector<std::byte>& f) {
  auto l = p.try_acquire();
  std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
  return l;
}
} // namespace

TEST_CASE("virtio: segmentation offload: a TCP frame over IPv4 or IPv6 goes with GSO fields, "
          "and the device's pieces carry it with valid checksums (VIRTIO 1.2 5.1.6.2)") {
  fixed_buffer_pool<65549, 4> big; // first: outlives the leases the driver holds
  fixture f;
  REQUIRE(f.ok);
  CHECK_EQ(f.drv.capabilities().tso_max_frame, 14u + 65535u);
  for (const bool v6 : {false, true}) {
    const std::size_t payload = 20000, seg = 1448;
    const std::size_t hdrs = v6 ? 74 : 54;
    f.dev.sent.clear();
    const auto before = f.dev.gso_pieces;
    REQUIRE(f.drv.try_transmit_segmented(copy_into(big, tcp_frame(v6, payload)), seg).has_value());
    const std::size_t pieces = (payload + seg - 1) / seg;
    CHECK_EQ(f.dev.gso_pieces - before, pieces);
    REQUIRE(f.dev.sent.size() == pieces);
    std::size_t got = 0;
    bool data_ok = true, sums_ok = true, sizes_ok = true;
    for (auto& p : f.dev.sent) {
      sizes_ok = sizes_ok && p.size() <= hdrs + seg && p.size() > hdrs;
      for (std::size_t i = hdrs; i < p.size(); ++i)
        data_ok = data_ok && p[i] == std::byte(static_cast<unsigned char>((got + i - hdrs) * 7));
      got += p.size() - hdrs;
      // A complete checksum: recomputing it changes nothing.
      auto again = p;
      net::complete_checksum(again);
      sums_ok = sums_ok && again == p;
    }
    CHECK_EQ(got, payload);
    CHECK(data_ok);
    CHECK(sums_ok);
    CHECK(sizes_ok);
  }
  CHECK_EQ(f.dev.gso_frames, 2u);
  CHECK_EQ(f.drv.stats().tx_segmented, 2u);
  CHECK_EQ(f.drv.stats().tx_csum_offloaded, 0u); // the GSO header carries its own
  // A segmented frame takes one slot like any other: reclaimed, the ring is whole again.
  for (int i = 0; i < 600; ++i)
    REQUIRE(f.drv.try_transmit_segmented(copy_into(big, tcp_frame(i & 1, 3000)), 1000).has_value());
}

TEST_CASE("virtio: segmentation offload refuses what it cannot ask the device to cut") {
  fixed_buffer_pool<65600, 4> big;
  fixture f;
  REQUIRE(f.ok);
  auto refused = [&](const std::vector<std::byte>& fr, std::uint32_t seg) {
    auto r = f.drv.try_transmit_segmented(copy_into(big, fr), seg);
    return r.has_value() ? io::error{} : r.error();
  };
  CHECK(refused(tcp_frame(false, 3000), 0) == io::error::invalid_argument);
  CHECK(refused(tcp_frame(false, 3000), 70000) == io::error::invalid_argument);
  CHECK(refused(tcp_frame(false, 3000, 0x18, 17), 1000) == io::error::invalid_argument); // UDP
  CHECK(refused(tcp_frame(true, 3000, 0x18, 17), 1000) == io::error::invalid_argument);
  CHECK(refused(tcp_frame(false, 3000, 0x98), 1000) == io::error::invalid_argument); // CWR
  CHECK(refused(tcp_frame(false, 65535 - 40 + 1), 1000) == io::error::message_too_long);
  auto ipv4_fragment = tcp_frame(false, 3000);
  ipv4_fragment[20] = std::byte{0x20}; // MF
  CHECK(refused(ipv4_fragment, 1000) == io::error::invalid_argument);
  auto arp = tcp_frame(false, 3000);
  arp[13] = std::byte{0x06};
  CHECK(refused(arp, 1000) == io::error::invalid_argument);
  CHECK(refused(tcp_frame(false, 0), 1000) == io::error::invalid_argument); // no payload
  // An ordinary transmit still takes no frame over 1514 bytes.
  auto plain = f.drv.try_transmit(copy_into(big, tcp_frame(false, 3000)));
  CHECK(!plain.has_value());
  CHECK_EQ(f.dev.gso_frames, 0u);
  CHECK(f.dev.sent.empty());
}

TEST_CASE("virtio: segmentation offload is negotiated only with checksum offload and both "
          "families") {
  sim_net_device::options only4;
  only4.features &= ~virtio::feature::net_host_tso6;
  sim_net_device::options no_csum;
  no_csum.features &= ~virtio::feature::net_csum;
  for (auto o : {only4, no_csum}) {
    fixed_buffer_pool<4096, 1> big;
    fixture f(o);
    REQUIRE(f.ok);
    CHECK_EQ(f.dev.driver_features &
                 (virtio::feature::net_host_tso4 | virtio::feature::net_host_tso6),
             0u);
    CHECK_EQ(f.drv.capabilities().tso_max_frame, 0u);
    auto r = f.drv.try_transmit_segmented(copy_into(big, tcp_frame(false, 3000)), 1000);
    CHECK(!r.has_value());
  }
  virtio::net_config off;
  off.segmentation_offload = false;
  fixture g(sim_net_device::options(), 256, off);
  REQUIRE(g.ok);
  CHECK_EQ(g.drv.capabilities().tso_max_frame, 0u);
  CHECK_EQ(g.dev.driver_features & virtio::feature::net_host_tso4, 0u);
  virtio::net_config no_offload;
  no_offload.checksum_offload = false;
  fixture h(sim_net_device::options(), 256, no_offload);
  REQUIRE(h.ok);
  CHECK_EQ(h.drv.capabilities().tso_max_frame, 0u);
}
