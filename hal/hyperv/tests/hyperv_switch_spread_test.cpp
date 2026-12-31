// The simulated switch's way of spreading frames (testing/switch_spread.hpp), without a host:
// Microsoft's published values of the hash, the channel of each kind of frame, and each way in
// which a table is none or is not obeyed.
#include "hand_guest.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>
#include <vtr/hyperv/testing/switch_spread.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using model::ipv4_frame;
using model::parameters;
using spread_type = vtr::hyperv::testing::switch_spread;

const std::vector<bool> four_open(4, true);
const std::vector<std::uint32_t> four = {0, 1, 2, 3};

std::string wrong(spread_type& spread, const std::vector<std::byte>& value,
                  const std::vector<bool>& open = four_open) {
  const char* const said = spread.take(value, open);
  return said == nullptr ? "taken" : said;
}
spread_type hashing(std::uint32_t kinds) {
  spread_type out;
  CHECK_EQ(wrong(out, parameters(four, kinds)), std::string("taken"));
  return out;
}
constexpr std::uint8_t tcp = 6, udp = 17;
constexpr std::array<std::uint8_t, 4> source = {66, 9, 149, 187}, destination = {161, 142, 100, 80};
constexpr std::uint32_t with_ports = 0x51ccc178, without = 0x323e8fc2; // of these two, published

vtr::hyperv::testing::frame_bytes ipv6_frame(std::uint8_t protocol) {
  // 3ffe:2501:200:1fff::7 port 2794 to 3ffe:2501:200:3::1 port 1766
  vtr::hyperv::testing::frame_bytes out(74);
  vtr::store_be16(out, 12, 0x86dd);
  out[14] = std::byte{0x60};
  out[20] = std::byte{protocol};
  const std::array<std::uint16_t, 16> addresses = {0x3ffe, 0x2501, 0x200, 0x1fff, 0, 0, 0, 7,
                                                   0x3ffe, 0x2501, 0x200, 3,      0, 0, 0, 1};
  for (std::size_t i = 0; i < addresses.size(); ++i)
    vtr::store_be16(out, 22 + 2 * i, addresses[i]);
  vtr::store_be16(out, 54, 2794);
  vtr::store_be16(out, 56, 1766);
  return out;
}
} // namespace

TEST_CASE("switch_spread: the published values of the hash come out") {
  const spread_type spread = hashing(model::tcp_kinds);
  CHECK_EQ(spread.hash(ipv4_frame(tcp, source, 2794, destination, 1766)).value_or(0), with_ports);
  CHECK_EQ(spread.hash(ipv4_frame(1, source, 2794, destination, 1766)).value_or(0), without);
  CHECK_EQ(spread.hash(ipv6_frame(tcp)).value_or(0), 0x40207d3du);
  CHECK_EQ(spread.hash(ipv6_frame(1)).value_or(0), 0x2cc18cd5u);
}

TEST_CASE("switch_spread: a tag is passed over, and a fragment has no ports") {
  const spread_type spread = hashing(model::tcp_kinds);
  auto tagged = ipv4_frame(tcp, source, 2794, destination, 1766);
  const std::array<std::byte, 4> tag = {std::byte{0x81}, {}, {}, std::byte{5}};
  tagged.insert(tagged.begin() + 12, tag.begin(), tag.end());
  CHECK_EQ(spread.hash(tagged).value_or(0), with_ports);
  for (const int field : {0x2000, 0x0001, 0x3fff})
    CHECK_EQ(spread
                 .hash(ipv4_frame(tcp, source, 2794, destination, 1766,
                                  static_cast<std::uint16_t>(field)))
                 .value_or(0),
             without);
  // "Do not fragment" makes none of it.
  CHECK_EQ(spread.hash(ipv4_frame(tcp, source, 2794, destination, 1766, 0x4000)).value_or(0),
           with_ports);
}

TEST_CASE("switch_spread: only the kinds that the guest named are hashed") {
  const auto segment = ipv4_frame(tcp, source, 2794, destination, 1766);
  CHECK_EQ(hashing(spread_type::tcp_ipv4).hash(segment).value_or(0), with_ports);
  CHECK_EQ(hashing(spread_type::ipv4).hash(segment).value_or(0), without);
  CHECK(!hashing(spread_type::tcp_ipv6 | spread_type::ipv6).hash(segment).has_value());
  CHECK(!hashing(spread_type::tcp_ipv4 | spread_type::ipv4).hash(ipv6_frame(tcp)).has_value());
  auto arp = segment;
  arp[13] = std::byte{6};
  CHECK(!hashing(model::tcp_kinds).hash(arp).has_value());
  CHECK(!hashing(model::tcp_kinds).hash(std::span(segment).first(20)).has_value());
}

TEST_CASE("switch_spread: UDP by its ports, as asked, or never") {
  const auto datagram = ipv4_frame(udp, source, 2794, destination, 1766);
  spread_type plain = hashing(model::tcp_kinds), named = hashing(0xd700);
  // As the real one does it, asked or not.
  CHECK_EQ(plain.hash(datagram).value_or(0), with_ports);
  CHECK_EQ(plain.hash(ipv6_frame(udp)).value_or(0), 0x40207d3du);
  plain.udp = named.udp = spread_type::udp_hash::as_asked;
  CHECK_EQ(plain.hash(datagram).value_or(0), without);
  CHECK_EQ(named.hash(datagram).value_or(0), with_ports);
  plain.udp = named.udp = spread_type::udp_hash::by_addresses;
  CHECK_EQ(plain.hash(datagram).value_or(0), without);
  CHECK_EQ(named.hash(datagram).value_or(0), without);
}

TEST_CASE("switch_spread: what it can do is said as the real one says it") {
  spread_type spread;
  // Byte for byte what Windows build 26300 answered.
  const std::array<unsigned, 18> real = {0x88, 2, 18, 0,  1, 3, 0, 0,    1,
                                         0,    0, 0,  64, 0, 0, 0, 0x80, 0};
  const auto said = spread.capabilities();
  for (std::size_t i = 0; i < real.size(); ++i)
    CHECK_EQ(std::to_integer<unsigned>(said[i]), real[i]);
  spread.names_udp = true;
  CHECK_EQ(std::to_integer<unsigned>(spread.capabilities()[5]), 0x1bu);
}

TEST_CASE("switch_spread: the table's entry says the channel, and nothing else does") {
  spread_type spread;
  const auto segment = ipv4_frame(tcp, source, 2794, destination, 1766); // its hash ends in 0x78
  CHECK_EQ(spread.channel_of(segment), 0u);                              // no table yet
  std::vector<std::uint32_t> table(128, 1);
  table[0x78] = 3;
  table[0x79] = 2;
  CHECK_EQ(wrong(spread, parameters(table, model::tcp_kinds)), std::string("taken"));
  CHECK_EQ(spread.channel_of(segment), 3u);
  auto arp = segment;
  arp[13] = std::byte{6};
  CHECK_EQ(spread.channel_of(arp), 0u);

  spread.obeys = spread_type::obedience::first_channel;
  CHECK_EQ(spread.channel_of(segment), 0u);
  spread.obeys = spread_type::obedience::next_entry;
  CHECK_EQ(spread.channel_of(segment), 2u);
  spread.obeys = spread_type::obedience::table;
  spread.stray_every = 3;
  std::vector<std::uint32_t> went(6);
  for (std::uint32_t& each : went)
    each = spread.channel_of(segment);
  CHECK(went == std::vector<std::uint32_t>({3, 3, 1, 3, 3, 1}));

  // Hashing off: as before the first table.
  CHECK_EQ(wrong(spread, parameters(table, model::tcp_kinds, 0x10)), std::string("taken"));
  CHECK(!spread.hashing && spread.table.empty());
  CHECK_EQ(spread.channel_of(segment), 0u);
}

TEST_CASE("switch_spread: parameters that are none change nothing") {
  spread_type spread = hashing(model::tcp_kinds);
  const std::string none = "a table for receiving that is none",
                    size = "a table for receiving of a wrong size",
                    keyless = "a table for receiving without its key";
  const auto good = parameters(four, model::tcp_kinds);
  const auto with = [&](std::size_t at, std::uint16_t value) {
    auto out = good;
    vtr::store_le16(out, at, value);
    return out;
  };
  CHECK_EQ(wrong(spread, {}), none);
  CHECK_EQ(wrong(spread, std::vector(good.begin(), good.begin() + 39)), none);
  CHECK_EQ(wrong(spread, with(0, 0x0288)), none); // another object
  CHECK_EQ(wrong(spread, with(0, 0x0189)), none); // an older revision
  CHECK_EQ(wrong(spread, with(2, 36)), none);
  CHECK_EQ(wrong(spread, with(8, 0x1702)),
           std::string("a table for receiving with an unknown hash"));
  for (const int bytes : {0, 12, 15})
    CHECK_EQ(wrong(spread, with(12, static_cast<std::uint16_t>(bytes))), size);
  // Whole and sound, but twice as long as the host said that it takes.
  CHECK_EQ(wrong(spread, parameters(std::vector<std::uint32_t>(256), model::tcp_kinds)), size);
  CHECK_EQ(wrong(spread, with(16, 39)), size);  // in the head
  CHECK_EQ(wrong(spread, with(16, 81)), size);  // the last bytes are past the end
  CHECK_EQ(wrong(spread, with(16, 999)), size); // all of it is
  CHECK_EQ(wrong(spread, with(20, 16)), keyless);
  CHECK_EQ(wrong(spread, with(24, 57)), keyless);
  const std::string closed = "a table for receiving that names a channel which is not open";
  CHECK_EQ(wrong(spread, parameters({0, 4}, model::tcp_kinds)), closed);
  CHECK_EQ(wrong(spread, good, {true, true, false, true}), closed);
  CHECK(spread.hashing && spread.table == four);
}

TEST_CASE("switch_spread: a host that does not know UDP's kinds refuses them") {
  spread_type spread;
  const auto plain = parameters(four, model::tcp_kinds), named = parameters(four, 0x4000),
             six = parameters(four, 0x8000);
  CHECK(!spread.refuses(named));
  spread.takes_udp = false;
  CHECK(!spread.refuses(plain));
  CHECK(spread.refuses(named));
  CHECK(spread.refuses(six));
}
