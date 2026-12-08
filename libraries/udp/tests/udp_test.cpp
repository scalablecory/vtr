#include <cstring>
#include <vtr/testing/testing.hpp>
#include <vtr/udp/udp.hpp>

using namespace vtr;

namespace {
const auto a = io::ipv4_address::from_octets(10, 0, 0, 1);
const auto b = io::ipv4_address::from_octets(10, 0, 0, 2);
const auto c = io::ipv4_address::from_octets(10, 0, 0, 3);
} // namespace

TEST_CASE("udp: datagram round-trip with checksum") {
  std::byte seg[8 + 5];
  std::memcpy(seg + 8, "hello", 5);
  udp::finish(seg, 5353, 40000, a, b);
  CHECK_EQ(vtr::load_be16(seg), 5353);
  CHECK_EQ(vtr::load_be16(seg + 2), 40000);
  CHECK_EQ(vtr::load_be16(seg + 4), 13); // header and payload
  CHECK(vtr::load_be16(seg + 6) != 0);   // a checksum is always generated
  auto p = udp::parse(seg, a, b, true);
  REQUIRE(p.has_value());
  CHECK_EQ(p->h.source_port, 5353);
  CHECK_EQ(p->h.destination_port, 40000);
  CHECK_EQ(p->h.length, 13);
  REQUIRE(p->payload.size() == 5u);
  CHECK(std::memcmp(p->payload.data(), "hello", 5) == 0);
  CHECK(p->payload.data() == seg + 8); // a view into the segment, not a copy
}

TEST_CASE("udp: the checksum covers the pseudo-header addresses and every payload byte") {
  std::byte seg[8 + 5];
  std::memcpy(seg + 8, "hello", 5);
  udp::finish(seg, 5353, 40000, a, b);
  CHECK(!udp::parse(seg, a, c, true).has_value()); // another destination
  CHECK(!udp::parse(seg, c, b, true).has_value()); // another source
  for (std::size_t i = 0; i < sizeof seg; ++i) {
    if (i == 4 || i == 5)
      continue; // the length field is checked by its own rule first
    seg[i] ^= std::byte{0x01};
    CHECK(!udp::parse(seg, a, b, true).has_value());
    seg[i] ^= std::byte{0x01};
  }
  CHECK(udp::parse(seg, a, b, true).has_value());
}

TEST_CASE("udp: an odd-length payload is checksummed with a zero pad octet") {
  std::byte seg[8 + 3];
  std::memcpy(seg + 8, "abc", 3);
  udp::finish(seg, 1, 2, a, b);
  // By hand: the pseudo-header, the header with a zero checksum, then "ab", "c\0".
  std::uint32_t sum = ip::pseudo_header_sum(a, b, ip::proto::udp, 11) + 1 + 2 + 11 +
                      (std::uint32_t{'a'} << 8 | 'b') + (std::uint32_t{'c'} << 8);
  CHECK_EQ(vtr::load_be16(seg + 6), ip::checksum_fold(sum));
  CHECK(udp::parse(seg, a, b, true).has_value());
}

TEST_CASE("udp: a zero checksum means none was computed and is accepted (RFC 768)") {
  std::byte seg[8 + 5];
  std::memcpy(seg + 8, "hello", 5);
  udp::finish(seg, 5353, 40000, a, b);
  seg[6] = seg[7] = std::byte{0};
  CHECK(udp::parse(seg, a, c, true).has_value()); // would fail any computed checksum
}

TEST_CASE("udp: without verification a wrong checksum is accepted") {
  std::byte seg[8 + 5];
  std::memcpy(seg + 8, "hello", 5);
  udp::finish(seg, 5353, 40000, a, b);
  seg[9] ^= std::byte{0xff};
  CHECK(!udp::parse(seg, a, b, true).has_value());
  CHECK(udp::parse(seg, a, b, false).has_value()); // the device vouched for it
}

TEST_CASE("udp: a segment shorter than the header is rejected") {
  std::byte seg[8]{};
  vtr::store_be16(seg + 4, 8);
  CHECK(udp::parse(seg, a, b, false).has_value()); // a header alone is a valid datagram
  for (std::size_t n = 0; n < 8; ++n)
    CHECK(!udp::parse(std::span(seg, n), a, b, false).has_value());
}

TEST_CASE("udp: a length below the header size or beyond the segment is rejected") {
  std::byte seg[8 + 5]{};
  for (int len = 0; len < 8; ++len) {
    vtr::store_be16(seg + 4, static_cast<std::uint16_t>(len));
    CHECK(!udp::parse(seg, a, b, false).has_value());
  }
  vtr::store_be16(seg + 4, 14);
  CHECK(!udp::parse(seg, a, b, false).has_value());
  vtr::store_be16(seg + 4, 0xffff);
  CHECK(!udp::parse(seg, a, b, false).has_value());
  vtr::store_be16(seg + 4, 13);
  CHECK(udp::parse(seg, a, b, false).has_value());
}

TEST_CASE("udp: octets past the length (link padding) are not payload or checksummed") {
  std::byte seg[8 + 3 + 6];
  std::memcpy(seg + 8, "abc", 3);
  udp::finish(std::span(seg, 11), 1, 2, a, b);
  std::memset(seg + 11, 0x5a, 6); // padding added by the link
  auto p = udp::parse(seg, a, b, true);
  REQUIRE(p.has_value());
  CHECK_EQ(p->payload.size(), 3u);
}

TEST_CASE("udp: with offload only the pseudo-header sum is written; completed, it verifies") {
  std::byte seg[8 + 5];
  std::memcpy(seg + 8, "hello", 5);
  udp::finish(seg, 5353, 40000, a, b);
  const std::uint16_t full = vtr::load_be16(seg + 6);
  udp::finish(seg, 5353, 40000, a, b, true);
  CHECK_EQ(vtr::load_be16(seg + 6), ip::partial_checksum(a, b, ip::proto::udp, 13));
  // The device sums the segment from the UDP header on, with the partial sum in place,
  // and stores the complement.
  const std::uint16_t completed = ip::checksum_fold(ip::checksum_add(0, seg));
  CHECK_EQ(completed, full);
  vtr::store_be16(seg + 6, completed);
  CHECK(udp::parse(seg, a, b, true).has_value());
}

TEST_CASE("udp: a checksum that computes to zero is sent as all ones (RFC 768)") {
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
