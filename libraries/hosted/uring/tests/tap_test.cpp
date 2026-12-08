// TAP device against the packet contract. Must run inside a network namespace with a TAP
// interface `vtrtap0` (tools/netns/run_in_netns.py sets this up). Frames are injected and
// captured with an AF_PACKET socket bound to the kernel side of the TAP.
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/tap.hpp>

#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <linux/if_packet.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <unistd.h>

using namespace vtr;

namespace {
bool drive(uring::ring& r, task<void> t) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  const auto end = uring::monotonic_clock{}.now() + time::seconds(10);
  while (!hook.done && uring::monotonic_clock{}.now() < end)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(20));
  return hook.done;
}

struct tap_fixture {
  using device_type = uring::tap_device;
  uring::sized_ring<> r;
  fixed_buffer_pool<2048, 64> pool;
  uring::tap_device dev;
  int raw = -1;
  int ifindex = 0;

  tap_fixture() {
    VTR_ASSERT(r.init().has_value());
    auto d = uring::tap_device::open(r, "vtrtap0", {{0x02, 0x00, 0x00, 0x00, 0x00, 0x42}});
    VTR_ASSERT(d.has_value());
    dev = std::move(*d);
    ifindex = static_cast<int>(::if_nametoindex("vtrtap0"));
    raw = ::socket(AF_PACKET, SOCK_RAW, htons(0x88b5));
    VTR_ASSERT(raw >= 0);
    ::sockaddr_ll sll{};
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(0x88b5);
    sll.sll_ifindex = ifindex;
    VTR_ASSERT(::bind(raw, reinterpret_cast<::sockaddr*>(&sll), sizeof sll) == 0);
  }
  ~tap_fixture() { ::close(raw); }

  uring::tap_device& device() { return dev; }
  task<void> inject(std::span<const std::byte> frame) {
    ::sockaddr_ll sll{};
    sll.sll_family = AF_PACKET;
    sll.sll_ifindex = ifindex;
    sll.sll_halen = 6;
    std::memcpy(sll.sll_addr, frame.data(), 6);
    VTR_ASSERT(::sendto(raw, frame.data(), frame.size(), 0, reinterpret_cast<::sockaddr*>(&sll),
                        sizeof sll) == static_cast<ssize_t>(frame.size()));
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    // The frame we transmitted is written to the TAP by the ring; let it complete first.
    for (int i = 0; i < 200; ++i) {
      r.poll();
      ::sockaddr_ll from{};
      ::socklen_t fl = sizeof from;
      ::pollfd p{raw, POLLIN, 0};
      if (::poll(&p, 1, 10) > 0) {
        ssize_t n =
            ::recvfrom(raw, out.data(), out.size(), 0, reinterpret_cast<::sockaddr*>(&from), &fl);
        if (n > 0 && from.sll_pkttype != PACKET_OUTGOING)
          co_return static_cast<std::size_t>(n);
      }
    }
    co_return 0;
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(r, std::move(t)); }
};
} // namespace

namespace {
bool contract_case(const char* name) {
  tap_fixture f;
  auto rep = io::testing::run_packet_case(f, name);
  if (!rep.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", rep.suite_case, rep.expr,
                 rep.line);
  return rep.ok();
}

// A valid frame of `payload` octets from `dev`, in a buffer from `pool`.
lease frame(fixed_buffer_pool<2048, 64>& pool, const uring::tap_device& dev, std::size_t payload) {
  auto l = pool.try_acquire();
  VTR_ASSERT(l);
  const std::size_t n = io::testing::packet_cases::make_frame(l.spare(), dev.mac(), payload, 1);
  l.commit(static_cast<std::uint32_t>(n));
  return l;
}

// Runs the ring until every buffer of `pool` is back (each transmit reached its terminal
// completion), or a second has passed.
bool settle(uring::ring& r, const fixed_buffer_pool<2048, 64>& pool) {
  const auto end = uring::monotonic_clock{}.now() + time::seconds(1);
  while (pool.available() != pool.count() && uring::monotonic_clock{}.now() < end)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(5));
  return pool.available() == pool.count();
}

const io::mac_address test_mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x44}};
} // namespace

// The shared packet contract, one test case per contract case.
TEST_CASE("uring: TAP contract: a unicast address and an MTU of at least 1500") {
  CHECK(contract_case("identity"));
}
TEST_CASE("uring: TAP contract: transmitted frames reach the link unchanged") {
  CHECK(contract_case("transmit"));
}
TEST_CASE("uring: TAP contract: frames from the link are received unchanged") {
  CHECK(contract_case("receive"));
}
TEST_CASE("uring: TAP contract: a canceled receive returns its buffer; receiving goes on") {
  CHECK(contract_case("cancel_receive"));
}

TEST_CASE("uring: opening a TAP with an invalid interface name fails") {
  uring::sized_ring<> r;
  REQUIRE(r.init().has_value());
  auto d = uring::tap_device::open(r, "bad/name", test_mac);
  REQUIRE(!d.has_value());
  CHECK(d.error() == io::error::invalid_argument);
}

TEST_CASE("uring: transmits beyond the queue bound are dropped and counted") {
  uring::sized_ring<> r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 64> pool;
  auto d = uring::tap_device::open(r, "vtrtap0", test_mac, 2);
  REQUIRE(d.has_value());
  CHECK(d->try_transmit(frame(pool, *d, 60)).has_value());
  CHECK(d->try_transmit(frame(pool, *d, 60)).has_value());
  auto third = d->try_transmit(frame(pool, *d, 60)); // two in flight: the bound
  REQUIRE(!third.has_value());
  CHECK(third.error() == io::error::no_buffer_space);
  CHECK_EQ(d->stats().tx_frames, 2u);
  CHECK_EQ(d->stats().tx_dropped, 1u);
  CHECK(settle(r, pool)); // the dropped frame's buffer came back too
  CHECK(d->try_transmit(frame(pool, *d, 60)).has_value()); // room again once completed
  CHECK(settle(r, pool));
  CHECK_EQ(d->stats().tx_frames, 3u);
  CHECK_EQ(d->stats().tx_errors, 0u);
}

TEST_CASE("uring: a transmit the kernel refuses is counted as an error, its buffer freed") {
  uring::sized_ring<> r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 64> pool;
  auto d = uring::tap_device::open(r, "vtrtap0", test_mac);
  REQUIRE(d.has_value());
  auto l = pool.try_acquire();
  l.commit(10); // shorter than an Ethernet header: the TAP rejects the write
  CHECK(d->try_transmit(std::move(l)).has_value()); // accepted for sending ...
  CHECK(settle(r, pool));
  CHECK_EQ(d->stats().tx_errors, 1u); // ... and the failure is counted at completion
  CHECK(d->try_transmit(frame(pool, *d, 60)).has_value()); // the device still works
  CHECK(settle(r, pool));
  CHECK_EQ(d->stats().tx_errors, 1u);
  CHECK_EQ(d->stats().tx_frames, 2u);
}

TEST_CASE("uring: destroying a TAP device waits for its transmits in flight") {
  uring::sized_ring<> r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 64> pool;
  {
    auto d = uring::tap_device::open(r, "vtrtap0", test_mac);
    REQUIRE(d.has_value());
    for (int i = 0; i < 8; ++i)
      CHECK(d->try_transmit(frame(pool, *d, 100)).has_value());
    CHECK(pool.available() < pool.count());
  }
  // Every buffer is back without running the ring again: the destructor waited.
  CHECK_EQ(pool.available(), pool.count());
}

TEST_CASE("uring: a moved TAP device keeps its transmits, counters and receive path") {
  uring::sized_ring<> r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 64> pool;
  auto d = uring::tap_device::open(r, "vtrtap0", test_mac);
  REQUIRE(d.has_value());
  CHECK(d->try_transmit(frame(pool, *d, 60)).has_value());
  uring::tap_device moved(std::move(*d)); // with a transmit in flight
  CHECK(settle(r, pool));
  CHECK_EQ(moved.stats().tx_frames, 1u);
  CHECK(moved.mac() == test_mac);
  CHECK(moved.try_transmit(frame(pool, moved, 60)).has_value());
  // Assigning over a device with transmits in flight waits for them first. (The TAP
  // takes one open at a time, so what is assigned is an empty device.)
  moved = uring::tap_device{};
  CHECK_EQ(pool.available(), pool.count());
  // The interface is free again.
  auto again = uring::tap_device::open(r, "vtrtap0", test_mac);
  CHECK(again.has_value());
}

namespace {
bool set_mtu(const char* name, int mtu) {
  const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
  ::ifreq ifr{};
  std::strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
  ifr.ifr_mtu = mtu;
  const bool ok = s >= 0 && ::ioctl(s, SIOCSIFMTU, &ifr) == 0;
  ::close(s);
  return ok;
}
} // namespace

TEST_CASE("uring: a TAP device reports its interface's MTU, at most 1500") {
  // It always reported 1500: on a smaller MTU the stack sent frames the link drops.
  uring::sized_ring<> r;
  REQUIRE(r.init().has_value());
  const io::mac_address mac{{0x02, 0x00, 0x00, 0x00, 0x00, 0x43}};
  REQUIRE(set_mtu("vtrtap0", 1400));
  {
    auto d = uring::tap_device::open(r, "vtrtap0", mac);
    REQUIRE(d.has_value());
    CHECK_EQ(d->capabilities().mtu, 1400u);
  }
  REQUIRE(set_mtu("vtrtap0", 9000));
  {
    auto d = uring::tap_device::open(r, "vtrtap0", mac);
    REQUIRE(d.has_value());
    CHECK_EQ(d->capabilities().mtu, 1500u); // frame buffers are sized for 1500
  }
  CHECK(set_mtu("vtrtap0", 1500));
}
