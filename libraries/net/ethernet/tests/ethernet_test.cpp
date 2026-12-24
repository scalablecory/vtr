#include <cstring>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;

namespace {
const io::mac_address mac1{{2, 0, 0, 0, 0, 1}};
const io::mac_address mac2{{2, 0, 0, 0, 0, 2}};
const ethernet::arp_packet sample_arp{ethernet::arp_op::reply, mac1,
                                      io::ipv4_address::from_octets(10, 0, 0, 1), mac2,
                                      io::ipv4_address::from_octets(10, 0, 0, 2)};
} // namespace

TEST_CASE("ethernet: frame and ARP codecs round-trip") {
  std::byte f[64]{};
  ethernet::write(f, {io::mac_address::broadcast(), mac1, ethernet::type_arp});
  CHECK_EQ(load_be16(f + 12), ethernet::type_arp); // Ethernet II: a type, not a length
  ethernet::write_arp(std::span(f).subspan(14), sample_arp);
  auto ph = ethernet::parse(f);
  REQUIRE(ph.has_value());
  CHECK(ph->destination.is_broadcast());
  CHECK(ph->source == mac1);
  CHECK_EQ(ph->type, ethernet::type_arp);
  auto pa = ethernet::parse_arp(std::span(f).subspan(14));
  REQUIRE(pa.has_value());
  CHECK(pa->op == sample_arp.op);
  CHECK(pa->sender_mac == sample_arp.sender_mac);
  CHECK(pa->sender_ip == sample_arp.sender_ip);
  CHECK(pa->target_mac == sample_arp.target_mac);
  CHECK(pa->target_ip == sample_arp.target_ip);
  // The fixed fields RFC 826 defines for Ethernet and IPv4.
  CHECK_EQ(load_be16(f + 14), 1);                   // hardware: Ethernet
  CHECK_EQ(load_be16(f + 16), ethernet::type_ipv4); // protocol: IPv4
  CHECK_EQ(std::to_integer<int>(f[18]), 6);
  CHECK_EQ(std::to_integer<int>(f[19]), 4);
}

TEST_CASE("ethernet: an IPv4 group maps to 01:00:5e and its low 23 bits (RFC 1112 6.4)") {
  auto m = io::mac_address::for_ipv4_multicast(io::ipv4_address::from_octets(239, 255, 255, 250));
  CHECK(m == io::mac_address{{0x01, 0x00, 0x5e, 0x7f, 0xff, 0xfa}}); // the 24th bit dropped
  m = io::mac_address::for_ipv4_multicast(io::ipv4_address::from_octets(224, 128, 0, 251));
  CHECK(m == io::mac_address{{0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb}});
  CHECK(m.is_multicast());
}

TEST_CASE("ethernet: a frame shorter than its header is rejected") {
  std::byte f[64]{};
  ethernet::write(f, {mac2, mac1, ethernet::type_ipv4});
  CHECK(ethernet::parse(std::span(f, 14)).has_value());
  for (std::size_t n = 0; n < 14; ++n)
    CHECK(!ethernet::parse(std::span(f, n)).has_value());
}

TEST_CASE("ethernet: 802.3 frames (a length, not a type) are rejected") {
  std::byte f[64]{};
  ethernet::write(f, {mac2, mac1, ethernet::type_ipv4});
  for (std::uint16_t v : {std::uint16_t{0x0005}, std::uint16_t{0x05dc}, std::uint16_t{0x05ff}}) {
    store_be16(f + 12, v);
    CHECK(!ethernet::parse(f).has_value());
  }
  store_be16(f + 12, 0x0600); // the first type value
  CHECK(ethernet::parse(f).has_value());
}

TEST_CASE("ethernet: ARP that is short, not Ethernet/IPv4 or of an unknown op is rejected") {
  std::byte p[28]{};
  ethernet::write_arp(p, sample_arp);
  REQUIRE(ethernet::parse_arp(p).has_value());
  CHECK(!ethernet::parse_arp(std::span(p, 27)).has_value());
  // Each fixed field and the op, changed one at a time.
  for (std::size_t at :
       {std::size_t{1}, std::size_t{3}, std::size_t{4}, std::size_t{5}, std::size_t{7}}) {
    std::byte q[28];
    std::memcpy(q, p, sizeof q);
    q[at] ^= std::byte{0x08};
    CHECK(!ethernet::parse_arp(q).has_value());
  }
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

namespace {
constexpr io::ipv4_address host(std::uint8_t n) {
  return io::ipv4_address::from_octets(10, 0, 0, n);
}
constexpr io::mac_address mac_of(std::uint8_t n) { return {{2, 0, 0, 0, 0, n}}; }

// What service() asked for and gave up at one call.
struct serviced {
  int asked = 0, failed = 0;
  io::ipv4_address last_failed{};
};
template <std::size_t N>
serviced service(ethernet::neighbor_cache<N>& c, instant now) {
  serviced s;
  c.service(
      now, [&](io::ipv4_address) { ++s.asked; },
      [&](io::ipv4_address ip) {
        ++s.failed;
        s.last_failed = ip;
      });
  return s;
}
} // namespace

TEST_CASE("ethernet: a constant sender keeps an expired neighbor while it is asked again") {
  // A frame each 100 ms, on past the expiry; the neighbor answers a request 300 ms later,
  // or the fourth one only, the last.
  for (const int needed : {1, 4}) {
    ethernet::neighbor_cache<4> c;
    instant t{}, answer = instant::max();
    REQUIRE(c.learn(host(1), mac_of(1), t, true));
    int asked = 0, waits = 0;
    for (int i = 0; i < 1300; ++i, t = t + milliseconds(100)) {
      if (t >= answer) {
        CHECK(c.learn(host(1), mac_of(1), t, false));
        answer = instant::max();
      }
      waits += c.lookup(host(1), t).has_value() ? 0 : 1;
      CHECK(c.resolved(host(1)));
      if (c.next_deadline() <= t && service(c, t).asked > 0 && ++asked % needed == 0)
        answer = t + milliseconds(300);
    }
    CHECK_EQ(waits, 0);
    CHECK_EQ(asked, 2 * needed); // it expired twice in the 130 s
  }
}

TEST_CASE("ethernet: an expired neighbor that does not answer is dropped after its requests") {
  ethernet::neighbor_cache<4> c;
  instant t{};
  REQUIRE(c.learn(host(1), mac_of(1), t, true));
  t = t + seconds(100);
  CHECK(c.lookup(host(1), t).has_value());
  for (int i = 0; i < 4; ++i) { // the request and three retries, a second apart
    CHECK_EQ(service(c, t + seconds(i)).asked, 1);
    c.suspect(host(1), t + seconds(i)); // changes nothing now
    CHECK(c.lookup(host(1), t + seconds(i) + milliseconds(999)).has_value());
  }
  const auto s = service(c, t + seconds(4));
  CHECK_EQ(s.failed, 1);
  CHECK(s.last_failed == host(1));
  CHECK(!c.known(host(1)));
  CHECK(!c.lookup(host(1), t + seconds(4)).has_value());
  CHECK(c.next_deadline() == instant::max());
}

TEST_CASE("ethernet: the use of an expired neighbor ends though service() is not called") {
  ethernet::neighbor_cache<4> c;
  instant t{};
  REQUIRE(c.learn(host(1), mac_of(1), t, true));
  t = t + seconds(60);
  CHECK(c.lookup(host(1), t).has_value());
  CHECK(c.lookup(host(1), t + milliseconds(3999)).has_value());
  CHECK(!c.lookup(host(1), t + seconds(4)).has_value());
  CHECK(!c.resolved(host(1)));
  CHECK(c.want_request(host(1), t + seconds(4))); // resolved from the start again
}

TEST_CASE("ethernet: a resolution is never evicted, and each one is answered or reported") {
  ethernet::neighbor_cache<4> c;
  instant t{};
  CHECK(c.want_request(host(1), t)); // the oldest, being resolved
  for (std::uint8_t i = 2; i < 5; ++i)
    REQUIRE(c.learn(host(i), mac_of(i), t + seconds(1), true));
  REQUIRE(c.lookup(host(2), t + seconds(2)).has_value());
  CHECK(c.want_request(host(5), t + seconds(3))); // takes the oldest with a MAC
  CHECK(c.known(host(1)));
  CHECK(c.known(host(2)));
  CHECK(!c.known(host(3)));
  CHECK(c.learn(host(6), mac_of(6), t + seconds(3), true));
  CHECK(!c.known(host(4)));
  CHECK(c.learn(host(5), mac_of(5), t + seconds(3), false)); // one is answered
  int failed = 0;
  for (int i = 3; i < 10; ++i)
    failed += service(c, t + seconds(i)).failed;
  CHECK_EQ(failed, 1); // and one reported
}

TEST_CASE("ethernet: addresses that nobody has do not push out a neighbor in use") {
  ethernet::neighbor_cache<4> c;
  instant t{};
  REQUIRE(c.learn(host(1), mac_of(1), t, true));
  int asked = 0, failed = 0;
  for (int i = 0; i < 200; ++i, t = t + milliseconds(100)) {
    const auto nobody = host(static_cast<std::uint8_t>(2 + i));
    const bool started = c.want_request(nobody, t);
    CHECK_EQ(c.known(nobody), started); // refused: the caller sees it at once
    asked += started;
    CHECK(c.lookup(host(1), t).has_value());
    CHECK(c.learn(host(250), mac_of(250), t, true)); // who speaks to us has a place too
    failed += service(c, t).failed;
  }
  CHECK(asked > 4);
  CHECK_EQ(failed, asked - 2); // two at a time, half of the entries
}

TEST_CASE("ethernet: after an outage the silent neighbors make room once reported") {
  ethernet::neighbor_cache<2> c;
  instant t{};
  REQUIRE(c.learn(host(1), mac_of(1), t, true));
  REQUIRE(c.learn(host(2), mac_of(2), t, true));
  for (const int s : {60, 64}) // expired, then without an answer
    for (std::uint8_t i = 1; i < 3; ++i)
      CHECK_EQ(c.lookup(host(i), t + seconds(s)).has_value(), s == 60);
  CHECK(!c.learn(host(3), mac_of(3), t + seconds(64), true));
  CHECK(!c.known(host(3)));
  int failed = 0;
  for (int i = 64; i < 70; ++i)
    failed += service(c, t + seconds(i)).failed;
  CHECK_EQ(failed, 2);
  CHECK(c.learn(host(3), mac_of(3), t + seconds(70), true));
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
