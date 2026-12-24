// Datagrams between endpoints in whole packets (packet.hpp), in both families. Buffers are heap
// blocks of exactly their size, so that ASan sees one byte too many.
#include <vtr/testing/testing.hpp>
#include <vtr/udp/packet.hpp>

#include <algorithm>
#include <vector>

using namespace vtr;
using ip::offload;
using ip::verify;

namespace {
using bytes = std::vector<std::byte>;

constexpr io::ipv4_endpoint a4{io::ipv4_address::from_octets(192, 168, 1, 7), 40000},
    b4{io::ipv4_address::from_octets(192, 168, 1, 20), 7};
constexpr io::ipv6_endpoint a6{io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 7), 40000},
    b6{io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20), 7};

bytes numbers(std::size_t size) {
  bytes out(size);
  for (std::size_t i = 0; i < size; ++i)
    out[i] = static_cast<std::byte>(i * 7 + 3);
  return out;
}
template <class Endpoint>
constexpr std::size_t head = ip::header_size_for<typename Endpoint::address_type>;

template <class Endpoint>
std::expected<udp::received<Endpoint>, ip::error> read(std::span<const std::byte> packet,
                                                       verify sums = verify::yes) {
  if constexpr (std::same_as<Endpoint, io::ipv4_endpoint>) {
    const auto outer = ip::parse(packet, verify::yes);
    REQUIRE(outer.has_value());
    return udp::parse(*outer, sums);
  } else {
    const auto outer = ip::v6::parse(packet);
    REQUIRE(outer.has_value());
    return udp::parse(*outer, sums);
  }
}
template <class T>
ip::error why(const std::expected<T, ip::error>& got) {
  REQUIRE(!got.has_value());
  return got.error();
}

template <class Endpoint>
void there_and_back(const Endpoint& from, const Endpoint& to) {
  for (const std::size_t size : {0u, 1u, 32u, 57u}) {
    const bytes data = numbers(size);
    bytes room(head<Endpoint> + 8 + size);
    const auto sent = udp::write_packet(room, from, to, data);
    REQUIRE(sent.has_value());
    CHECK_EQ(sent->size(), room.size());
    const auto got = read<Endpoint>(*sent);
    REQUIRE(got.has_value());
    CHECK(got->from == from);
    CHECK(got->to == to);
    CHECK(got->checked);
    CHECK(std::ranges::equal(got->payload, data));

    // The answer, over the question: its data is the question's.
    const auto answer = udp::write_packet(room, got->to, got->from, got->payload);
    REQUIRE(answer.has_value());
    const auto back = read<Endpoint>(*answer);
    REQUIRE(back.has_value());
    CHECK(back->from == to);
    CHECK(back->to == from);
    CHECK(std::ranges::equal(back->payload, data));

    CHECK(why(udp::write_packet(std::span(room).first(room.size() - 1), from, to, data)) ==
          ip::error::no_room);
  }
}

// The data at every place of a room that is longer than the packet.
template <class Endpoint>
void overlaps(const Endpoint& from, const Endpoint& to, offload device) {
  bool ok = true;
  for (const std::size_t size : {1u, 16u, 33u, 200u}) {
    const bytes data = numbers(size);
    for (std::size_t at = 0; at <= 80; ++at) {
      bytes room(size + 80);
      std::ranges::copy(data, room.begin() + static_cast<std::ptrdiff_t>(at));
      const auto sent =
          udp::write_packet(room, from, to, std::span(room).subspan(at, size), {.offload = device});
      REQUIRE(sent.has_value());
      const auto got = read<Endpoint>(*sent, device == offload::yes ? verify::no : verify::yes);
      ok &= got.has_value() && std::ranges::equal(got->payload, data);
    }
  }
  CHECK(ok);
}

// What a device does that finishes the checksum: it adds the datagram to the field.
template <class Endpoint>
void device_finishes(const Endpoint& from, const Endpoint& to) {
  bytes room(head<Endpoint> + 8 + 33);
  const auto sent = udp::write_packet(room, from, to, numbers(33), {.offload = offload::yes});
  REQUIRE(sent.has_value());
  CHECK(why(read<Endpoint>(*sent)) == ip::error::bad_checksum);
  const auto datagram = sent->subspan(head<Endpoint>);
  store_be16(datagram.data() + 6, ip::checksum(datagram));
  CHECK(read<Endpoint>(*sent).has_value());
}

template <class Endpoint>
void refusals(const Endpoint& from, const Endpoint& to) {
  bytes room(head<Endpoint> + 8 + 4);
  REQUIRE(udp::write_packet(room, from, to, numbers(4)).has_value());
  std::byte* const datagram = room.data() + head<Endpoint>;
  const bytes good = room;
  store_be16(datagram + 4, 7); // shorter than its own header
  CHECK(why(read<Endpoint>(room)) == ip::error::bad_length);
  store_be16(datagram + 4, 13); // one byte past the end
  CHECK(why(read<Endpoint>(room)) == ip::error::bad_length);
  room = good;
  datagram[11] ^= std::byte{1};
  CHECK(why(read<Endpoint>(room)) == ip::error::bad_checksum);
  const auto unchecked = read<Endpoint>(room, verify::no);
  REQUIRE(unchecked.has_value());
  CHECK(!unchecked->checked); // nobody has looked

  bytes other(100);
  const auto tcp =
      ip::write_packet(other, ip::proto::tcp, numbers(8), from.address(), to.address());
  REQUIRE(tcp.has_value());
  CHECK(why(read<Endpoint>(*tcp)) == ip::error::other_protocol);
  const auto cut =
      ip::write_packet(other, ip::proto::udp, numbers(7), from.address(), to.address());
  REQUIRE(cut.has_value());
  CHECK(why(read<Endpoint>(*cut)) == ip::error::truncated);
}
} // namespace

TEST_CASE("udp: a datagram is written, read, and answered over itself, in both families") {
  there_and_back(a4, b4);
  there_and_back(a6, b6);
}

TEST_CASE("udp: data that lies in the room already is moved before the headers are written") {
  overlaps(a4, b4, offload::no);
  overlaps(a6, b6, offload::no);
  overlaps(a4, b4, offload::yes);
  overlaps(a6, b6, offload::yes);
}

TEST_CASE("udp: with offload::yes the checksum field holds what a device goes on from") {
  device_finishes(a4, b4);
  device_finishes(a6, b6);
}

TEST_CASE("udp: a wrong length, sum or protocol is refused with its own error") {
  refusals(a4, b4);
  refusals(a6, b6);
}

TEST_CASE("udp: a datagram without a checksum is unchecked over IPv4 and refused over IPv6") {
  bytes room(100);
  const auto four = udp::write_packet(room, a4, b4, "hello");
  REQUIRE(four.has_value());
  store_be16(four->data() + 20 + 6, 0);
  const auto got = read<io::ipv4_endpoint>(*four);
  REQUIRE(got.has_value());
  CHECK(!got->checked); // even with verify::yes: there was nothing to check

  const auto six = udp::write_packet(room, a6, b6, "hello");
  REQUIRE(six.has_value());
  store_be16(six->data() + 40 + 6, 0);
  CHECK(why(read<io::ipv6_endpoint>(*six)) == ip::error::bad_checksum);
  CHECK(why(read<io::ipv6_endpoint>(*six, verify::no)) == ip::error::bad_checksum);
}

TEST_CASE("udp: a sum that comes out as zero is sent as 0xffff, for zero means none") {
  bytes room(20 + 8 + 2);
  bytes data(2);
  // Take the sum with zero as data, and send as data what makes it all ones.
  REQUIRE(udp::write_packet(room, a4, b4, data).has_value());
  store_be16(data.data(), load_be16(room.data() + 26));
  REQUIRE(udp::write_packet(room, a4, b4, data).has_value());
  CHECK_EQ(load_be16(room.data() + 26), 0xffff);
  const auto got = read<io::ipv4_endpoint>(room);
  REQUIRE(got.has_value());
  CHECK(got->checked);
}

TEST_CASE("udp: finish and write_header make the header that write_packet makes") {
  const bytes data = numbers(33);
  bytes whole(20 + 8 + 33);
  REQUIRE(udp::write_packet(whole, a4, b4, data).has_value());
  bytes datagram(8 + 33), header(8);
  std::ranges::copy(data, datagram.begin() + 8);
  udp::finish(datagram, a4, b4);
  CHECK(std::ranges::equal(datagram, std::span(whole).subspan(20)));
  udp::write_header(header, a4, b4, data);
  CHECK(std::ranges::equal(header, std::span(whole).subspan(20, 8)));

  bytes six(40 + 8 + 33);
  REQUIRE(udp::write_packet(six, a6, b6, data).has_value());
  udp::finish(datagram, a6, b6);
  CHECK(std::ranges::equal(datagram, std::span(six).subspan(40)));
  udp::write_header(header, a6, b6, data);
  CHECK(std::ranges::equal(header, std::span(six).subspan(40, 8)));
}

TEST_CASE("udp: write_headers makes what write_packet puts before the payload, and only that") {
  const auto check = [](const auto& from, const auto& to, std::size_t most) {
    const std::size_t size = head<std::remove_cvref_t<decltype(from)>> + 8;
    for (const auto device : {offload::no, offload::yes}) {
      const ip::carriage how{
          .tos = 0x20, .ttl = 9, .id = 77, .dont_fragment = false, .offload = device};
      const bytes data = numbers(33);
      bytes whole(size + 33), headers(size);
      REQUIRE(udp::write_packet(whole, from, to, data, how).has_value());
      const auto got = udp::write_headers(headers, from, to, data, how);
      REQUIRE(got.has_value());
      CHECK(std::ranges::equal(*got, std::span(whole).first(size)));
    }
    bytes small(size - 1, std::byte{0x5a});
    CHECK(why(udp::write_headers(small, from, to, numbers(33))) == ip::error::no_room);
    CHECK(small == bytes(size - 1, std::byte{0x5a}));
    bytes room(size);
    CHECK(udp::write_headers(room, from, to, bytes(most)).has_value());
    CHECK(why(udp::write_headers(room, from, to, bytes(most + 1))) == ip::error::too_long);
  };
  check(a4, b4, 65'507);
  check(a6, b6, 65'527);
}

TEST_CASE("udp: the longest datagram has 65507 bytes over IPv4 and 65527 over IPv6") {
  bytes room(66'000);
  const bytes data(65'528);
  const auto of = [&](std::size_t size) { return std::span(data).first(size); };
  CHECK(udp::write_packet(room, a4, b4, of(65'507)).has_value());
  CHECK(why(udp::write_packet(room, a4, b4, of(65'508))) == ip::error::too_long);
  const auto longest = udp::write_packet(room, a6, b6, of(65'527));
  REQUIRE(longest.has_value());
  CHECK(read<io::ipv6_endpoint>(*longest).has_value());
  CHECK(why(udp::write_packet(room, a6, b6, of(65'528))) == ip::error::too_long);
}
