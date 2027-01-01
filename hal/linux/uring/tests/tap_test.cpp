// TAP device against the packet contract. Must run inside a network namespace with a TAP
// interface `vtrtap0` (tools/netns/run_in_netns.py sets this up). Frames are injected and
// captured with an AF_PACKET socket bound to the kernel side of the TAP.
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/io/testing/segmentation_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/tap.hpp>

#include <algorithm>
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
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

template <class Dev>
struct basic_tap_fixture {
  using device_type = Dev;
  uring::ring r;
  fixed_buffer_pool<2048, 64> pool;
  Dev dev;
  int raw = -1;
  int ifindex = 0;

  basic_tap_fixture() {
    VTR_ASSERT(r.init().has_value());
    auto d = Dev::open(r, "vtrtap0", {{0x02, 0x00, 0x00, 0x00, 0x00, 0x42}});
    VTR_ASSERT(d.has_value());
    dev = std::move(*d);
    ifindex = static_cast<int>(::if_nametoindex("vtrtap0"));
    // Every protocol: a socket of one sees a tagged frame only after the kernel dropped its
    // tag (a VLAN no interface of its takes), so capture keeps the frames from the device.
    raw = ::socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    VTR_ASSERT(raw >= 0);
    ::sockaddr_ll sll{};
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(ETH_P_ALL);
    sll.sll_ifindex = ifindex;
    VTR_ASSERT(::bind(raw, reinterpret_cast<::sockaddr*>(&sll), sizeof sll) == 0);
    int one = 1; // the VLAN tag of a tagged frame, which the kernel takes off
    VTR_ASSERT(::setsockopt(raw, SOL_PACKET, PACKET_AUXDATA, &one, sizeof one) == 0);
  }
  ~basic_tap_fixture() { ::close(raw); }

  Dev& device() { return dev; }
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
      ::pollfd p{raw, POLLIN, 0};
      if (::poll(&p, 1, 10) > 0) {
        const std::size_t n = receive_retagged(raw, out, from);
        if (n > 0 && from.sll_pkttype != PACKET_OUTGOING &&
            std::memcmp(out.data() + 6, dev.mac().bytes.data(), 6) == 0)
          co_return n;
      }
    }
    co_return 0;
  }
  // One frame from packet socket `fd` into `out`, with the VLAN tag the kernel took off
  // before the socket saw it (PACKET_AUXDATA) put back after the addresses; 0 if none.
  static std::size_t receive_retagged(int fd, std::span<std::byte> out, ::sockaddr_ll& from) {
    ::iovec iov{out.data(), out.size() - 4};
    alignas(::cmsghdr) unsigned char control[CMSG_SPACE(sizeof(::tpacket_auxdata))];
    ::msghdr msg{};
    msg.msg_name = &from;
    msg.msg_namelen = sizeof from;
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control;
    msg.msg_controllen = sizeof control;
    const ssize_t got = ::recvmsg(fd, &msg, 0);
    if (got < 12)
      return 0;
    auto n = static_cast<std::size_t>(got);
    for (::cmsghdr* c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
      if (c->cmsg_level != SOL_PACKET || c->cmsg_type != PACKET_AUXDATA)
        continue;
      ::tpacket_auxdata aux;
      std::memcpy(&aux, CMSG_DATA(c), sizeof aux);
      if (!(aux.tp_status & TP_STATUS_VLAN_VALID))
        continue;
      const unsigned tpid =
          (aux.tp_status & TP_STATUS_VLAN_TPID_VALID) ? aux.tp_vlan_tpid : 0x8100u;
      std::memmove(out.data() + 16, out.data() + 12, n - 12);
      out[12] = std::byte(static_cast<unsigned char>(tpid >> 8));
      out[13] = std::byte(static_cast<unsigned char>(tpid));
      out[14] = std::byte(static_cast<unsigned char>(aux.tp_vlan_tci >> 8));
      out[15] = std::byte(static_cast<unsigned char>(aux.tp_vlan_tci));
      n += 4;
    }
    return n;
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(r, std::move(t)); }

  std::size_t buffers_free() const { return pool.available(); }
  // The interface deleted under the open descriptor, as an administrator or a namespace
  // teardown does (restore_tap makes it again for the next case).
  void fail_device() { VTR_ASSERT(std::system("ip link del vtrtap0") == 0); }
};
using tap_fixture = basic_tap_fixture<uring::tap_device>;

// The segmenting TAP against the segmentation contract. The kernel side of a TAP takes a
// GSO frame whole (it segments only when it forwards it), so the capture socket asks for
// the kernel's own description of each frame (PACKET_VNET_HDR: what it took from the
// device's virtio_net_hdr) and cuts it as the kernel's TCP GSO would: gso_size payload
// bytes a piece, the checksum completed at csum_start + csum_offset. A header the kernel
// refused, or read differently from what the frame is, makes the pieces wrong.
struct segmenting_fixture : basic_tap_fixture<uring::segmenting_tap_device> {
  // struct virtio_net_hdr (linux/virtio_net.h does not compile as C++ here), in the
  // host's byte order as PACKET_VNET_HDR gives it.
  struct virtio_net_hdr {
    std::uint8_t flags, gso_type;
    std::uint16_t hdr_len, gso_size, csum_start, csum_offset;
  };
  static constexpr unsigned VIRTIO_NET_HDR_F_NEEDS_CSUM = 1, VIRTIO_NET_HDR_GSO_NONE = 0,
                            VIRTIO_NET_HDR_GSO_TCPV4 = 1, VIRTIO_NET_HDR_GSO_TCPV6 = 4,
                            VIRTIO_NET_HDR_GSO_ECN = 0x80;
  fixed_buffer_pool<4096, 4> large;
  int vraw = -1;
  std::array<std::array<std::byte, 2048>, 8> pieces{};
  std::array<std::size_t, 8> piece_len{};
  std::size_t next = 0, count = 0;

  segmenting_fixture() {
    vraw = ::socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));
    VTR_ASSERT(vraw >= 0);
    int one = 1;
    VTR_ASSERT(::setsockopt(vraw, SOL_PACKET, PACKET_VNET_HDR, &one, sizeof one) == 0);
    ::sockaddr_ll sll{};
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(ETH_P_ALL);
    sll.sll_ifindex = ifindex;
    VTR_ASSERT(::bind(vraw, reinterpret_cast<::sockaddr*>(&sll), sizeof sll) == 0);
  }
  ~segmenting_fixture() { ::close(vraw); }
  lease large_buffer() { return large.try_acquire(); }

  static std::uint16_t be16(const std::byte* p) {
    return static_cast<std::uint16_t>(std::to_integer<unsigned>(p[0]) << 8 |
                                      std::to_integer<unsigned>(p[1]));
  }
  static void put16(std::byte* p, std::uint32_t v) {
    p[0] = std::byte(static_cast<unsigned char>(v >> 8));
    p[1] = std::byte(static_cast<unsigned char>(v));
  }
  static std::uint32_t sum(std::uint32_t s, const std::byte* p, std::size_t n) {
    for (std::size_t i = 0; i + 1 < n; i += 2)
      s += be16(p + i);
    if (n & 1)
      s += std::to_integer<std::uint32_t>(p[n - 1]) << 8;
    return s;
  }
  static std::uint16_t fold(std::uint32_t s) {
    while (s >> 16)
      s = (s & 0xffff) + (s >> 16);
    return static_cast<std::uint16_t>(s);
  }

  // Cuts the frame `f` (`n` bytes, kernel header `h`) into pieces; false if the kernel's
  // description does not fit the frame.
  bool cut(const virtio_net_hdr& h, const std::byte* f, std::size_t n) {
    const bool v6 = be16(f + 12) == 0x86dd;
    const std::size_t ip_len = v6 ? 40 : std::size_t{std::to_integer<unsigned>(f[14]) & 0xf} * 4;
    const std::size_t tcp = 14 + ip_len;
    const std::size_t hl = tcp + (std::to_integer<unsigned>(f[tcp + 12]) >> 4) * 4;
    if (!(h.flags & VIRTIO_NET_HDR_F_NEEDS_CSUM) || h.csum_start != tcp || h.csum_offset != 16)
      return false;
    const unsigned type = h.gso_type & ~VIRTIO_NET_HDR_GSO_ECN;
    std::size_t g = n - hl;
    if (type != VIRTIO_NET_HDR_GSO_NONE) {
      if (type != (v6 ? VIRTIO_NET_HDR_GSO_TCPV6 : VIRTIO_NET_HDR_GSO_TCPV4) || h.gso_size == 0)
        return false;
      g = h.gso_size;
    }
    const std::uint32_t seq0 = std::uint32_t{be16(f + tcp + 4)} << 16 | be16(f + tcp + 6);
    count = next = 0;
    for (std::size_t off = 0, k = 0; off < n - hl; off += g, ++k) {
      if (k == pieces.size())
        return false;
      const std::size_t len = std::min(g, n - hl - off);
      const bool last = off + len == n - hl;
      std::byte* p = pieces[k].data();
      std::memcpy(p, f, hl);
      std::memcpy(p + hl, f + hl + off, len);
      const std::size_t tl = hl - tcp + len;
      if (v6) {
        put16(p + 18, static_cast<std::uint32_t>(tl));
      } else {
        put16(p + 16, static_cast<std::uint32_t>(ip_len + tl));
        put16(p + 18, be16(f + 18) + static_cast<std::uint32_t>(k));
        put16(p + 24, 0);
        put16(p + 24, static_cast<std::uint16_t>(~fold(sum(0, p + 14, ip_len))));
      }
      const std::uint32_t seq = seq0 + static_cast<std::uint32_t>(off);
      put16(p + tcp + 4, seq >> 16);
      put16(p + tcp + 6, seq);
      if (!last)
        p[tcp + 13] &= std::byte{static_cast<unsigned char>(~0x09u)};
      if (k > 0) // tcp_gso_segment clears CWR after the first segment
        p[tcp + 13] &= std::byte{static_cast<unsigned char>(~0x80u)};
      std::uint32_t s = v6 ? sum(0, p + 22, 32) : sum(0, p + 26, 8);
      s += 6 + static_cast<std::uint32_t>(tl);
      put16(p + tcp + 16, 0);
      put16(p + tcp + 16, static_cast<std::uint16_t>(~fold(sum(s, p + tcp, tl))));
      piece_len[k] = hl + len;
      count = k + 1;
    }
    return true;
  }

  task<std::size_t> capture(std::span<std::byte> out) {
    if (next < count) {
      std::memcpy(out.data(), pieces[next].data(), piece_len[next]);
      co_return piece_len[next++];
    }
    for (int i = 0; i < 200; ++i) {
      r.poll();
      ::pollfd p{vraw, POLLIN, 0};
      if (::poll(&p, 1, 10) <= 0)
        continue;
      std::array<std::byte, sizeof(virtio_net_hdr) + 65600> buf;
      ::sockaddr_ll from{};
      ::socklen_t fl = sizeof from;
      const ssize_t m =
          ::recvfrom(vraw, buf.data(), buf.size(), 0, reinterpret_cast<::sockaddr*>(&from), &fl);
      const std::size_t hs = sizeof(virtio_net_hdr);
      if (m < static_cast<ssize_t>(hs + 54) || from.sll_pkttype == PACKET_OUTGOING ||
          std::memcmp(buf.data() + hs + 6, dev.mac().bytes.data(), 6) != 0)
        continue; // not one of ours (the kernel's own IPv6 traffic, say)
      virtio_net_hdr h;
      std::memcpy(&h, buf.data(), hs);
      const std::size_t n = static_cast<std::size_t>(m) - hs;
      if (h.flags == 0 && h.gso_type == VIRTIO_NET_HDR_GSO_NONE) { // a complete frame
        std::memcpy(out.data(), buf.data() + hs, std::min(n, out.size()));
        co_return n;
      }
      if (!cut(h, buf.data() + hs, n))
        co_return 0;
      std::memcpy(out.data(), pieces[0].data(), piece_len[0]);
      next = 1;
      co_return piece_len[0];
    }
    co_return 0;
  }
};
} // namespace

namespace {
// Makes `vtrtap0` again after fail_device, as tools/netns/run_in_netns.py made it: a
// persistent TAP, IPv6 off, up.
void restore_tap() {
  VTR_ASSERT(std::system("ip tuntap add dev vtrtap0 mode tap") == 0);
  VTR_ASSERT(std::system("echo 1 > /proc/sys/net/ipv6/conf/vtrtap0/disable_ipv6") == 0);
  VTR_ASSERT(std::system("ip link set vtrtap0 up multicast on") == 0);
}

template <class Fixture = tap_fixture>
bool contract_case(const char* name) {
  Fixture f;
  auto rep = io::testing::run_packet_case(f, name);
  if (!rep.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", rep.suite_case, rep.expr,
                 rep.line);
  return rep.ok();
}
bool segmentation_case(const char* name) {
  segmenting_fixture f;
  auto rep = io::testing::run_segmentation_case(f, name);
  if (!rep.ok())
    std::fprintf(stderr, "  segmentation case '%s' failed: %s (line %d)\n", rep.suite_case,
                 rep.expr, rep.line);
  if (f.dev.stats().tx_errors != 0)
    std::fprintf(stderr, "  the kernel refused %llu frames\n",
                 static_cast<unsigned long long>(f.dev.stats().tx_errors));
  return rep.ok() && f.dev.stats().tx_errors == 0;
}

// A valid frame of `payload` octets from `dev`, in a buffer from `pool`.
template <class Dev>
lease frame(fixed_buffer_pool<2048, 64>& pool, const Dev& dev, std::size_t payload) {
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
TEST_CASE("uring: TAP contract: a frame over the MTU is refused with invalid_argument") {
  CHECK(contract_case("transmit_refuses"));
}
TEST_CASE("uring: TAP contract: an 802.1Q-tagged frame of the MTU is sent") {
  CHECK(contract_case("tagged_frame"));
}
TEST_CASE("uring: TAP contract: as many frames are taken as it says it has room for") {
  CHECK(contract_case("room_is_kept"));
  CHECK(contract_case<segmenting_fixture>("room_is_kept"));
}
TEST_CASE("uring: TAP contract: a deleted interface fails receive and transmit") {
  CHECK(contract_case("failed_device_throws"));
  restore_tap();
}

// The segmenting TAP (IFF_VNET_HDR, review P9R-3): the packet contract (the header is
// added and stripped), then the segmentation contract.
TEST_CASE("uring: segmenting TAP contract: packets pass unchanged under the vnet header") {
  using F = segmenting_fixture;
  CHECK(contract_case<F>("identity"));
  CHECK(contract_case<F>("transmit"));
  CHECK(contract_case<F>("receive"));
  CHECK(contract_case<F>("cancel_receive"));
}
TEST_CASE("uring: segmenting TAP contract: refused frames throw; a deleted interface fails") {
  using F = segmenting_fixture;
  CHECK(contract_case<F>("transmit_refuses"));
  CHECK(contract_case<F>("failed_device_throws"));
  restore_tap();
}
TEST_CASE("uring: segmenting TAP contract: TSO and checksum offload are offered") {
  CHECK(segmentation_case("tso_capabilities"));
}
TEST_CASE("uring: segmenting TAP contract: an IPv4 TCP frame is cut into its segments") {
  CHECK(segmentation_case("segmented_ipv4"));
}
TEST_CASE("uring: segmenting TAP contract: an IPv6 TCP frame is cut into its segments") {
  CHECK(segmentation_case("segmented_ipv6"));
}
TEST_CASE("uring: segmenting TAP contract: TCP options are copied to every segment") {
  CHECK(segmentation_case("segmented_options"));
}
TEST_CASE("uring: segmenting TAP contract: a frame of one segment goes as one") {
  CHECK(segmentation_case("segmented_one_piece"));
}
TEST_CASE("uring: segmenting TAP contract: a frame carrying CWR is refused, as virtio's") {
  CHECK(segmentation_case("segmented_cwr"));
}

TEST_CASE("uring: segmenting TAP refuses what it cannot describe to the kernel") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 64> pool;
  auto d = uring::segmenting_tap_device::open(r, "vtrtap0", test_mac);
  REQUIRE(d.has_value());
  const io::testing::caught refused{io::testing::thrown::invalid_argument,
                                    io::error::invalid_argument};
  const auto send = [&](lease out, std::uint32_t segment) {
    return io::testing::caught_from(
        [&] { (void)d->try_transmit_segmented(std::move(out), segment); });
  };
  // Not TCP: a frame of the contract's experimental EtherType.
  CHECK(send(frame(pool, *d, 600), 500) == refused);
  auto tcp = pool.try_acquire();
  io::testing::segmentation_cases::shape s{.payload = 600, .segment = 500};
  tcp.commit(static_cast<std::uint32_t>(
      io::testing::segmentation_cases::make_tcp_frame(tcp.spare(), test_mac, s)));
  CHECK(send(std::move(tcp), 0) == refused);
  // An IPv4 fragment cannot be segmented.
  tcp = pool.try_acquire();
  tcp.commit(static_cast<std::uint32_t>(
      io::testing::segmentation_cases::make_tcp_frame(tcp.spare(), test_mac, s)));
  tcp.bytes()[20] = std::byte{0x20}; // more fragments
  CHECK(send(std::move(tcp), 500) == refused);
  // CWR, as virtio-net's driver refuses it.
  tcp = pool.try_acquire();
  s.flags = 0x98;
  tcp.commit(static_cast<std::uint32_t>(
      io::testing::segmentation_cases::make_tcp_frame(tcp.spare(), test_mac, s)));
  CHECK(send(std::move(tcp), 500) == refused);
  CHECK(settle(r, pool));
  CHECK_EQ(d->stats().tx_frames, 0u);
}

// try_transmit with transmit checksum offload: an IPv4 UDP frame whose checksum field holds
// the pseudo-header sum reaches the kernel marked NEEDS_CSUM at the UDP checksum (the
// kernel's own description of it, PACKET_VNET_HDR); a frame of another EtherType does not.
TEST_CASE("uring: segmenting TAP has the kernel complete an IPv4 UDP checksum") {
  segmenting_fixture f;
  auto l = f.pool.try_acquire();
  auto b = l.append(14 + 20 + 8 + 20);
  std::memset(b.data(), 0, b.size());
  std::memcpy(b.data() + 6, f.dev.mac().bytes.data(), 6);
  b[0] = std::byte{0x02};
  b[12] = std::byte{0x08};
  b[14] = std::byte{0x45};
  b[17] = std::byte{48}; // total length
  b[22] = std::byte{64};
  b[23] = std::byte{17};
  b[26] = b[30] = std::byte{10};
  b[29] = std::byte{1};
  b[33] = std::byte{2};
  b[39] = std::byte{28}; // UDP length
  segmenting_fixture::put16(b.data() + 24, static_cast<std::uint16_t>(~segmenting_fixture::fold(
                                               segmenting_fixture::sum(0, b.data() + 14, 20))));
  segmenting_fixture::put16(b.data() + 40, segmenting_fixture::fold(segmenting_fixture::sum(
                                               17u + 28u, b.data() + 26, 8)));
  REQUIRE(f.dev.try_transmit(std::move(l)).has_value());
  REQUIRE(f.dev.try_transmit(frame(f.pool, f.dev, 60)).has_value());
  bool udp = false, other = false;
  for (int i = 0; i < 200 && !(udp && other); ++i) {
    f.r.poll();
    ::pollfd p{f.vraw, POLLIN, 0};
    if (::poll(&p, 1, 10) <= 0)
      continue;
    std::array<std::byte, 2048> buf{};
    ::sockaddr_ll from{};
    ::socklen_t fl = sizeof from;
    const ssize_t m =
        ::recvfrom(f.vraw, buf.data(), buf.size(), 0, reinterpret_cast<::sockaddr*>(&from), &fl);
    const std::size_t hs = sizeof(segmenting_fixture::virtio_net_hdr);
    if (m < static_cast<ssize_t>(hs + 14) || from.sll_pkttype == PACKET_OUTGOING)
      continue;
    segmenting_fixture::virtio_net_hdr h;
    std::memcpy(&h, buf.data(), hs);
    if (buf[hs + 12] == std::byte{0x08}) {
      udp = true;
      CHECK(h.flags & segmenting_fixture::VIRTIO_NET_HDR_F_NEEDS_CSUM);
      CHECK_EQ(h.csum_start, 34u);
      CHECK_EQ(h.csum_offset, 6u);
    } else {
      other = true;
      CHECK_EQ(h.flags, 0u);
    }
  }
  CHECK(udp && other);
  CHECK_EQ(f.dev.stats().tx_csum_offloaded, 1u);
}

TEST_CASE("uring: opening a TAP with an invalid interface name fails") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto d = uring::tap_device::open(r, "bad/name", test_mac);
  REQUIRE(!d.has_value());
  CHECK(d.error() == io::error::invalid_argument);
}

TEST_CASE("uring: transmits beyond the queue bound are dropped and counted") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 64> pool;
  auto d = uring::tap_device::open(r, "vtrtap0", test_mac, 2);
  REQUIRE(d.has_value());
  CHECK(d->has_room(2) && !d->has_room(3));
  CHECK(d->try_transmit(frame(pool, *d, 60)).has_value());
  CHECK(d->try_transmit(frame(pool, *d, 60)).has_value());
  CHECK(!d->has_room(1));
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
  uring::ring r;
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

TEST_CASE("uring: a write that finds the interface deleted fails the device") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 64> pool;
  {
    auto d = uring::tap_device::open(r, "vtrtap0", test_mac);
    REQUIRE(d.has_value());
    REQUIRE(std::system("ip link del vtrtap0") == 0);
    CHECK(d->try_transmit(frame(pool, *d, 60)).has_value()); // queued: the write fails later
    CHECK(settle(r, pool));
    CHECK_EQ(d->stats().tx_errors, 1u);
    const auto failed =
        io::testing::caught_from([&] { (void)d->try_transmit(frame(pool, *d, 60)); });
    CHECK(failed == io::testing::caught{io::testing::thrown::io_failure, io::error::io_failure});
    CHECK_EQ(pool.available(), pool.count());
  }
  restore_tap();
}

TEST_CASE("uring: destroying a TAP device waits for its transmits in flight") {
  uring::ring r;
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

namespace {
// Whether a last frame is on the link when its device is gone: sent after `waits` sleeps of the
// ring and looked at by `polls` passes more, as a loop's end leaves it.
template <class Fixture>
bool last_frame_goes(int waits, int polls) {
  Fixture f;
  for (int i = 0; i < waits; ++i)
    f.r.wait(uring::monotonic_clock{}.now() + time::milliseconds(1));
  REQUIRE(f.dev.try_transmit(frame(f.pool, f.dev, 77)).has_value());
  for (int i = 0; i < polls; ++i)
    f.r.poll();
  const io::mac_address sender = f.dev.mac();
  f.dev = typename Fixture::device_type{};
  CHECK_EQ(f.pool.available(), f.pool.count());
  ::pollfd p{f.raw, POLLIN, 0};
  while (::poll(&p, 1, 100) > 0) {
    std::array<std::byte, 2048> buf{};
    ::sockaddr_ll from{};
    if (tap_fixture::receive_retagged(f.raw, buf, from) >= 77 &&
        from.sll_pkttype != PACKET_OUTGOING &&
        std::memcmp(buf.data() + 6, sender.bytes.data(), 6) == 0)
      return true;
  }
  return false;
}
} // namespace

TEST_CASE("uring: a frame that the last pass left on the ring goes before its TAP is closed") {
  int plain = 0, segmenting = 0; // a bit for each frame that went: waits * 3 + polls
  for (int waits : {0, 1})
    for (int polls : {0, 1, 2}) {
      plain |= int{last_frame_goes<tap_fixture>(waits, polls)} << (waits * 3 + polls);
      segmenting |= int{last_frame_goes<segmenting_fixture>(waits, polls)} << (waits * 3 + polls);
    }
  CHECK_EQ(plain, 0b111'111);
  CHECK_EQ(segmenting, 0b111'111);
}

TEST_CASE("uring: a moved TAP device keeps its transmits, counters and receive path") {
  uring::ring r;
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
  uring::ring r;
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
