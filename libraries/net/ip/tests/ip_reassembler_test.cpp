// The reassembler of both families and the table under it: what makes a packet whole, what spoils
// it, how long it is waited for, and who goes when all places are taken.
#include <vtr/ip/packet.hpp>
#include <vtr/ip/reassembler.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <vector>

using namespace vtr;
using namespace vtr::ip;
using time::instant;
using time::seconds;

namespace {
using bytes = std::vector<std::byte>;

constexpr auto me4 = io::ipv4_address::from_octets(192, 168, 1, 20);
constexpr auto me6 = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20);
io::ipv4_address peer4(std::uint8_t last) {
  return io::ipv4_address::from_octets(192, 168, 1, last);
}
io::ipv6_address peer6(std::uint8_t last) {
  return io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, last);
}
bytes numbers(std::size_t size, unsigned seed = 0) {
  bytes out(size);
  for (std::size_t i = 0; i < size; ++i)
    out[i] = static_cast<std::byte>(i * 7 + seed + (i >> 8));
  return out;
}

// Which part of a packet a piece is, and what its header says besides.
struct cut {
  std::uint16_t id = 1;
  std::uint8_t from = 7, tos = 0, ttl = 64, protocol = 200;
};

// Both families behind one pair of names, so that each case runs over both.
struct four {
  template <std::size_t Packets, std::size_t Bytes>
  using reassembler = ip::reassembler<Packets, Bytes>;
  static bytes piece(std::span<const std::byte> whole, std::size_t at, std::size_t size, cut c) {
    bytes packet(header_size + size);
    std::ranges::copy(whole.subspan(at, size), packet.begin() + header_size);
    write(packet, {.tos = c.tos,
                   .total_length = static_cast<std::uint16_t>(packet.size()),
                   .id = c.id,
                   .more_fragments = at + size < whole.size(),
                   .fragment_offset = static_cast<std::uint16_t>(at / 8),
                   .ttl = c.ttl,
                   .protocol = c.protocol,
                   .source = peer4(c.from),
                   .destination = me4});
    return packet;
  }
  static auto read(std::span<const std::byte> packet) { return parse(packet, verify::yes); }
  static std::uint8_t protocol(const header& h) { return h.protocol; }
  static std::uint8_t ttl(const header& h) { return h.ttl; }
  static std::uint8_t tos(const header& h) { return h.tos; }
};
struct six {
  template <std::size_t Packets, std::size_t Bytes>
  using reassembler = v6::reassembler<Packets, Bytes>;
  static bytes piece(std::span<const std::byte> whole, std::size_t at, std::size_t size, cut c) {
    bytes data(v6::fragment_header_size + size);
    v6::write_fragment_header(data, c.protocol, static_cast<std::uint16_t>(at / 8),
                              at + size < whole.size(), c.id);
    std::ranges::copy(whole.subspan(at, size), data.begin() + v6::fragment_header_size);
    bytes packet(v6::header_size + data.size());
    REQUIRE(write_packet(packet, v6::next::fragment, data, peer6(c.from), me6,
                         {.tos = c.tos, .ttl = c.ttl})
                .has_value());
    return packet;
  }
  static auto read(std::span<const std::byte> packet) { return v6::parse(packet); }
  static std::uint8_t protocol(const v6::header& h) { return h.next_header; }
  static std::uint8_t ttl(const v6::header& h) { return h.hop_limit; }
  static std::uint8_t tos(const v6::header& h) { return h.traffic_class; }
};

// Gives a piece of `whole` to `pieces`; the data of the packet that it completes, else nothing.
template <class Family, class Pieces>
bytes give(Pieces& pieces, const bytes& whole, std::size_t at, std::size_t size, instant now,
           cut c = {}) {
  const bytes packet = Family::piece(whole, at, size, c);
  const auto outer = Family::read(packet);
  REQUIRE(outer.has_value());
  const auto got = pieces.add(*outer, now);
  return got ? bytes(got->payload.begin(), got->payload.end()) : bytes{};
}

template <class Family>
void any_order() {
  const bytes whole = numbers(1000);
  std::vector<std::size_t> order{0, 1, 2, 3}; // pieces of 304 bytes, the last of 88
  do {
    typename Family::template reassembler<1, 1000> pieces;
    for (std::size_t i = 0; i < 4; ++i) {
      const std::size_t at = order[i] * 304;
      const auto got = give<Family>(pieces, whole, at, std::min<std::size_t>(304, 1000 - at), {});
      CHECK(got == (i == 3 ? whole : bytes{}));
    }
    CHECK_EQ(pieces.stats().whole, 1u);
  } while (std::ranges::next_permutation(order).found);
}

template <class Family>
void the_header() {
  typename Family::template reassembler<1, 1000> pieces;
  const bytes whole = numbers(1000);
  const bytes last = Family::piece(whole, 504, 496, {.tos = 0x20, .ttl = 9});
  CHECK(!pieces.add(*Family::read(last), {}).has_value());
  const bytes first = Family::piece(whole, 0, 504, {.tos = 0xb8, .ttl = 33});
  const auto got = pieces.add(*Family::read(first), {});
  REQUIRE(got.has_value());
  CHECK_EQ(Family::protocol(got->h), 200);
  CHECK_EQ(Family::ttl(got->h), 33);
  CHECK_EQ(Family::tos(got->h), 0xb8);
  // It is a packet like any other, that can be read, kept and carried on.
  CHECK(carried_by(*got, 200).has_value());

  // What was never cut comes back as it is.
  bytes room(100);
  const auto small = write_packet(room, 200, numbers(20), got->h.source, got->h.destination);
  REQUIRE(small.has_value());
  const auto same = pieces.add(*Family::read(*small), {});
  REQUIRE(same.has_value());
  CHECK(same->payload.data() == small->data() + (small->size() - 20));
}

template <class Family>
void overlaps_spoil() {
  typename Family::template reassembler<2, 1000> pieces;
  const bytes whole = numbers(1000), other = numbers(1000, 1);
  CHECK(give<Family>(pieces, whole, 0, 504, {}).empty());
  CHECK(give<Family>(pieces, whole, 0, 504, {}).empty()); // a repeat is harmless
  CHECK_EQ(pieces.stats().spoiled, 0u);
  CHECK(give<Family>(pieces, other, 496, 104, {}).empty()); // over its last 8 bytes
  CHECK_EQ(pieces.stats().spoiled, 1u);
  // All pieces again: they belong to a packet that is given up until its time is over.
  CHECK(give<Family>(pieces, whole, 0, 504, instant{} + seconds(59)).empty());
  CHECK(give<Family>(pieces, whole, 504, 496, instant{} + seconds(59)).empty());
  CHECK_EQ(pieces.stats().whole, 0u);
  // Then the number may be used again.
  CHECK(give<Family>(pieces, whole, 0, 504, instant{} + seconds(60)).empty());
  CHECK(give<Family>(pieces, whole, 504, 496, instant{} + seconds(60)) == whole);
  CHECK_EQ(pieces.stats().timed_out, 0u); // a spoiled one is not counted twice
}

template <class Family>
void sixty_seconds() {
  typename Family::template reassembler<1, 1000> pieces;
  const bytes whole = numbers(1000);
  const instant start = instant{} + seconds(5);
  const auto last_ns = time::duration{59'999'999'999};
  CHECK(give<Family>(pieces, whole, 0, 504, start).empty());
  CHECK(give<Family>(pieces, whole, 504, 496, start + last_ns) == whole);
  CHECK(give<Family>(pieces, whole, 0, 504, start).empty());
  CHECK(give<Family>(pieces, whole, 504, 496, start + seconds(60)).empty()); // starts it anew
  CHECK_EQ(pieces.stats().timed_out, 1u);
  CHECK(give<Family>(pieces, whole, 0, 504, start + seconds(119)) == whole);
}

template <class Family>
void strangers() {
  const bytes whole = numbers(1000);
  typename Family::template reassembler<4, 1000> pieces;
  instant now{};
  const auto begin = [&](std::uint8_t from, std::uint16_t id) {
    now = now + seconds(1);
    CHECK(give<Family>(pieces, whole, 0, 504, now, {.id = id, .from = from}).empty());
  };
  const auto ends = [&](std::uint8_t from, std::uint16_t id) {
    return give<Family>(pieces, whole, 504, 496, now, {.id = id, .from = from}) == whole;
  };
  // One source with many: it has half of the places, and loses its own oldest from then on.
  begin(1, 1);
  begin(2, 1);
  for (std::uint16_t id = 1; id <= 50; ++id)
    begin(9, id);
  CHECK_EQ(pieces.stats().evicted, 48u);
  CHECK(ends(1, 1));
  CHECK(ends(2, 1));
  CHECK(ends(9, 50));
  CHECK(ends(9, 49));
  CHECK(!ends(9, 48));
}
template <class Family>
void the_oldest_goes() {
  const bytes whole = numbers(1000);
  typename Family::template reassembler<4, 1000> pieces;
  for (std::uint8_t from = 1; from <= 5; ++from)
    CHECK(give<Family>(pieces, whole, 0, 504, instant{} + seconds(from), {.from = from}).empty());
  CHECK_EQ(pieces.stats().evicted, 1u);
  for (std::uint8_t from = 2; from <= 5; ++from)
    CHECK(give<Family>(pieces, whole, 504, 496, instant{} + seconds(6), {.from = from}) == whole);
}

template <class Family>
void size_limit() {
  const bytes whole = numbers(1008);
  typename Family::template reassembler<1, 1000> pieces;
  CHECK(give<Family>(pieces, whole, 0, 504, {}).empty());
  CHECK(give<Family>(pieces, whole, 504, 504, {}).empty());
  CHECK_EQ(pieces.stats().spoiled, 1u);
}

// A router that was full marks one piece (3); the others say that their sender knows the marks.
template <class Family>
void marks() {
  const bytes whole = numbers(1000);
  const auto both = [&](std::uint8_t first, std::uint8_t second) -> int {
    typename Family::template reassembler<1, 1000> pieces;
    (void)give<Family>(pieces, whole, 0, 504, {}, {.tos = first});
    const bytes last = Family::piece(whole, 504, 496, {.tos = second});
    const auto got = pieces.add(*Family::read(last), {});
    return got ? Family::tos(got->h) : -1;
  };
  CHECK_EQ(both(0xb8 | 2, 2), 0xb8 | 2);
  CHECK_EQ(both(0xb8 | 2, 3), 0xb8 | 3);
  CHECK_EQ(both(3, 2), 3);
  CHECK_EQ(both(0, 3), -1); // RFC 3168 5.3: dropped
}

// A store that refuses, and counts what it has given and got back.
struct counted {
  struct buffer {
    std::vector<std::byte>* memory;
  };
  std::vector<std::byte>* memory;
  int* out;
  bool* empty;
  std::optional<buffer> acquire(std::size_t /*place*/) noexcept {
    if (*empty)
      return std::nullopt;
    ++*out;
    return buffer{memory};
  }
  std::span<std::byte> bytes(buffer& b) noexcept { return *b.memory; }
  void release(buffer&) noexcept { --*out; }
};
} // namespace

TEST_CASE("ip: the pieces of a packet make it whole in every order, in both families") {
  any_order<four>();
  any_order<six>();
}

TEST_CASE("ip: a whole packet has the first piece's header, and one never cut comes back as is") {
  the_header<four>();
  the_header<six>();
}

TEST_CASE("ip: pieces that overlap spoil their packet until its time is over (RFC 5722)") {
  overlaps_spoil<four>();
  overlaps_spoil<six>();
}

TEST_CASE("ip: a packet's pieces are waited for 60 seconds from the first") {
  sixty_seconds<four>();
  sixty_seconds<six>();
}

TEST_CASE("ip: a source that has half of the places loses its own oldest packet") {
  strangers<four>();
  strangers<six>();
}

TEST_CASE("ip: with every place taken by another source the packet that began first goes") {
  the_oldest_goes<four>();
  the_oldest_goes<six>();
}

TEST_CASE("ip: a packet with more data than its place holds is given up") {
  size_limit<four>();
  size_limit<six>();
}

TEST_CASE("ip: a router's mark on one piece is on the whole packet (RFC 3168 5.3)") {
  marks<four>();
  marks<six>();
}

TEST_CASE("ip: pieces are told apart by source, number, and in IPv4 the protocol") {
  const bytes whole = numbers(1000);
  reassembler<4, 1000> pieces;
  CHECK(give<four>(pieces, whole, 0, 504, {}).empty());
  CHECK(give<four>(pieces, whole, 504, 496, {}, {.id = 2}).empty());
  CHECK(give<four>(pieces, whole, 504, 496, {}, {.from = 8}).empty());
  CHECK(give<four>(pieces, whole, 504, 496, {}, {.protocol = 201}).empty());
  CHECK(give<four>(pieces, whole, 504, 496, {}) == whole);
}

TEST_CASE("ip: a piece with a source route is refused, for the whole packet would not show it") {
  bytes packet(header_size + 4 + 8);
  packet[20] = std::byte{131};
  packet[21] = std::byte{3};
  write(packet, {.header_length = 24,
                 .total_length = static_cast<std::uint16_t>(packet.size()),
                 .more_fragments = true,
                 .protocol = 200,
                 .source = peer4(7),
                 .destination = me4});
  reassembler<1, 100> pieces;
  CHECK(!pieces.add(*parse(packet, verify::yes), {}).has_value());
  CHECK_EQ(pieces.stats().refused, 1u);
}

TEST_CASE("ip: the first IPv6 piece holds every header, and neighbor discovery is never cut") {
  const auto refused = [](const bytes& whole, std::size_t first, std::uint8_t protocol) {
    v6::reassembler<1, 200> pieces;
    (void)give<six>(pieces, whole, 0, first, {}, {.protocol = protocol});
    return pieces.stats().refused == 1;
  };
  const bytes data(64);
  CHECK(refused(data, 16, v6::next::tcp)); // 20 bytes are its header
  CHECK(!refused(data, 24, v6::next::tcp));
  CHECK(!refused(data, 8, v6::next::udp));
  bytes message(64);
  message[0] = std::byte{128}; // a ping
  CHECK(!refused(message, 8, v6::next::icmp6));
  for (const int type : {133, 137}) {
    message[0] = static_cast<std::byte>(type);
    CHECK(refused(message, 8, v6::next::icmp6)); // RFC 6980 5
  }
  for (const int type : {132, 138}) {
    message[0] = static_cast<std::byte>(type);
    CHECK(!refused(message, 8, v6::next::icmp6));
  }
  bytes options(64);
  options[0] = std::byte{v6::next::udp};
  options[1] = std::byte{1}; // 16 bytes, of which 8 are here
  CHECK(refused(options, 8, v6::next::destination));
  CHECK(refused(data, 8, v6::next::hop_by_hop)); // which stands before the fragment header only
}

TEST_CASE("ip: the table gives each buffer back once, and says when the next packet's time ends") {
  using table = fragment_table<io::ipv4_address, counted>;
  bytes memory(24);
  int out = 0;
  bool empty = false;
  std::vector<table::place> places(2);
  table pieces(places, seconds(10), 8, counted{&memory, &out, &empty});
  CHECK(pieces.next_deadline() == instant::max());
  const table::key who{peer4(7), me4, 1, 17};
  const bytes data = numbers(16);
  const auto half = std::span(data).first(8);

  empty = true;
  CHECK(pieces.add(who, 0, half, true, {}).result == piece_result::no_memory);
  CHECK(pieces.next_deadline() == instant::max()); // and takes no place
  empty = false;

  auto got = pieces.add(who, 0, half, true, {});
  CHECK(got.result == piece_result::waiting);
  CHECK(got.begun);
  CHECK_EQ(out, 1);
  CHECK(pieces.next_deadline() == instant{} + seconds(10));
  got = pieces.add(who, 8, std::span(data).last(8), false, instant{} + seconds(3));
  REQUIRE(got.result == piece_result::whole);
  CHECK(!got.begun);
  CHECK_EQ(got.at->pieces.payload_length(), 16u);
  CHECK(std::ranges::equal(pieces.bytes(*got.at).subspan(8, 16), data));
  pieces.drop(*got.at);
  CHECK_EQ(out, 0);
  CHECK(pieces.next_deadline() == instant::max());

  // Spoiled: the memory goes back at once, the place when its time is over.
  (void)pieces.add(who, 0, half, true, {});
  got = pieces.add(who, 0, std::span(data).last(8), true, {});
  CHECK(got.result == piece_result::spoiled);
  CHECK(got.why == fragment_tracker::result::overlap);
  CHECK_EQ(out, 0);
  CHECK(pieces.add(who, 8, half, false, {}).result == piece_result::late);
  CHECK(pieces.next_expired(instant{} + seconds(9)) == nullptr);
  auto* const over = pieces.next_expired(instant{} + seconds(10));
  REQUIRE(over != nullptr);
  CHECK(over->who == who);
  pieces.drop(*over);
  CHECK_EQ(out, 0);
  CHECK(pieces.next_expired(instant{} + seconds(10)) == nullptr);
}

TEST_CASE("ip: a table without places, or with buffers below the headroom, keeps nothing") {
  using table = fragment_table<io::ipv4_address, counted>;
  bytes memory(7);
  int out = 0;
  bool empty = false;
  const bytes data(8);
  table none({}, seconds(10), 8, counted{&memory, &out, &empty});
  CHECK(none.add({}, 0, data, true, {}).result == piece_result::no_memory);
  std::vector<table::place> places(1);
  table small(places, seconds(10), 8, counted{&memory, &out, &empty});
  CHECK(small.add({}, 0, data, true, {}).result == piece_result::no_memory);
  CHECK_EQ(out, 0);
  CHECK(small.next_deadline() == instant::max());
}
