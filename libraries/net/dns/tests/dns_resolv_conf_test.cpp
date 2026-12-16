// dns::parse_resolv_conf: the servers of a resolv.conf text, in order, and what it skips,
// into IPv4 addresses and into IPv6 ones.
#include <array>
#include <string_view>
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/testing/testing.hpp>

using vtr::io::ipv4_address;
using vtr::io::ipv6_address;

namespace {
ipv4_address v4(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
  return ipv4_address::from_octets(a, b, c, d);
}
} // namespace

TEST_CASE("resolv.conf: nameserver lines give the servers in order; other keywords are not read") {
  std::array<ipv4_address, 3> out{};
  const auto n = vtr::dns::parse_resolv_conf("search example.com\nnameserver 10.0.0.1\n"
                                             "options edns0\nnameserver 10.0.0.2",
                                             out);
  REQUIRE(n == 2u);
  CHECK(out[0] == v4(10, 0, 0, 1));
  CHECK(out[1] == v4(10, 0, 0, 2)); // the last line without its newline
}

TEST_CASE("resolv.conf: comments, IPv6 servers and addresses that do not parse are skipped") {
  std::array<ipv4_address, 3> out{};
  const auto n = vtr::dns::parse_resolv_conf("# nameserver 10.0.0.9\n; nameserver 10.0.0.8\n"
                                             "nameserver 2001:db8::1\nnameserver 300.0.0.1\n"
                                             "nameserverx 10.0.0.7\nnameserver10.0.0.6\n"
                                             "nameserver\n"
                                             "\t nameserver\t10.0.0.3;trailing\r\n"
                                             "nameserver 10.0.0.4#trailing\n",
                                             out);
  REQUIRE(n == 2u);
  CHECK(out[0] == v4(10, 0, 0, 3));
  CHECK(out[1] == v4(10, 0, 0, 4));
}

TEST_CASE("resolv.conf: servers past the span are dropped") {
  std::array<ipv4_address, 2> out{};
  const auto n = vtr::dns::parse_resolv_conf(
      "nameserver 10.0.0.1\nnameserver 10.0.0.2\nnameserver 10.0.0.3\n", out);
  CHECK(n == 2u);
  CHECK(out[1] == v4(10, 0, 0, 2));
  CHECK(vtr::dns::parse_resolv_conf("", out) == 0u);
}

TEST_CASE("resolv.conf: into IPv6 addresses every family is read in order, IPv4 mapped") {
  std::array<ipv6_address, 3> out{};
  const auto n = vtr::dns::parse_resolv_conf("nameserver 10.0.0.1\nnameserver 2001:db8::53\n"
                                             "nameserver ::1\n",
                                             out);
  REQUIRE(n == 3u);
  CHECK(out[0] == ipv6_address::mapped(v4(10, 0, 0, 1)));
  CHECK(out[1] == ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x53));
  CHECK(out[2] == ipv6_address::loopback());
}

TEST_CASE("resolv.conf: into IPv6 addresses link-local servers, zoned or not, and words that "
          "do not parse are skipped; past the span the rest are dropped") {
  std::array<ipv6_address, 2> out{};
  const auto n = vtr::dns::parse_resolv_conf("nameserver fe80::1%eth0\nnameserver fe80::1\n"
                                             "nameserver 2001:db8::g\nnameserver 300.0.0.1\n"
                                             "nameserver 2001:db8::1;comment\n"
                                             "nameserver 2001:db8::2\nnameserver 2001:db8::3\n",
                                             out);
  REQUIRE(n == 2u);
  CHECK(out[0] == ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1));
  CHECK(out[1] == ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 2));
}
