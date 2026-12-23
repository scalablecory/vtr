// netstack_ipv4_test: the stack on a device whose hardware address changed (set_mac), and
// what connections see when their address goes or is replaced (see ipv4_test.hpp).
#include "ipv4_test.hpp"

#include <algorithm>
#include <optional>

namespace {
const io::mac_address other_mac{{0x02, 0, 0, 0, 0, 0x42}};

// Frames captured whose source is not `mac`.
std::size_t from_others(const raw_peer& peer, io::mac_address mac) {
  return static_cast<std::size_t>(
      std::ranges::count_if(peer.captured, [&](const std::vector<std::byte>& f) {
        return ethernet::load_mac(f.data() + 6) != mac;
      }));
}

// IPv4 packets captured with the source address `from`.
std::size_t packets_from(const raw_peer& peer, io::ipv4_address from) {
  return static_cast<std::size_t>(
      std::ranges::count_if(peer.captured, [&](const std::vector<std::byte>& f) {
        return f.size() >= 34 && load_be16(f.data() + 12) == ethernet::type_ipv4 &&
               load_be32(f.data() + 26) == from.value;
      }));
}

// TCP resets captured (headers without options).
std::size_t resets(const raw_peer& peer) {
  return static_cast<std::size_t>(
      std::ranges::count_if(peer.captured, [&](const std::vector<std::byte>& f) {
        return f.size() >= 54 && load_be16(f.data() + 12) == ethernet::type_ipv4 &&
               std::to_integer<std::uint8_t>(f[23]) == ip::proto::tcp &&
               (std::to_integer<std::uint8_t>(f[47]) & tcp::flag::rst) != 0;
      }));
}

// ARP announcements of `address` at `mac` captured.
std::size_t announcements(const raw_peer& peer, io::mac_address mac, io::ipv4_address address) {
  std::size_t count = 0;
  for (const auto& f : peer.captured) {
    if (load_be16(f.data() + 12) != ethernet::type_arp)
      continue;
    const auto a = ethernet::parse_arp(std::span(f).subspan(14));
    if (a && a->sender_mac == mac && a->sender_ip == address && a->target_ip == address &&
        ethernet::load_mac(f.data()) == io::mac_address::broadcast())
      ++count;
  }
  return count;
}

// `ip`'s owner, at the peer's hardware address, answers the host at `to`.
void answer_arp(raw_peer& peer, io::ipv4_address ip, io::mac_address to, io::ipv4_address host) {
  std::vector<std::byte> arp(60);
  ethernet::write(arp, {to, peer_mac, ethernet::type_arp});
  ethernet::write_arp(std::span(arp).subspan(14),
                      {ethernet::arp_op::reply, peer_mac, ip, to, host});
  peer.send(arp);
}

// Host 10.0.0.2 with a connection from the peer, its 100 bytes unacknowledged, and a datagram
// that waits for 10.0.0.98's hardware address. The capture is empty.
struct readdress_lab {
  sim_network network{61};
  net::testing::sim_host& host = network.add_host(2);
  raw_peer peer{network.seg};
  net::tcp_listener listener = host.net.tcp_listen(80);
  net::udp_socket udp = host.net.udp_bind(5000);
  net::tcp_stream stream;
  std::uint32_t next = 0; // the host's sequence number after its SYN
  fixed_buffer_pool<2048, 1> read_pool;
  bool read_done = false; // start_read's read, and what ended it but a value
  std::optional<io::error> read_error;

  readdress_lab() {
    network.ex.spawn(capture(peer));
    REQUIRE(host.net.join_group(io::ipv4_address::from_octets(224, 0, 0, 251)));
    advance(network, seconds(5)); // the address's and the group's own announcements are done
    peer.send(arp_reply_to(host.port.mac(), addr(2)));
    network.ex.spawn(accept_into(listener, &stream));
    next = handshake(network, peer, host, 4000);
    REQUIRE(stream.valid());
    network.ex.spawn(write_bytes(stream, 100));
    network.ex.spawn(send_one(udp, {addr(98), 9}));
    advance(network, milliseconds(1));
    peer.captured.clear();
  }
  readdress_lab(const readdress_lab&) = delete;
  readdress_lab& operator=(const readdress_lab&) = delete;
  ~readdress_lab() {
    stream = {};
    peer.stop.request_cancel();
    advance(network, milliseconds(1));
  }

  // A read of the connection, which waits: the peer has sent nothing.
  void start_read() {
    network.ex.spawn(read_once(*this));
    wait(milliseconds(1));
    REQUIRE(!read_done);
  }
  static task<void> read_once(readdress_lab& lab) {
    try {
      const auto got = co_await lab.stream.read(lab.read_pool.try_acquire());
      if (!got.status)
        lab.read_error = got.status.error();
    } catch (const vtr::failure& f) {
      lab.read_error = f.code();
    }
    lab.read_done = true;
  }
  void wait(duration time) { advance(network, time); }
  // The peer acknowledges the host's bytes and ends its side, in a frame to `mac`.
  void finish_to(io::mac_address mac) {
    peer.send(tcp_frame(mac, addr(2), 4000, 1001, next + 100, tcp::flag::ack | tcp::flag::fin));
    wait(milliseconds(100));
  }
};
} // namespace

TEST_CASE("netstack-ipv4: another hardware address is announced, and the address, connections "
          "and groups stay") {
  readdress_lab lab;
  lab.host.net.set_mac(other_mac);
  lab.host.net.announce_ipv6(); // nothing, without IPv6
  CHECK(lab.host.net.mac() == other_mac);
  lab.wait(milliseconds(1));
  CHECK_EQ(announcements(lab.peer, other_mac, addr(2)), 1u);
  CHECK_EQ(lab.peer.count(ethernet::type_ipv4, ip::proto::igmp), 1u);
  // The datagram that waited leaves with the new address.
  answer_arp(lab.peer, addr(98), other_mac, addr(2));
  lab.wait(milliseconds(1));
  CHECK_EQ(lab.peer.count(ethernet::type_ipv4, ip::proto::udp), 1u);
  CHECK_EQ(from_others(lab.peer, other_mac), 0u);
  // The connection goes on at the new address, and only there.
  lab.peer.captured.clear();
  lab.finish_to(lab.host.port.mac());
  CHECK_EQ(lab.peer.count(ethernet::type_ipv4, ip::proto::tcp), 0u);
  lab.finish_to(other_mac);
  CHECK(lab.peer.count(ethernet::type_ipv4, ip::proto::tcp) >= 1u);
  lab.wait(seconds(3));
  CHECK_EQ(announcements(lab.peer, other_mac, addr(2)), 1u); // the second one
  CHECK_EQ(from_others(lab.peer, other_mac), 0u);
}

TEST_CASE("netstack-ipv4: an address that goes ends its connections with an error, and nothing "
          "more leaves from it") {
  readdress_lab lab;
  // As with a DHCP lease that ended: the routes are taken away after the address.
  const ip::route everywhere{io::ipv4_address::any(), 0, addr(99)};
  CHECK_EQ(lab.host.net.set_routes(std::span(&everywhere, 1)), 1u);
  lab.start_read();
  lab.host.net.configure({});
  CHECK(lab.host.net.next_hop(addr(99)).is_any());
  lab.host.net.set_mac(other_mac); // another device or not
  lab.wait(milliseconds(1));
  CHECK(lab.read_error == io::error::connection_aborted);
  lab.wait(seconds(1));
  CHECK(lab.peer.captured.empty());
  // The next lease, with a gateway: nothing of before leaves through it.
  lab.host.net.configure({addr(3), 24, addr(99)});
  lab.network.ex.spawn(send_one(lab.udp, {addr(98), 9}));
  lab.wait(milliseconds(1));
  answer_arp(lab.peer, addr(98), other_mac, addr(3));
  answer_arp(lab.peer, addr(99), other_mac, addr(3));
  lab.wait(seconds(20));
  CHECK_EQ(lab.peer.count(ethernet::type_ipv4, ip::proto::udp), 1u);
  CHECK_EQ(packets_from(lab.peer, addr(2)), 0u);
  CHECK_EQ(from_others(lab.peer, other_mac), 0u);
}

TEST_CASE("netstack-ipv4: a replaced address resets its connections before it goes") {
  readdress_lab lab;
  lab.start_read();
  lab.host.net.configure({addr(3), 24, {}});
  lab.wait(milliseconds(1));
  CHECK(lab.read_error == io::error::connection_aborted);
  CHECK_EQ(packets_from(lab.peer, addr(2)), 1u);
  CHECK_EQ(resets(lab.peer), 1u);
  lab.wait(seconds(20));
  CHECK_EQ(packets_from(lab.peer, addr(2)), 1u);
}

TEST_CASE("netstack-ipv4: the same address with another gateway keeps its connections") {
  readdress_lab lab;
  lab.start_read();
  lab.host.net.configure({addr(2), 24, addr(98)});
  lab.peer.send(arp_reply_to(lab.host.port.mac(), addr(2)));
  lab.finish_to(lab.host.port.mac());
  CHECK(!lab.read_error.has_value());
  CHECK(lab.read_done); // the peer's end of the stream
  CHECK_EQ(resets(lab.peer), 0u);
}
