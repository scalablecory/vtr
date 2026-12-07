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
