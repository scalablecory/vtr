// dns::happy_eyeballs, RFC 8305's decisions alone, with the time passed in: when the
// first attempt starts after each order of answers (section 3), the order of the addresses
// (section 4, over RFC 6724 6's rules 6, 8 and 10), the delays between attempts (section
// 5), answers that come late (section 6), and the settings' ranges.
#include <cstdint>
#include <initializer_list>
#include <vtr/dns/happy_eyeballs.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using dns::happy_eyeballs;
using io::ipv4_address;
using io::ipv6_address;
using step = happy_eyeballs::step;

namespace {

constexpr std::uint16_t port = 80;

ipv6_address v6(std::uint16_t first, std::uint16_t last) {
  return ipv6_address::from_groups(first, 0xdb8, 0, 0, 0, 0, 0, last);
}
ipv4_address v4(std::uint8_t last) { return ipv4_address::from_octets(192, 0, 2, last); }
io::ipv6_endpoint at(const ipv6_address& a) { return {a, port}; }
io::ipv6_endpoint at(const ipv4_address& a) { return {ipv6_address::mapped(a), port}; }

dns::result aaaa(std::initializer_list<ipv6_address> list) {
  dns::result r;
  r.code = dns::status::ok;
  r.type = dns::type_aaaa;
  for (const ipv6_address& x : list) {
    for (std::size_t i = 0; i < 16; ++i)
      r.addresses[r.count][i] = static_cast<std::byte>(x.bytes[i]);
    ++r.count;
  }
  return r;
}
dns::result a(std::initializer_list<ipv4_address> list) {
  dns::result r;
  r.code = dns::status::ok;
  r.type = dns::type_a;
  for (const ipv4_address& x : list) {
    for (int i = 0; i < 4; ++i)
      r.addresses[r.count][i] = static_cast<std::byte>(x.octet(i));
    ++r.count;
  }
  return r;
}
dns::result failed(dns::status code) {
  dns::result r;
  r.code = code;
  return r;
}

instant ms(std::int64_t n) { return instant{} + milliseconds(n); }

happy_eyeballs eyes(const dns::happy_eyeballs_config& cfg = {}) {
  return happy_eyeballs(cfg, port, true);
}

} // namespace

TEST_CASE("happy eyeballs: a positive AAAA answer first starts IPv6 at once (RFC 8305 3)") {
  auto e = eyes();
  CHECK(e.next(ms(0)).what == step::wait);
  e.answered(happy_eyeballs::aaaa, aaaa({v6(0x2001, 1), v6(0x2001, 2)}), ms(5));
  const step s = e.next(ms(5));
  CHECK(s.what == step::start);
  CHECK(s.to == at(v6(0x2001, 1)));
  // A comes while IPv6 is tried: its address is next, before the second IPv6 one.
  e.answered(happy_eyeballs::a, a({v4(1)}), ms(8));
  REQUIRE(e.untried() == 2u);
  CHECK(e.untried(0) == at(v4(1)));
  CHECK(e.untried(1) == at(v6(0x2001, 2)));
}

TEST_CASE("happy eyeballs: an A answer first waits the Resolution Delay, and an AAAA one "
          "within it goes first") {
  auto e = eyes();
  e.answered(happy_eyeballs::a, a({v4(1)}), ms(10));
  const step wait = e.next(ms(10));
  CHECK(wait.what == step::wait_until);
  CHECK(wait.at == ms(60));
  e.answered(happy_eyeballs::aaaa, aaaa({v6(0x2001, 1)}), ms(40));
  const step first = e.next(ms(40));
  CHECK(first.what == step::start);
  CHECK(first.to == at(v6(0x2001, 1)));
  CHECK(e.untried() == 1u);
  CHECK(e.untried(0) == at(v4(1)));
}

TEST_CASE("happy eyeballs: with no AAAA answer by the end of the Resolution Delay, IPv4 "
          "starts, and AAAA's addresses join the list later") {
  auto e = eyes();
  e.answered(happy_eyeballs::a, a({v4(1), v4(2)}), ms(10));
  CHECK(e.next(ms(59)).what == step::wait_until);
  const step first = e.next(ms(60));
  CHECK(first.what == step::start);
  CHECK(first.to == at(v4(1)));
  // AAAA comes while IPv4 is tried: the next attempt is of the other family (section 4).
  e.answered(happy_eyeballs::aaaa, aaaa({v6(0x2001, 1), v6(0x2001, 2)}), ms(100));
  REQUIRE(e.untried() == 3u);
  CHECK(e.untried(0) == at(v6(0x2001, 1)));
  CHECK(e.untried(1) == at(v4(2)));
  CHECK(e.untried(2) == at(v6(0x2001, 2)));
}

TEST_CASE("happy eyeballs: a negative AAAA answer starts IPv4 without the delay") {
  auto e = eyes();
  e.answered(happy_eyeballs::aaaa, failed(dns::status::no_data), ms(1));
  CHECK(e.next(ms(1)).what == step::wait);
  e.answered(happy_eyeballs::a, a({v4(1)}), ms(2));
  const step s = e.next(ms(2));
  CHECK(s.what == step::start);
  CHECK(s.to == at(v4(1)));
}

TEST_CASE("happy eyeballs: attempts start a Connection Attempt Delay apart while one is in "
          "flight, 10 ms after the last once none is (RFC 8305 5)") {
  auto e = eyes();
  e.answered(happy_eyeballs::aaaa, aaaa({v6(0x2001, 1), v6(0x2001, 2)}), ms(0));
  e.answered(happy_eyeballs::a, a({v4(1), v4(2)}), ms(0));
  CHECK(e.next(ms(0)).to == at(v6(0x2001, 1)));
  const step wait = e.next(ms(100));
  CHECK(wait.what == step::wait_until);
  CHECK(wait.at == ms(250));
  const step second = e.next(ms(250));
  CHECK(second.what == step::start);
  CHECK(second.to == at(v4(1)));
  e.attempt_ended(false);
  e.attempt_ended(false); // both failed: the next waits only the 10 ms floor
  const step floor = e.next(ms(255));
  CHECK(floor.what == step::wait_until);
  CHECK(floor.at == ms(260));
  CHECK(e.next(ms(260)).to == at(v6(0x2001, 2)));
}

TEST_CASE("happy eyeballs: the Connection Attempt Delay is the configured one") {
  auto e = eyes({.attempt_delay = milliseconds(400)});
  e.answered(happy_eyeballs::aaaa, aaaa({v6(0x2001, 1)}), ms(0));
  e.answered(happy_eyeballs::a, a({v4(1)}), ms(0));
  (void)e.next(ms(0));
  CHECK(e.next(ms(1)).at == ms(400));
}

TEST_CASE("happy eyeballs: the first connection wins; nothing more starts, later answers are "
          "ignored") {
  auto e = eyes();
  e.answered(happy_eyeballs::aaaa, aaaa({v6(0x2001, 1), v6(0x2001, 2), v6(0x2001, 3)}), ms(0));
  CHECK(e.next(ms(0)).what == step::start);
  CHECK(e.next(ms(250)).what == step::start);
  CHECK(!e.won());
  e.attempt_ended(true);
  CHECK(e.won());
  CHECK(e.next(ms(251)).what == step::done); // the third address is never tried
  e.attempt_ended(false);                    // the other, canceled
  CHECK(e.won());
  e.answered(happy_eyeballs::a, a({v4(1)}), ms(300));
  CHECK(e.untried() == 1u);
  CHECK(!e.answered_in_time(happy_eyeballs::a));
}

TEST_CASE("happy eyeballs: with nothing left to try it waits for the attempts and lookups, "
          "then is done") {
  auto e = eyes();
  e.answered(happy_eyeballs::aaaa, aaaa({v6(0x2001, 1)}), ms(0));
  (void)e.next(ms(0));
  CHECK(e.next(ms(1)).what == step::wait); // A pending, the attempt in flight
  e.answered(happy_eyeballs::a, failed(dns::status::timed_out), ms(2));
  CHECK(e.next(ms(2)).what == step::wait);
  e.attempt_ended(false);
  CHECK(e.next(ms(3)).what == step::done);
  CHECK(!e.won());
  CHECK(e.found() == 1u);
}

TEST_CASE("happy eyeballs: NXDOMAIN with no address ends it at once (RFC 8020 2); after an "
          "address it does not") {
  auto gone = eyes();
  gone.answered(happy_eyeballs::aaaa, failed(dns::status::no_such_name), ms(1));
  CHECK(gone.next(ms(1)).what == step::done);
  CHECK(gone.pending(happy_eyeballs::a));
  CHECK(gone.code(happy_eyeballs::aaaa) == dns::status::no_such_name);
  auto bad = eyes();
  bad.answered(happy_eyeballs::a, failed(dns::status::bad_name), ms(0));
  CHECK(bad.next(ms(0)).what == step::done);
  auto found = eyes();
  found.answered(happy_eyeballs::a, a({v4(1)}), ms(0));
  found.answered(happy_eyeballs::aaaa, failed(dns::status::no_such_name), ms(1));
  CHECK(found.next(ms(1)).to == at(v4(1)));
}

TEST_CASE("happy eyeballs: no data for both is done with no address; a lookup still pending "
          "is waited for") {
  auto e = eyes();
  e.answered(happy_eyeballs::a, failed(dns::status::no_data), ms(0));
  CHECK(e.next(ms(0)).what == step::wait);
  e.answered(happy_eyeballs::aaaa, failed(dns::status::server_failure), ms(1));
  CHECK(e.next(ms(1)).what == step::done);
  CHECK(e.found() == 0u);
  CHECK(e.answered_in_time(happy_eyeballs::aaaa));
  CHECK(e.code(happy_eyeballs::aaaa) == dns::status::server_failure);
}

TEST_CASE("happy eyeballs: a disabled race tries nothing and is done once the lookups are") {
  happy_eyeballs e({}, port, false);
  e.answered(happy_eyeballs::aaaa, aaaa({v6(0x2001, 1)}), ms(0));
  CHECK(e.next(ms(0)).what == step::wait);
  e.answered(happy_eyeballs::a, a({v4(1)}), ms(0));
  CHECK(e.next(ms(0)).what == step::done);
  CHECK(e.found() == 2u);
}

TEST_CASE("happy eyeballs: the families are interleaved, IPv6 first, each in the order "
          "received (RFC 8305 4)") {
  auto e = eyes();
  e.answered(happy_eyeballs::aaaa, aaaa({v6(0x2001, 9), v6(0x2001, 8), v6(0x2001, 7)}), ms(0));
  e.answered(happy_eyeballs::a, a({v4(9), v4(8)}), ms(0));
  REQUIRE(e.untried() == 5u);
  CHECK(e.untried(0) == at(v6(0x2001, 9)));
  CHECK(e.untried(1) == at(v4(9)));
  CHECK(e.untried(2) == at(v6(0x2001, 8)));
  CHECK(e.untried(3) == at(v4(8)));
  CHECK(e.untried(4) == at(v6(0x2001, 7)));
}

TEST_CASE("happy eyeballs: RFC 6724 6's precedence and scope order the addresses before the "
          "families are interleaved") {
  auto e = eyes();
  // Unique local addresses (precedence 3) come after IPv4 (35), so IPv4 is the first
  // family; a link-local IPv4 address (the smaller scope) before a global one.
  const ipv6_address ula1 = ipv6_address::from_groups(0xfd00, 0, 0, 0, 0, 0, 0, 1);
  const ipv6_address ula2 = ipv6_address::from_groups(0xfd00, 0, 0, 0, 0, 0, 0, 2);
  const ipv4_address link = ipv4_address::from_octets(169, 254, 0, 1);
  e.answered(happy_eyeballs::aaaa, aaaa({ula1, ula2}), ms(0));
  e.answered(happy_eyeballs::a, a({v4(1), link}), ms(0));
  REQUIRE(e.untried() == 4u);
  CHECK(e.untried(0) == at(link));
  CHECK(e.untried(1) == at(ula1));
  CHECK(e.untried(2) == at(v4(1)));
  CHECK(e.untried(3) == at(ula2));
}

TEST_CASE("happy eyeballs: RFC 6724 2.1's default precedences and 3.1's scopes") {
  using dns::destination_precedence;
  using dns::destination_scope;
  CHECK_EQ(destination_precedence(ipv6_address::loopback()), 50u);
  CHECK_EQ(destination_precedence(v6(0x2a00, 1)), 40u);
  CHECK_EQ(destination_precedence(ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1)), 40u);
  CHECK_EQ(destination_precedence(ipv6_address::mapped(v4(1))), 35u);
  CHECK_EQ(destination_precedence(ipv6_address::from_groups(0x2002, 1, 0, 0, 0, 0, 0, 1)), 30u);
  CHECK_EQ(destination_precedence(ipv6_address::from_groups(0x2001, 0, 1, 0, 0, 0, 0, 1)), 5u);
  CHECK_EQ(destination_precedence(ipv6_address::from_groups(0x2001, 1, 0, 0, 0, 0, 0, 1)), 40u);
  CHECK_EQ(destination_precedence(ipv6_address::from_groups(0xfc00, 0, 0, 0, 0, 0, 0, 1)), 3u);
  CHECK_EQ(destination_precedence(ipv6_address::from_groups(0xfdff, 0, 0, 0, 0, 0, 0, 1)), 3u);
  CHECK_EQ(destination_precedence(ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0x0a00, 1)), 1u);
  CHECK_EQ(destination_precedence(ipv6_address::from_groups(0xfec0, 0, 0, 0, 0, 0, 0, 1)), 1u);
  CHECK_EQ(destination_precedence(ipv6_address::from_groups(0x3ffe, 0, 0, 0, 0, 0, 0, 1)), 1u);
  CHECK_EQ(destination_scope(ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1)), 2u);
  CHECK_EQ(destination_scope(ipv6_address::loopback()), 2u);
  CHECK_EQ(destination_scope(ipv6_address::mapped(ipv4_address::from_octets(127, 0, 0, 1))), 2u);
  CHECK_EQ(destination_scope(ipv6_address::mapped(ipv4_address::from_octets(169, 254, 9, 9))), 2u);
  CHECK_EQ(destination_scope(ipv6_address::mapped(v4(1))), 14u);
  CHECK_EQ(destination_scope(ipv6_address::from_groups(0xfec0, 0, 0, 0, 0, 0, 0, 1)), 5u);
  CHECK_EQ(destination_scope(ipv6_address::from_groups(0xff05, 0, 0, 0, 0, 0, 0, 1)), 5u);
  CHECK_EQ(destination_scope(v6(0x2a00, 1)), 14u);
}

TEST_CASE("happy eyeballs: the settings' ranges: a Connection Attempt Delay from 100 ms to 2 s, "
          "a Resolution Delay from 0 to 2 s") {
  using cfg = dns::happy_eyeballs_config;
  CHECK(cfg{}.valid());
  CHECK(cfg{.attempt_delay = milliseconds(100)}.valid());
  CHECK(cfg{.attempt_delay = seconds(2)}.valid());
  CHECK(!cfg{.attempt_delay = milliseconds(99)}.valid());
  CHECK(!cfg{.attempt_delay = milliseconds(2001)}.valid());
  CHECK(cfg{.resolution_delay = duration::zero()}.valid());
  CHECK(cfg{.resolution_delay = seconds(2)}.valid());
  CHECK(!cfg{.resolution_delay = milliseconds(-1)}.valid());
  CHECK(!cfg{.resolution_delay = milliseconds(2001)}.valid());
}
