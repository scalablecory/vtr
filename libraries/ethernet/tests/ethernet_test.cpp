#include <vtr/ethernet/ethernet.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;

TEST_CASE("ethernet: frame and ARP codecs round-trip; bad input is rejected") {
  std::byte f[64]{};
  ethernet::header h{io::mac_address::broadcast(), {{2, 0, 0, 0, 0, 1}}, ethernet::type_arp};
  ethernet::write(f, h);
  ethernet::arp_packet a{ethernet::arp_op::request,
                         {{2, 0, 0, 0, 0, 1}},
                         io::ipv4_address::from_octets(10, 0, 0, 1),
                         {},
                         io::ipv4_address::from_octets(10, 0, 0, 2)};
  ethernet::write_arp(std::span(f).subspan(14), a);
  auto ph = ethernet::parse(f);
  REQUIRE(ph.has_value());
  CHECK(ph->destination.is_broadcast());
  CHECK_EQ(ph->type, ethernet::type_arp);
  auto pa = ethernet::parse_arp(std::span(f).subspan(14));
  REQUIRE(pa.has_value());
  CHECK(pa->target_ip == a.target_ip);
  CHECK(pa->sender_mac == a.sender_mac);
  CHECK(!ethernet::parse(std::span(f, 13)).has_value());
  f[12] = std::byte{0x05}; // 802.3 length field
  CHECK(!ethernet::parse(f).has_value());
  f[14 + 7] = std::byte{9}; // bad op
  CHECK(!ethernet::parse_arp(std::span(f).subspan(14)).has_value());
}

TEST_CASE("ethernet: neighbor cache resolves, expires, retries and evicts") {
  ethernet::neighbor_cache<2> c;
  const auto ip1 = io::ipv4_address::from_octets(10, 0, 0, 1),
             ip2 = io::ipv4_address::from_octets(10, 0, 0, 2),
             ip3 = io::ipv4_address::from_octets(10, 0, 0, 3);
  const io::mac_address m1{{2, 0, 0, 0, 0, 1}};
  instant t{};
  CHECK(!c.lookup(ip1, t).has_value());
  CHECK(c.want_request(ip1, t));
  CHECK(!c.want_request(ip1, t)); // already asked within the retry interval
  // next_deadline() is an O(1) lower bound, exact after service() (nothing due yet here).
  CHECK(c.next_deadline() <= t + seconds(1));
  c.service(t, [](io::ipv4_address) {}, [](io::ipv4_address) {});
  CHECK(c.next_deadline() == t + seconds(1));
  CHECK(!c.learn(ip2, m1, t, false)); // unsolicited, not addressed to us: ignored
  CHECK(c.learn(ip1, m1, t, false));  // answers a pending resolution
  CHECK(c.lookup(ip1, t + seconds(1)).value() == m1);
  CHECK(c.lookup(ip1, t + seconds(61)).has_value()); // stale but usable, re-resolving
  CHECK(c.next_deadline() <= t + seconds(61));       // never later than the real deadline
  int retries = 0, failures = 0;
  for (int i = 0; i < 4; ++i)
    c.service(
        t + seconds(61 + i), [&](io::ipv4_address) { ++retries; },
        [&](io::ipv4_address) { ++failures; });
  CHECK_EQ(retries, 4); // the first request and three retries
  // Giving up is scheduled too: a stack that sleeps until next_deadline() must wake to
  // report the failure (and release what waited on the resolution).
  CHECK(c.next_deadline() == t + seconds(65));
  c.service(
      t + seconds(65), [&](io::ipv4_address) { ++retries; }, [&](io::ipv4_address) { ++failures; });
  CHECK_EQ(failures, 1);
  CHECK(c.next_deadline() == instant::max());
  CHECK(c.learn(ip2, m1, t, true));
  CHECK(c.learn(ip3, m1, t + seconds(1), true));
  c.lookup(ip3, t + seconds(2));
  CHECK(c.learn(ip1, m1, t + seconds(3), true)); // evicts least recently used (ip2)
  CHECK(!c.lookup(ip2, t + seconds(3)).has_value());
  CHECK(c.lookup(ip3, t + seconds(3)).has_value());
}

TEST_CASE("ethernet: negative advice makes a neighbor stale (RFC 1122 3.3.1.4)") {
  ethernet::neighbor_cache<4> c;
  const auto ip = io::ipv4_address::from_octets(10, 0, 0, 9);
  const io::mac_address mac{{0x02, 0, 0, 0, 0, 9}};
  time::instant t{};
  REQUIRE(c.learn(ip, mac, t, true));
  c.suspect(ip, t + time::seconds(1));
  auto m = c.lookup(ip, t + time::seconds(1)); // still the known MAC...
  REQUIRE(m.has_value());
  CHECK(*m == mac);
  CHECK(c.want_request(ip, t + time::seconds(1))); // ...but resolved again
}
