// pieces_of: what is cut off where, what stays as it is, what is refused, and that the reassembler
// makes the same packet of the pieces again.
#include <vtr/ip/packet.hpp>
#include <vtr/ip/pieces.hpp>
#include <vtr/ip/reassembler.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

using namespace vtr;
using vtr::testing::panics;

namespace {
using bytes = std::vector<std::byte>;
constexpr auto me = io::ipv4_address::from_octets(192, 168, 1, 20);
constexpr auto you = io::ipv4_address::from_octets(192, 168, 1, 7);
static_assert(std::input_iterator<ip::pieces_of::iterator>);

bytes numbers(std::size_t size) {
  bytes out(size);
  for (std::size_t i = 0; i < size; ++i)
    out[i] = static_cast<std::byte>(i * 7 + (i >> 8));
  return out;
}
// A whole packet of `size` bytes, header included, exactly in its memory.
bytes packet_of(std::size_t size, const ip::carriage& how = {}) {
  bytes out(size);
  REQUIRE(ip::write_packet(out, 200, numbers(size - ip::header_size), me, you, how).has_value());
  return out;
}
// Copies of the pieces, as a wire takes them.
std::vector<bytes> cut(bytes packet, std::size_t mtu, std::uint16_t id = 9) {
  std::vector<bytes> out;
  for (const std::span<std::byte> piece : ip::pieces_of(packet, mtu, id))
    out.emplace_back(piece.begin(), piece.end());
  return out;
}

using reassembler = ip::reassembler<1, 65515>;
// Whether these pieces, in this order, are the data of packet_of(size) again, with the last one.
bool make(const std::vector<bytes>& pieces, std::size_t size) {
  const auto whole = std::make_unique<reassembler>();
  for (std::size_t i = 0; i < pieces.size(); ++i) {
    const auto outer = ip::parse(pieces[i], ip::verify::yes);
    if (!outer)
      return false;
    if (const auto got = whole->add(*outer, {}))
      return i + 1 == pieces.size() && got->h.protocol == 200 && got->h.source == me &&
             got->h.destination == you &&
             std::ranges::equal(got->payload, numbers(size - ip::header_size));
  }
  return false;
}
} // namespace

TEST_CASE("ip pieces: each has a header of its own, and offsets in eights") {
  // 1500 - 20 is 185 eights.
  const auto pieces = cut(packet_of(4028, {.tos = 0xb8, .ttl = 17}), 1500, 0xbeef);
  REQUIRE(pieces.size() == 3);
  std::size_t at = 0;
  for (const bytes& piece : pieces) {
    const auto got = ip::parse(piece, ip::verify::yes);
    REQUIRE(got.has_value());
    CHECK_EQ(got->h.total_length, piece.size());
    CHECK_EQ(got->h.id, 0xbeef);
    CHECK(!got->h.dont_fragment); // the writer had set it
    CHECK_EQ(got->h.fragment_offset * 8u, at);
    CHECK_EQ(got->h.more_fragments, &piece != &pieces.back());
    CHECK_EQ(got->h.tos, 0xb8);
    CHECK_EQ(got->h.ttl, 17);
    CHECK_EQ(got->h.protocol, 200);
    CHECK(got->h.source == me);
    CHECK(got->h.destination == you);
    at += got->payload.size();
  }
  CHECK_EQ(at, 4008u);
  CHECK_EQ(pieces[0].size(), 1500u);
  CHECK_EQ(pieces[1].size(), 1500u);
  CHECK_EQ(pieces[2].size(), 1068u);
}

TEST_CASE("ip pieces: one that fits stays as it is, one byte more is cut") {
  for (const std::size_t size : {std::size_t{20}, std::size_t{21}, std::size_t{1500}}) {
    const bytes packet = packet_of(size, {.id = 5}); // and "don't fragment" stays
    const auto pieces = cut(packet, 1500);
    REQUIRE(pieces.size() == 1);
    CHECK(pieces[0] == packet);
  }
  const auto pieces = cut(packet_of(1501), 1500);
  REQUIRE(pieces.size() == 2);
  CHECK_EQ(pieces[0].size(), 1500u);
  CHECK_EQ(pieces[1].size(), 21u);
  CHECK(make(pieces, 1501));

  const auto full = cut(packet_of(20 + 2 * 1480), 1500); // the last piece is as large as the first
  CHECK_EQ(full.size(), 2u);
  CHECK(make(full, 20 + 2 * 1480));

  CHECK(cut({}, 1500).empty());
}

TEST_CASE("ip pieces: the reassembler makes the packet again, in any order") {
  // 1007 and 75 are no multiple of eight and a header; 65535 is the largest packet there is.
  for (const std::size_t mtu : {68u, 75u, 576u, 1007u, 1500u, 9000u, 65534u})
    for (const std::size_t size : {1501u, 4028u, 8028u, 9001u, 65535u}) {
      auto pieces = cut(packet_of(size), mtu);
      for (const bytes& piece : pieces)
        CHECK(piece.size() <= mtu);
      CHECK(size <= mtu ? pieces.size() == 1 : pieces.size() > 1);
      CHECK(make(pieces, size));
    }
  auto pieces = cut(packet_of(8028), 1500);
  REQUIRE(pieces.size() == 6);
  std::ranges::reverse(pieces);
  CHECK(make(pieces, 8028));
  std::swap(pieces[0], pieces[3]);
  std::swap(pieces[1], pieces[4]);
  CHECK(make(pieces, 8028));
}

TEST_CASE("ip pieces: an mtu that no link has counts as 68") {
  for (const std::size_t mtu : {0u, 20u, 27u, 67u}) {
    const auto pieces = cut(packet_of(200), mtu);
    REQUIRE(pieces.size() == 4);
    CHECK_EQ(pieces[0].size(), 68u);
    CHECK(make(pieces, 200));
    CHECK_EQ(cut(packet_of(68), mtu).size(), 1u);
  }
}

TEST_CASE("ip pieces: a loop that stopped goes on where it was") {
  bytes packet = packet_of(200);
  ip::pieces_of pieces(packet, 68, 9);
  std::vector<bytes> sent;
  for (const std::span<std::byte> piece : pieces) {
    if (sent.size() == 2)
      break; // the wire is full, and this one has not left
    sent.emplace_back(piece.begin(), piece.end());
  }
  for (const std::span<std::byte> piece : pieces)
    sent.emplace_back(piece.begin(), piece.end());
  CHECK_EQ(sent.size(), 4u);
  CHECK(make(sent, 200));
}

TEST_CASE("ip pieces: what is not one whole packet without options panics") {
  // Also when it would fit: a mistake shows with the first packet, not with the first large one.
  static bytes packet;
  const auto refused = [] { return panics([] { ip::pieces_of(packet, 1500, 1); }); };
  for (const std::size_t size : {std::size_t{100}, std::size_t{3000}}) {
    packet = packet_of(size);
    ip::header h = ip::parse(packet, ip::verify::yes)->h;
    const ip::header good = h;

    h.header_length = 24; // four bytes of options
    ip::write(packet, h);
    CHECK(refused());
    h = good;
    h.more_fragments = true; // the first piece of a packet
    ip::write(packet, h);
    CHECK(refused());
    h = good;
    h.fragment_offset = 100; // the last
    ip::write(packet, h);
    CHECK(refused());
    for (const int off : {-1, 1}) { // the length field against the span
      h = good;
      h.total_length = static_cast<std::uint16_t>(static_cast<int>(size) + off);
      ip::write(packet, h);
      CHECK(refused());
    }
    ip::write(packet, good);
    packet[0] = std::byte{0x65}; // IPv6
    CHECK(refused());
  }
  packet.assign(19, std::byte{0x45});
  CHECK(refused());
}
