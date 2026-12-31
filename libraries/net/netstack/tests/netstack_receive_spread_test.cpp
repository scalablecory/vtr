// receive_spread: the hash against Microsoft's published values and against the plain way, and
// which core `steer` names by it.
#include "plain_toeplitz.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/io/address.hpp>
#include <vtr/net/receive_spread.hpp>
#include <vtr/net/steering.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::receive_spread;
using net::steer_to;

namespace {
using bytes = std::vector<std::byte>;

template <class... Value>
constexpr std::array<std::byte, sizeof...(Value)> these(Value... value) noexcept {
  return {static_cast<std::byte>(value)...};
}

// Microsoft Learn, "Verifying the RSS Hash Calculation".
constexpr receive_spread::key_type published_key =
    these(0x6d, 0x5a, 0x56, 0xda, 0x25, 0x5b, 0x0e, 0xc2, 0x41, 0x67, 0x25, 0x3d, 0x43, 0xa3, 0x8f,
          0xb0, 0xd0, 0xca, 0x2b, 0xcb, 0xae, 0x7b, 0x30, 0xb4, 0x77, 0xcb, 0x2d, 0xa3, 0x80, 0x30,
          0xf2, 0x0c, 0x6a, 0x42, 0xb7, 0x3b, 0xbe, 0xac, 0x01, 0xfa);

std::uint32_t by_text(const receive_spread& rule, const char* source, std::uint16_t source_port,
                      const char* destination, std::uint16_t destination_port) {
  const auto from = io::parse_ipv6(source), to = io::parse_ipv6(destination);
  VTR_ASSERT(from && to);
  return rule.hash(reinterpret_cast<const std::byte*>(from->bytes.data()),
                   reinterpret_cast<const std::byte*>(to->bytes.data()), 16, source_port,
                   destination_port);
}

struct draws {
  random::seeded_source source{0x5ea1};
  std::uint64_t operator()() { return random::make_key(source).k0; }
  void fill(std::span<std::byte> out) {
    for (std::byte& each : out)
      each = static_cast<std::byte>((*this)() & 0xff);
  }
};

void put16(bytes& to, std::size_t at, unsigned value) {
  to[at] = static_cast<std::byte>(value >> 8);
  to[at + 1] = static_cast<std::byte>(value & 0xff);
}

struct flow {
  std::array<std::byte, 4> theirs = these(192, 0, 2, 9), ours = these(192, 0, 2, 1);
  std::uint16_t their_port = 40000, our_port = 80;
  std::uint8_t protocol = 6;
  std::uint16_t fragment = 0;
};
bytes ipv4_datagram(const flow& of, bool from_us) {
  bytes out(28);
  out[0] = std::byte{0x45};
  put16(out, 6, of.fragment);
  out[9] = static_cast<std::byte>(of.protocol);
  std::memcpy(&out[12], (from_us ? of.ours : of.theirs).data(), 4);
  std::memcpy(&out[16], (from_us ? of.theirs : of.ours).data(), 4);
  put16(out, 20, from_us ? of.our_port : of.their_port);
  put16(out, 22, from_us ? of.their_port : of.our_port);
  return out;
}
bytes on_ethernet(const bytes& datagram, unsigned type = 0x0800) {
  bytes out(14);
  put16(out, 12, type);
  out.insert(out.end(), datagram.begin(), datagram.end());
  return out;
}
bytes frame_of(const flow& of) { return on_ethernet(ipv4_datagram(of, false)); }

} // namespace

TEST_CASE("receive_spread: the published values for IPv4 come out") {
  const receive_spread rule(published_key, 4);
  struct {
    std::array<std::byte, 4> source;
    std::uint16_t source_port;
    std::array<std::byte, 4> destination;
    std::uint16_t destination_port;
    std::uint32_t hash;
  } const published[] = {
      {these(66, 9, 149, 187), 2794, these(161, 142, 100, 80), 1766, 0x51ccc178},
      {these(199, 92, 111, 2), 14230, these(65, 69, 140, 83), 4739, 0xc626b0ea},
      {these(24, 19, 198, 95), 12898, these(12, 22, 207, 184), 38024, 0x5c2b394a},
      {these(38, 27, 205, 30), 48228, these(209, 142, 163, 6), 2217, 0xafc7327f},
      {these(153, 39, 163, 191), 44251, these(202, 188, 127, 2), 1303, 0x10e828a2},
  };
  for (const auto& each : published)
    CHECK_EQ(rule.hash(each.source.data(), each.destination.data(), 4, each.source_port,
                       each.destination_port),
             each.hash);
}

TEST_CASE("receive_spread: the published values for IPv6 come out") {
  const receive_spread rule(published_key, 4);
  CHECK_EQ(by_text(rule, "3ffe:2501:200:1fff::7", 2794, "3ffe:2501:200:3::1", 1766), 0x40207d3du);
  CHECK_EQ(by_text(rule, "3ffe:501:8::260:97ff:fe40:efab", 14230, "ff02::1", 4739), 0xdde51bbfu);
  CHECK_EQ(by_text(rule, "3ffe:1900:4545:3:200:f8ff:fe21:67cf", 44251, "fe80::200:f8ff:fe21:67cf",
                   38024),
           0x02d1feefu);
}

TEST_CASE("receive_spread: any key and input hash as the plain way has it") {
  draws draw;
  for (int round = 0; round < 500; ++round) {
    receive_spread::key_type key;
    draw.fill(key);
    const receive_spread rule(key, 3);
    const std::size_t alen = round % 2 == 0 ? 4 : 16;
    bytes input(2 * alen + 4);
    draw.fill(input);
    const auto port = [&](std::size_t at) {
      return static_cast<std::uint16_t>(std::to_integer<unsigned>(input[at]) << 8 |
                                        std::to_integer<unsigned>(input[at + 1]));
    };
    CHECK_EQ(rule.hash(input.data(), input.data() + alen, alen, port(2 * alen), port(2 * alen + 2)),
             net::testing::plain_toeplitz(key, input));
  }
}

TEST_CASE("receive_spread: a frame's core is the one at the entry that a card chooses") {
  // As a card does it: the plain hash of what is in the frame, and its lowest bits.
  draws draw;
  for (const std::size_t entries : {std::size_t{16}, std::size_t{64}, std::size_t{128}})
    for (const int count : {2, 3, 4, 8}) {
      const auto cores = static_cast<std::uint16_t>(count);
      receive_spread::key_type key;
      draw.fill(key);
      const receive_spread rule(key, cores, entries);
      CHECK_EQ(rule.entries(), entries);
      CHECK(rule.key() == key);
      for (int i = 0; i < 100; ++i) {
        flow of;
        draw.fill(of.theirs);
        of.their_port = static_cast<std::uint16_t>(draw());
        // Of TCP every port of ours, those that a core opens a connection from too.
        of.our_port = static_cast<std::uint16_t>(draw() % 2 == 0 ? 443 : 49152 + draw() % 16384);
        const bytes frame = frame_of(of);
        const std::uint32_t hash =
            net::testing::plain_toeplitz(key, std::span(frame).subspan(14 + 12, 12));
        const auto got = net::steer(rule, frame);
        CHECK(got.to == steer_to::owner);
        CHECK_EQ(got.core, rule.core_at(hash & (entries - 1)));
      }
    }
}

TEST_CASE("receive_spread: the table's entries go to all cores alike") {
  for (const int count : {1, 2, 3, 4, 5, 8, 16}) {
    const auto cores = static_cast<std::uint16_t>(count);
    const receive_spread rule(published_key, cores);
    std::vector<std::size_t> has(cores);
    for (std::size_t entry = 0; entry < rule.entries(); ++entry) {
      REQUIRE(rule.core_at(entry) < cores);
      ++has[rule.core_at(entry)];
    }
    const auto [least, most] = std::minmax_element(has.begin(), has.end());
    CHECK(*most - *least <= 1);
  }
}

TEST_CASE("receive_spread: by a drawn key ports that follow each other meet every entry") {
  draws any;
  int uneven = 0;
  for (std::uint64_t seed = 0; seed < 200; ++seed) {
    receive_spread::key_type key;
    REQUIRE(receive_spread::draw_key(random::seeded_source{seed}, key));
    CHECK(receive_spread::even(key));
    const receive_spread rule(key, 8);
    for (const std::size_t length : {std::size_t{4}, std::size_t{16}}) {
      std::array<std::byte, 16> theirs, ours;
      any.fill(theirs);
      any.fill(ours);
      const auto first = static_cast<unsigned>(any() & 0xfc00);
      const auto entries = [&](auto&& hash_of) {
        std::array<bool, receive_spread::most_entries> met{};
        for (unsigned i = 0; i < met.size(); ++i)
          met[hash_of(i) % met.size()] = true;
        return std::ranges::count(met, true);
      };
      // The ports of a client's connections, and those that one of eight cores opens its own from.
      CHECK_EQ(entries([&](unsigned i) {
                 return rule.hash(theirs.data(), ours.data(), length,
                                  static_cast<std::uint16_t>(first + i), 443);
               }),
               128);
      CHECK_EQ(entries([&](unsigned i) {
                 return rule.hash(theirs.data(), ours.data(), length, 5432,
                                  static_cast<std::uint16_t>(first + 5 + 8 * i));
               }),
               128);
    }
    receive_spread::key_type blind;
    any.fill(blind);
    uneven += !receive_spread::even(blind);
  }
  CHECK(uneven > 100); // what is drawn blindly seldom has it
}

namespace {
// The most of 128 connections that one core gets, whose ports begin at `first`.
unsigned fullest_of_128(const receive_spread& rule, std::size_t length, unsigned first,
                        unsigned apart) {
  const std::array<std::byte, 16> theirs{std::byte{10}}, ours{std::byte{192}};
  std::vector<unsigned> has(rule.cores());
  for (unsigned i = 0; i < 128; ++i)
    ++has[rule.core_at(rule.hash(theirs.data(), ours.data(), length,
                                 static_cast<std::uint16_t>(first + apart * i), 443))];
  return *std::ranges::max_element(has);
}
} // namespace

TEST_CASE("receive_spread: a client's connections come to all cores alike from any port on") {
  draws any;
  int uneven = 0; // by keys drawn blindly
  for (std::uint64_t seed = 0; seed < 100; ++seed) {
    receive_spread::key_type key, blind;
    REQUIRE(receive_spread::draw_key(random::seeded_source{seed}, key));
    any.fill(blind);
    for (const int count : {2, 4, 8}) {
      const auto cores = static_cast<std::uint16_t>(count);
      const receive_spread rule(key, cores), other(blind, cores);
      unsigned most = 0;
      // Each place in a row of 256, across the carry into the port's higher bits too.
      const auto from = static_cast<unsigned>(49152 + any() % 16000);
      for (const std::size_t length : {std::size_t{4}, std::size_t{16}})
        for (const unsigned apart : {1u, 2u})
          for (unsigned at = 0; at < 256; ++at)
            most = std::max(most, fullest_of_128(rule, length, from + at, apart));
      // Each whole block of the row gives each core one. The two cut ones at its ends give two.
      CHECK(most <= 128u / cores + 1);
      CHECK(receive_spread::even(key));
      uneven += fullest_of_128(other, 4, from, 1) * cores > 128 * 5 / 4;
    }
  }
  CHECK(uneven > 5);
}

TEST_CASE("receive_spread: a key is even only with the bits that the port's lowest ones meet") {
  receive_spread::key_type key;
  REQUIRE(receive_spread::draw_key(random::seeded_source{1}, key));
  // For IPv4 the lowest bit of the port and that of the entry meet at bit 110 of the key, and for
  // IPv6 at bit 302. A key without one of them can still be independent in seven bits.
  int without = 0;
  for (const std::size_t from : {std::size_t{110}, std::size_t{302}})
    for (std::size_t back = 0; back < 6; ++back) {
      const std::size_t bit = from - back;
      receive_spread::key_type other = key;
      other[bit / 8] ^= std::byte{0x80} >> (bit % 8);
      without += receive_spread::even(other);
    }
  CHECK_EQ(without, 0);
}

TEST_CASE(
    "receive_spread: no key comes from a source that fails, and one that repeats itself ends") {
  struct fails {
    int left;
    bool fill(std::span<std::byte> out) {
      std::ranges::fill(out, std::byte{0});
      return left-- > 0;
    }
  };
  receive_spread::key_type key;
  CHECK(!receive_spread::draw_key(fails{0}, key));
  CHECK(!receive_spread::draw_key(fails{5}, key));
  CHECK(receive_spread::draw_key(fails{10'000}, key));
  CHECK(!receive_spread::even(key));
}

TEST_CASE("receive_spread: a UDP port from 49152 on has one core for all peers, one below none") {
  const receive_spread rule(published_key, 4);
  for (const int number : {49152, 49153, 50003, 65535}) {
    const auto port = static_cast<std::uint16_t>(number);
    flow of{.our_port = port, .protocol = 17};
    for (of.their_port = 1000; of.their_port < 1100; ++of.their_port)
      CHECK_EQ(net::steer(rule, frame_of(of)).core, port % 4);
  }
  flow of{.our_port = 49151, .protocol = 17};
  std::array<int, 4> has{};
  for (of.their_port = 1000; of.their_port < 1100; ++of.their_port)
    ++has[net::steer(rule, frame_of(of)).core];
  for (const int each : has)
    CHECK(each > 0);
}

TEST_CASE("receive_spread: an ICMP error goes to the core of the flow that it quotes") {
  const receive_spread rule(published_key, 4);
  std::array<int, 4> has{};
  for (std::uint16_t port = 40000; port < 40064; ++port) {
    const flow of{.their_port = port};
    const bytes quoted = ipv4_datagram(of, true);
    bytes error(28);
    error[0] = std::byte{0x45};
    error[9] = std::byte{1};
    error[20] = std::byte{3};
    error.insert(error.end(), quoted.begin(), quoted.end());
    const auto got = net::steer(rule, on_ethernet(error));
    CHECK(got.to == steer_to::owner);
    CHECK_EQ(got.core, net::steer(rule, frame_of(of)).core);
    ++has[got.core];
  }
  for (const int each : has)
    CHECK(each > 0);
}

TEST_CASE("receive_spread: fragments go to core 0, and those of TCP nowhere") {
  const receive_spread rule(published_key, 4);
  for (std::uint8_t last = 1; last < 40; ++last) {
    flow of{.theirs = these(192, 0, 2, last), .protocol = 17, .fragment = 0x2000};
    const auto got = net::steer(rule, frame_of(of));
    CHECK(got.to == steer_to::owner);
    CHECK_EQ(got.core, 0);
    of.protocol = 6;
    CHECK(net::steer(rule, frame_of(of)).to == steer_to::drop);
  }
}

TEST_CASE("receive_spread: with one core every flow is its own") {
  const receive_spread rule(published_key, 1);
  CHECK(net::steer(rule, frame_of({})).to == steer_to::this_core);
}

TEST_CASE("receive_spread: a table of another length, or without a core, is refused") {
  const auto refused = [](auto call, const char* says) {
    const auto [ended, text] = testing::panics_with(call);
    return ended && text.find(says) != text.npos;
  };
  for (const std::size_t entries : {std::size_t{0}, std::size_t{100}, std::size_t{256}})
    CHECK(refused([&] { (void)receive_spread(published_key, 2, entries); }, "entries >= 1"));
  CHECK(refused([] { (void)receive_spread(published_key, 0); }, "cores >= 1"));
}
