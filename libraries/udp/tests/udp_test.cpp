#include <cstring>
#include <vtr/testing/testing.hpp>
#include <vtr/udp/udp.hpp>

using namespace vtr;

TEST_CASE("udp: datagram round-trip with checksum") {
  const auto a = io::ipv4_address::from_octets(10, 0, 0, 1),
             b = io::ipv4_address::from_octets(10, 0, 0, 2);
  std::byte seg[8 + 5];
  std::memcpy(seg + 8, "hello", 5);
  udp::finish(seg, 5353, 40000, a, b);
  auto p = udp::parse(seg, a, b, true);
  REQUIRE(p.has_value());
  CHECK_EQ(p->h.source_port, 5353);
  CHECK_EQ(p->payload.size(), 5u);
  CHECK(!udp::parse(seg, a, io::ipv4_address::from_octets(10, 0, 0, 3), true).has_value());
  seg[6] = seg[7] = std::byte{0}; // checksum absent: accepted
  CHECK(udp::parse(seg, a, io::ipv4_address::from_octets(10, 0, 0, 3), true).has_value());
  vtr::store_be16(seg + 4, 40); // length beyond the segment
  CHECK(!udp::parse(seg, a, b, false).has_value());
}

TEST_CASE("udp: a checksum that computes to zero is sent as all ones (RFC 768)") {
  const auto a = io::ipv4_address::from_octets(10, 0, 0, 1),
             b = io::ipv4_address::from_octets(10, 0, 0, 2);
  std::byte seg[8 + 2]{};
  udp::finish(seg, 5353, 40000, a, b);
  // With a zero payload word the checksum is ~S; a payload word of ~S makes the sum 0xffff
  // and the computed checksum zero.
  const std::uint16_t c0 = vtr::load_be16(seg + 6);
  REQUIRE(c0 != 0xffff);
  vtr::store_be16(seg + 8, c0);
  udp::finish(seg, 5353, 40000, a, b);
  CHECK_EQ(vtr::load_be16(seg + 6), 0xffff); // zero would mean "no checksum"
  CHECK(udp::parse(seg, a, b, true).has_value());
}
