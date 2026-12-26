// Whole packets (packet.hpp, echo.hpp, error.hpp): written, read back, refused, and written over
// themselves, in both families. Buffers are heap blocks of exactly their size, so that ASan sees
// one byte too many.
#include <vtr/ip/echo.hpp>
#include <vtr/ip/packet.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::ip;

namespace {
using bytes = std::vector<std::byte>;

constexpr auto a4 = io::ipv4_address::from_octets(192, 168, 1, 20),
               b4 = io::ipv4_address::from_octets(192, 168, 1, 7);
constexpr auto a6 = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20),
               b6 = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 7);

bytes numbers(std::size_t size) {
  bytes out(size);
  for (std::size_t i = 0; i < size; ++i)
    out[i] = static_cast<std::byte>(i * 7 + 3);
  return out;
}
std::expected<parsed, error> read(std::span<const std::byte> packet, io::ipv4_address) {
  return parse(packet, verify::yes);
}
std::expected<v6::parsed, error> read(std::span<const std::byte> packet, io::ipv6_address) {
  return v6::parse(packet);
}
template <class T>
error why(const std::expected<T, error>& got) {
  REQUIRE(!got.has_value());
  return got.error();
}

// Runs `write(room, data)` with the data at every place of a room that is longer than the packet,
// and checks each time that `payload(packet)` is what the data was.
template <class Write, class Payload>
bool overlaps_are_moved_first(std::size_t size, Write&& write, Payload&& payload) {
  const bytes data = numbers(size);
  bool ok = true;
  for (std::size_t at = 0; at <= 80; ++at) {
    bytes room(size + 80, std::byte{0xee});
    std::ranges::copy(data, room.begin() + static_cast<std::ptrdiff_t>(at));
    const written packet = write(std::span(room), std::span(room).subspan(at, size));
    ok &= packet.has_value() && packet->data() == room.data();
    if (ok)
      ok = std::ranges::equal(payload(*packet), data);
  }
  return ok;
}

template <class Address>
void pings(Address from, Address to) {
  const bytes data = numbers(57); // odd: the checksum pads it
  bytes room(header_size_for<Address> + 8 + data.size());
  const auto sent = write_echo(room, {.id = 0x1234, .sequence = 9, .data = data}, from, to);
  REQUIRE(sent.has_value());
  CHECK_EQ(sent->size(), room.size());
  const auto outer = read(*sent, from);
  REQUIRE(outer.has_value());
  CHECK(outer->h.source == from);
  CHECK(outer->h.destination == to);
  const auto asked = parse_echo(*outer, verify::yes);
  REQUIRE(asked.has_value());
  CHECK(asked->request);
  CHECK_EQ(asked->id, 0x1234);
  CHECK_EQ(asked->sequence, 9);
  CHECK(std::ranges::equal(asked->data, data));

  // The answer, over the question itself.
  const auto answer = write_echo(room, reply_to(*asked), to, from);
  REQUIRE(answer.has_value());
  const auto back = read(*answer, from);
  REQUIRE(back.has_value());
  CHECK(back->h.source == to);
  CHECK(back->h.destination == from);
  const auto got = parse_echo(*back, verify::yes);
  REQUIRE(got.has_value());
  CHECK(!got->request);
  CHECK_EQ(got->id, 0x1234);
  CHECK_EQ(got->sequence, 9);
  CHECK(std::ranges::equal(got->data, data));

  room.back() ^= std::byte{1};
  CHECK(why(parse_echo(*read(room, from), verify::yes)) == error::bad_checksum);
  CHECK(parse_echo(*read(room, from), verify::no).has_value());

  bytes small(room.size() - 1);
  CHECK(why(write_echo(small, {.data = data}, from, to)) == error::no_room);
}
} // namespace

TEST_CASE("ip: each error has a text of its own, and a value outside is unknown") {
  std::set<std::string> texts;
  int count = 0;
  for (auto e = error::truncated; e <= error::too_long;
       e = static_cast<error>(static_cast<int>(e) + 1), ++count) {
    CHECK(std::string(describe(e)) != "unknown error");
    texts.insert(describe(e));
  }
  CHECK_EQ(count, 12);
  CHECK_EQ(texts.size(), 12u);
  CHECK_EQ(std::string(describe(static_cast<error>(200))), "unknown error");
}

TEST_CASE("ip: parse says which rule a packet breaks, in both families") {
  bytes room(header_size + 4);
  REQUIRE(write_packet(room, 200, numbers(4), a4, b4).has_value());
  CHECK(parse(room, verify::yes).has_value());
  const auto broken = [&](std::size_t at, std::uint8_t value, verify sum) {
    bytes copy = room;
    copy[at] = std::byte{value};
    return why(parse(copy, sum));
  };
  CHECK(why(parse(std::span(room).first(19), verify::yes)) == error::truncated);
  CHECK(broken(0, 0x65, verify::yes) == error::bad_version);
  CHECK(broken(0, 0x44, verify::yes) == error::bad_header_length);
  CHECK(broken(3, 25, verify::yes) == error::bad_length);
  CHECK(broken(8, 1, verify::yes) == error::bad_checksum);
  room[8] = std::byte{1};
  CHECK(parse(room, verify::no).has_value()); // the device has checked it

  bytes six(v6::header_size + 4);
  REQUIRE(write_packet(six, 200, numbers(4), a6, b6).has_value());
  CHECK(v6::parse(six).has_value());
  CHECK(why(v6::parse(std::span(six).first(39))) == error::truncated);
  CHECK(why(v6::parse(std::span(six).first(43))) == error::bad_length);
  six[0] = std::byte{0x40};
  CHECK(why(v6::parse(six)) == error::bad_version);
}

TEST_CASE("ip: write_packet fills the header as `carriage` says, and says what it chose itself") {
  bytes room(100);
  const auto plain = write_packet(room, 200, "hello", a4, b4);
  REQUIRE(plain.has_value());
  CHECK_EQ(plain->size(), 25u);
  auto got = parse(*plain, verify::yes);
  REQUIRE(got.has_value());
  CHECK_EQ(got->h.ttl, 64);
  CHECK_EQ(got->h.tos, 0);
  CHECK_EQ(got->h.id, 0);
  CHECK(got->h.dont_fragment);
  CHECK_EQ(got->h.protocol, 200);
  CHECK(std::ranges::equal(got->payload, std::as_bytes(std::span("hello", 5))));

  const auto chosen = write_packet(room, 200, numbers(3), a4, b4,
                                   {.tos = 0xb9, .ttl = 3, .id = 0x7711, .dont_fragment = false});
  REQUIRE(chosen.has_value());
  got = parse(*chosen, verify::yes);
  REQUIRE(got.has_value());
  CHECK_EQ(got->h.ttl, 3);
  CHECK_EQ(got->h.tos, 0xb9);
  CHECK_EQ(got->h.id, 0x7711);
  CHECK(!got->h.dont_fragment);

  const auto six =
      write_packet(room, 200, numbers(3), a6, b6, {.tos = 0xb9, .ttl = 255, .flow_label = 0xabcde});
  REQUIRE(six.has_value());
  const auto got6 = v6::parse(*six);
  REQUIRE(got6.has_value());
  CHECK_EQ(got6->h.traffic_class, 0xb9);
  CHECK_EQ(got6->h.hop_limit, 255);
  CHECK_EQ(got6->h.flow_label, 0xabcdeu);
  CHECK_EQ(got6->payload.size(), 3u);
}

TEST_CASE("ip: a packet that does not fit is refused, and its room is unchanged") {
  bytes room(24, std::byte{0xee});
  CHECK(why(write_packet(room, 200, numbers(5), a4, b4)) == error::no_room);
  CHECK(room == bytes(24, std::byte{0xee}));
  CHECK(write_packet(room, 200, numbers(4), a4, b4).has_value());
  CHECK(why(write_packet({}, 200, {}, a4, b4)) == error::no_room);

  bytes large(66'000);
  const bytes data(65'536);
  const auto of = [&](std::size_t size) { return std::span(data).first(size); };
  CHECK(write_packet(large, 200, of(65'515), a4, b4).has_value());
  CHECK(why(write_packet(large, 200, of(65'516), a4, b4)) == error::too_long);
  const auto longest = write_packet(large, 200, of(65'535), a6, b6);
  REQUIRE(longest.has_value());
  CHECK_EQ(longest->size(), 65'575u);
  CHECK(why(write_packet(large, 200, of(65'536), a6, b6)) == error::too_long);
}

TEST_CASE("ip: data that lies in the room already is moved before anything is written over it") {
  for (const std::size_t size : {1u, 15u, 16u, 33u, 200u}) {
    CHECK(overlaps_are_moved_first(
        size, [](auto room, auto data) { return write_packet(room, 200, data, a4, b4); },
        [](auto packet) { return packet.subspan(header_size); }));
    CHECK(overlaps_are_moved_first(
        size, [](auto room, auto data) { return write_packet(room, 200, data, a6, b6); },
        [](auto packet) { return packet.subspan(v6::header_size); }));
    CHECK(overlaps_are_moved_first(
        size, [](auto room, auto data) { return write_echo(room, {.data = data}, a4, b4); },
        [](auto packet) { return parse_echo(*parse(packet, verify::yes), verify::yes)->data; }));
    CHECK(overlaps_are_moved_first(
        size, [](auto room, auto data) { return write_echo(room, {.data = data}, a6, b6); },
        [](auto packet) { return parse_echo(*v6::parse(packet), verify::yes)->data; }));
  }
}

TEST_CASE("ip: checksum_copy copies and sums as a copy and checksum_add do, wherever `out` is") {
  const bytes from = numbers(700);
  bool ok = true;
  for (std::size_t size = 0; size <= 300; ++size)
    for (const std::size_t at : {0u, 1u, 7u, 16u, 33u, 350u}) {
      bytes both = from; // the data is at 16, the copy at `at`
      const bytes data(both.begin() + 16, both.begin() + 16 + static_cast<std::ptrdiff_t>(size));
      const std::uint32_t sum =
          checksum_copy(0x12345, both.data() + at, std::span(both).subspan(16, size));
      ok &= checksum_fold(sum) == checksum_fold(ip::detail::checksum_add_bytewise(0x12345, data));
      ok &= std::equal(data.begin(), data.end(), both.begin() + static_cast<std::ptrdiff_t>(at));
      ok &= std::equal(both.begin() + static_cast<std::ptrdiff_t>(std::max(at, 16uz) + size),
                       both.end(),
                       from.begin() + static_cast<std::ptrdiff_t>(std::max(at, 16uz) + size));
    }
  CHECK(ok);
}

TEST_CASE("ip: carried_by refuses a piece, another protocol and options that change the way") {
  bytes room(header_size + 4 + 8);
  const auto with = [&](std::array<std::uint8_t, 4> options, bool more) {
    std::memcpy(room.data() + header_size, options.data(), 4);
    write(room, {.header_length = 24,
                 .tos = 0x2e,
                 .total_length = static_cast<std::uint16_t>(room.size()),
                 .more_fragments = more,
                 .protocol = 200,
                 .source = a4,
                 .destination = b4});
    return *parse(room, verify::yes);
  };
  const auto good = carried_by(with({1, 1, 1, 0}, false), 200);
  REQUIRE(good.has_value());
  CHECK(good->from == a4);
  CHECK(good->to == b4);
  CHECK_EQ(good->bytes.size(), 8u);
  CHECK_EQ(good->tos, 0x2e);
  CHECK(why(carried_by(with({1, 1, 1, 0}, false), 201)) == error::other_protocol);
  CHECK(why(carried_by(with({1, 1, 1, 0}, true), 200)) == error::fragment);
  CHECK(why(carried_by(with({7, 9, 1, 0}, false), 200)) == error::bad_options);
  CHECK(why(carried_by(with({131, 3, 4, 0}, false), 200)) == error::source_route);
}

TEST_CASE("ip: carried_by finds the protocol behind IPv6's extension headers") {
  bytes room(200);
  const bytes inside{std::byte{200}, {}, std::byte{1}, std::byte{4}, {}, {}, {}, {}, // options
                     std::byte{42}};
  const auto packet = write_packet(room, v6::next::destination, inside, a6, b6, {.tos = 0x2e});
  REQUIRE(packet.has_value());
  const auto good = carried_by(*v6::parse(*packet), 200);
  REQUIRE(good.has_value());
  CHECK_EQ(good->bytes.size(), 1u);
  CHECK_EQ(good->tos, 0x2e);
  CHECK(why(carried_by(*v6::parse(*packet), 201)) == error::other_protocol);
  (*packet)[40] = std::byte{v6::next::tcp}; // one that v6::walk knows
  const auto known = carried_by(*v6::parse(*packet), v6::next::tcp);
  REQUIRE(known.has_value());
  CHECK_EQ(known->bytes.size(), 1u);
  CHECK(why(carried_by(*v6::parse(*packet), 200)) == error::other_protocol);
  (*packet)[40] = std::byte{v6::next::hop_by_hop}; // which stands first or nowhere
  CHECK(why(carried_by(*v6::parse(*packet), v6::next::hop_by_hop)) == error::bad_options);
  (*packet)[40] = std::byte{200};
  (*packet)[43] = std::byte{40}; // the padding reaches past its header
  CHECK(why(carried_by(*v6::parse(*packet), 200)) == error::bad_options);

  const auto plain = write_packet(room, 200, numbers(5), a6, b6); // no extension header
  REQUIRE(plain.has_value());
  const auto all = carried_by(*v6::parse(*plain), 200);
  REQUIRE(all.has_value());
  CHECK(std::ranges::equal(all->bytes, numbers(5)));

  // Behind options and a fragment header of a packet that was not cut, whose second byte is
  // reserved and says nothing.
  bytes two(8 + v6::fragment_header_size + 5, std::byte{7});
  std::ranges::copy(std::span(inside).first(8), two.begin());
  two[0] = std::byte{v6::next::fragment};
  v6::write_fragment_header(std::span(two).subspan(8), 200, 0, false, 7);
  two[9] = std::byte{0xff};
  const auto atomic = write_packet(room, v6::next::destination, two, a6, b6);
  REQUIRE(atomic.has_value());
  const auto behind = carried_by(*v6::parse(*atomic), 200);
  REQUIRE(behind.has_value());
  CHECK_EQ(behind->bytes.size(), 5u);

  bytes piece(v6::fragment_header_size + 8);
  v6::write_fragment_header(piece, 200, 0, true, 7);
  const auto cut = write_packet(room, v6::next::fragment, piece, a6, b6);
  REQUIRE(cut.has_value());
  CHECK(why(carried_by(*v6::parse(*cut), 200)) == error::fragment);
}

TEST_CASE("ip: a ping is written, read, answered over itself and read again, in both families") {
  pings(b4, a4);
  pings(b6, a6);
}

TEST_CASE("ip: a message that is no echo, or is cut short, is refused as such") {
  bytes room(100);
  bytes message(8);
  message[0] = std::byte{icmp::time_exceeded};
  icmp::seal(message);
  const auto other = write_packet(room, proto::icmp, message, a4, b4);
  REQUIRE(other.has_value());
  CHECK(why(parse_echo(*parse(*other, verify::yes), verify::yes)) == error::not_an_echo);
  const auto cut = write_packet(room, proto::icmp, std::span(message).first(7), a4, b4);
  REQUIRE(cut.has_value());
  CHECK(why(parse_echo(*parse(*cut, verify::yes), verify::yes)) == error::truncated);
  const auto udp = write_packet(room, proto::udp, message, a4, b4);
  REQUIRE(udp.has_value());
  CHECK(why(parse_echo(*parse(*udp, verify::yes), verify::yes)) == error::other_protocol);
}

TEST_CASE("ip: quoted_echo reads the ping in an ICMP error, and nothing where there is none") {
  const bytes quoted{std::byte{8},    std::byte{0},    std::byte{0},
                     std::byte{0},    std::byte{0x7a}, std::byte{0x11},
                     std::byte{0x01}, std::byte{0x02}, std::byte{5}};
  icmp::error_info what{};
  what.protocol = proto::icmp;
  what.transport = std::span(quoted).first(8);
  const auto ping = quoted_echo(what);
  REQUIRE(ping.has_value());
  CHECK(ping->request);
  CHECK_EQ(ping->id, 0x7a11);
  CHECK_EQ(ping->sequence, 0x0102);
  CHECK(ping->data.empty());

  bytes answer = quoted;
  answer[0] = std::byte{icmp::echo_reply};
  what.transport = answer;
  const auto reply = quoted_echo(what);
  REQUIRE(reply.has_value());
  CHECK(!reply->request);
  CHECK(std::ranges::equal(reply->data, std::span(answer).subspan(8)));

  answer[0] = std::byte{13}; // a timestamp has an id, too, and is no ping
  CHECK(!quoted_echo(what).has_value());
  what.transport = quoted;
  what.protocol = proto::udp;
  CHECK(!quoted_echo(what).has_value());
  const bytes cut(quoted.begin(), quoted.begin() + 7);
  what.protocol = proto::icmp;
  what.transport = cut;
  CHECK(!quoted_echo(what).has_value());
}

TEST_CASE("ip: an echo's checksum is made here even if the device makes those of UDP and TCP") {
  bytes room(100);
  const auto sent = write_echo(room, {.data = numbers(9)}, a4, b4, {.offload = offload::yes});
  REQUIRE(sent.has_value());
  CHECK(parse_echo(*parse(*sent, verify::yes), verify::yes).has_value());
}

TEST_CASE(
    "ip: write_reply answers a neighbor solicitation over itself, and one who has no address") {
  constexpr io::mac_address mac{{2, 0, 0, 0, 0, 0x20}};
  for (const auto& from : {b6, io::ipv6_address::any()}) {
    bytes room(v6::header_size + 32);
    bytes question(32);
    question.resize(icmp6::nd::write_ns(question, a6, nullptr));
    const auto group = io::ipv6_address::solicited_node(a6);
    icmp6::seal(from, group, question);
    const auto packet = write_packet(room, v6::next::icmp6, question, from, group, {.ttl = 255});
    REQUIRE(packet.has_value());
    const auto outer = v6::parse(*packet);
    REQUIRE(outer.has_value());
    const auto asked = icmp6::nd::parse_ns(outer->h, outer->payload);
    REQUIRE(asked.has_value());

    const auto answer = icmp6::nd::write_reply(room, *asked, outer->h.source, mac);
    REQUIRE(answer.has_value());
    const auto back = v6::parse(*answer);
    REQUIRE(back.has_value());
    CHECK(back->h.source == a6);
    CHECK(back->h.destination == (from.is_any() ? io::ipv6_address::all_nodes() : from));
    CHECK_EQ(back->h.hop_limit, 255);
    CHECK_EQ(icmp6::verify(back->h.source, back->h.destination, back->payload), 0);
    const auto said = icmp6::nd::parse_na(back->h, back->payload);
    REQUIRE(said.has_value());
    CHECK(said->target == a6);
    CHECK_EQ(said->solicited, !from.is_any());
    CHECK(said->override_flag);
  }
  bytes small(v6::header_size + 31);
  CHECK(why(icmp6::nd::write_reply(small, {.target = a6, .opts = {}}, b6, mac)) == error::no_room);
}

TEST_CASE("ip: can_answer refuses every source that no other machine can have") {
  const interface_config net{.address = a4, .prefix_length = 24, .gateway = {}};
  CHECK(net.can_answer(b4));
  CHECK(net.can_answer(io::ipv4_address::from_octets(223, 255, 255, 255)));
  CHECK(net.can_answer(io::ipv4_address::from_octets(1, 0, 0, 0)));
  for (const auto no :
       {io::ipv4_address{}, io::ipv4_address::from_octets(0, 255, 255, 255),
        io::ipv4_address::from_octets(127, 0, 0, 1), io::ipv4_address::from_octets(224, 0, 0, 0),
        io::ipv4_address::from_octets(192, 168, 1, 255),
        io::ipv4_address::from_octets(255, 255, 255, 255), a4})
    CHECK(!net.can_answer(no));

  CHECK(v6::can_answer(b6, a6));
  constexpr auto mapped = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0xffff, 0xc0a8, 0x0107);
  constexpr auto loopback = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
  for (const auto& no :
       {io::ipv6_address::any(), io::ipv6_address::all_nodes(), loopback, mapped, a6})
    CHECK(!v6::can_answer(no, a6));
}
