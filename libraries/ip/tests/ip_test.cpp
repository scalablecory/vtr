#include <vtr/ip/ipv4.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

TEST_CASE("ip: Internet checksum matches RFC 1071 example") {
  const std::uint8_t raw[] = {0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7};
  auto d = std::as_bytes(std::span(raw));
  CHECK_EQ(ip::checksum_fold(ip::checksum_add(0, d)), static_cast<std::uint16_t>(~0xddf2u));
  const std::uint8_t odd[] = {0x01};
  CHECK_EQ(ip::checksum(std::as_bytes(std::span(odd))), static_cast<std::uint16_t>(~0x0100u));
}

TEST_CASE("ip: IPv4 header round-trip and validation") {
  std::byte p[60]{};
  ip::header h;
  h.total_length = 28;
  h.id = 7;
  h.protocol = ip::proto::udp;
  h.source = io::ipv4_address::from_octets(192, 168, 1, 10);
  h.destination = io::ipv4_address::from_octets(224, 0, 0, 251);
  h.dont_fragment = true;
  ip::write(p, h);
  auto r = ip::parse(std::span(p, 40), true); // trailing Ethernet padding is trimmed
  REQUIRE(r.has_value());
  CHECK_EQ(r->payload.size(), 8u);
  CHECK(r->h.dont_fragment && !r->h.is_fragment());
  CHECK(r->h.destination.is_multicast());
  ip::parse_error e{};
  p[10] ^= std::byte{1};
  CHECK(!ip::parse(std::span(p, 40), true, &e).has_value());
  CHECK(e == ip::parse_error::bad_checksum);
  p[10] ^= std::byte{1};
  p[0] = std::byte{0x46};                                // IHL 24 > total? total 28 ok, header 24
  CHECK(!ip::parse(std::span(p, 40), true).has_value()); // checksum now wrong
  p[0] = std::byte{0x65};
  CHECK(!ip::parse(std::span(p, 40), false, &e).has_value());
  CHECK(e == ip::parse_error::bad_version);
  p[0] = std::byte{0x45};
  vtr::store_be16(p + 2, 100);
  CHECK(!ip::parse(std::span(p, 40), false, &e).has_value());
  CHECK(e == ip::parse_error::bad_length);
}

TEST_CASE("ip: routing decision for one interface") {
  ip::interface_config c{io::ipv4_address::from_octets(10, 0, 2, 15), 24,
                         io::ipv4_address::from_octets(10, 0, 2, 2)};
  CHECK(c.next_hop(io::ipv4_address::from_octets(10, 0, 2, 7)) ==
        io::ipv4_address::from_octets(10, 0, 2, 7));
  CHECK(c.next_hop(io::ipv4_address::from_octets(8, 8, 8, 8)) == c.gateway);
  CHECK(c.subnet_broadcast() == io::ipv4_address::from_octets(10, 0, 2, 255));
  ip::interface_config none{};
  CHECK(!none.configured());
}
