#include <cstring>
#include <vector>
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

TEST_CASE("ip: wide and SIMD checksums fold like the bytewise one, at every length and offset") {
  std::vector<std::byte> d(70000 + 16);
  std::uint32_t x = 12345;
  for (auto& b : d) { // includes runs of 0xff, the case where carries pile up
    x = x * 1103515245 + 12345;
    b = (x >> 20) & 1 ? std::byte{0xff} : static_cast<std::byte>(x >> 24);
  }
  auto agree = [&](std::uint32_t start, std::span<const std::byte> s) {
    const auto ref = ip::checksum_fold(ip::detail::checksum_add_bytewise(start, s));
    bool ok = ip::checksum_fold(ip::detail::checksum_add_wide(start, s)) == ref;
#if VTR_IP_HAVE_SSE2
    ok &= ip::checksum_fold(ip::detail::checksum_add_sse2(start, s)) == ref;
#endif
#if VTR_IP_HAVE_NEON
    ok &= ip::checksum_fold(ip::detail::checksum_add_neon(start, s)) == ref;
#endif
    return ok && ip::checksum_fold(ip::checksum_add(start, s)) == ref;
  };
  bool ok = true;
  for (std::size_t n = 0; n <= 300; ++n)
    for (std::size_t off = 0; off < 16; ++off)
      ok &= agree(static_cast<std::uint32_t>(n * 977), std::span(d).subspan(off, n));
  for (std::size_t n : {1499u, 1500u, 32768u, 32769u, 65535u, 65536u, 70000u})
    for (std::size_t off : {0u, 1u, 7u})
      ok &= agree(0xfffe, std::span(d).subspan(off, n));
  // All 0xff (sums that are multiples of 0xffff) and all zero.
  std::vector<std::byte> ff(4096, std::byte{0xff}), zero(4096);
  ok &= agree(0, ff) && agree(0, zero) && agree(0xffff, zero);
  CHECK(ok);
  // Chained in even pieces, the same as the whole.
  const auto whole = ip::checksum_fold(ip::checksum_add(7, std::span(d).first(3001)));
  std::uint32_t s = 7;
  for (std::size_t at = 0; at < 3001; at += 100)
    s = ip::checksum_add(s, std::span(d).subspan(at, std::min<std::size_t>(100, 3001 - at)));
  CHECK_EQ(ip::checksum_fold(s), whole);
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

TEST_CASE("ip: a /31 and a /32 have no subnet broadcast, so neither host is taken for one") {
  for (const std::uint8_t last : {std::uint8_t{0}, std::uint8_t{1}}) { // a /31 (RFC 3021)
    const std::uint8_t other = last == 0 ? 1 : 0;
    const ip::interface_config c{io::ipv4_address::from_octets(10, 0, 0, last), 31, {}};
    CHECK(c.subnet_broadcast().is_broadcast());
    CHECK(c.on_link(io::ipv4_address::from_octets(10, 0, 0, other)));
  }
  const ip::interface_config alone{io::ipv4_address::from_octets(10, 0, 0, 1), 32, {}};
  CHECK(alone.subnet_broadcast().is_broadcast());
  const ip::interface_config four{io::ipv4_address::from_octets(10, 0, 0, 1), 30, {}};
  CHECK(four.subnet_broadcast() == io::ipv4_address::from_octets(10, 0, 0, 3));
}

#include <vtr/ip/reassembly.hpp>

namespace {
std::vector<std::byte> bytes_of(std::initializer_list<int> v) {
  std::vector<std::byte> r;
  for (int x : v)
    r.push_back(static_cast<std::byte>(x));
  return r;
}
std::vector<std::byte> pattern(std::size_t n, int seed) {
  std::vector<std::byte> r(n);
  for (std::size_t i = 0; i < n; ++i)
    r[i] = static_cast<std::byte>((i * 7 + static_cast<std::size_t>(seed)) & 0xff);
  return r;
}
} // namespace

TEST_CASE("ip: options are validated, unknown ones skipped, source routes flagged") {
  using V = ip::options_verdict;
  CHECK(ip::check_options({}) == V::ok);
  CHECK(ip::check_options(bytes_of({1, 1, 1, 0})) == V::ok);
  CHECK(ip::check_options(bytes_of({0, 0xff, 0xff, 0xff})) == V::ok);    // after EOL: ignored
  CHECK(ip::check_options(bytes_of({7, 7, 4, 0, 0, 0, 0, 0})) == V::ok); // record route
  CHECK(ip::check_options(bytes_of({0x99, 4, 1, 2})) == V::ok);          // unknown, well formed
  CHECK(ip::check_options(bytes_of({0x99, 1, 0, 0})) == V::malformed);   // length < 2
  CHECK(ip::check_options(bytes_of({0x99, 9, 0, 0})) == V::malformed);   // past the end
  CHECK(ip::check_options(bytes_of({1, 1, 1, 0x99})) == V::malformed);   // no length byte
  CHECK(ip::check_options(bytes_of({131, 7, 4, 10, 0, 0, 1, 0})) == V::source_route);
  CHECK(ip::check_options(bytes_of({1, 137, 7, 4, 10, 0, 0, 1})) == V::source_route);
}

TEST_CASE("ip: fragment tracker reassembles in any order") {
  const auto data = pattern(3000, 1);
  std::vector<std::byte> buf(4096);
  using R = ip::fragment_tracker::result;
  for (int order = 0; order < 3; ++order) {
    ip::fragment_tracker t;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> parts = {
        {0, 1480}, {1480, 1480}, {2960, 40}};
    if (order == 1)
      std::swap(parts[0], parts[2]);
    if (order == 2)
      std::swap(parts[1], parts[2]);
    R last = R::incomplete;
    for (std::size_t i = 0; i < parts.size(); ++i) {
      auto [off, len] = parts[i];
      last = t.add(buf, off, std::span(data).subspan(off, len), off + len < 3000);
      if (i + 1 < parts.size())
        CHECK(last == R::incomplete);
    }
    CHECK(last == R::complete);
    CHECK_EQ(t.payload_length(), 3000u);
    CHECK(std::memcmp(buf.data(), data.data(), 3000) == 0);
    CHECK(t.have_first());
  }
}

TEST_CASE("ip: fragment tracker rejects overlaps and contradictions, ignores duplicates") {
  const auto data = pattern(2000, 2);
  std::vector<std::byte> buf(2048);
  using R = ip::fragment_tracker::result;
  {
    ip::fragment_tracker t; // exact duplicate is harmless
    CHECK(t.add(buf, 0, std::span(data).first(800), true) == R::incomplete);
    CHECK(t.add(buf, 0, std::span(data).first(800), true) == R::incomplete);
    CHECK(t.add(buf, 800, std::span(data).subspan(800, 200), false) == R::complete);
  }
  {
    ip::fragment_tracker t; // same range, different bytes: an overlap attack
    CHECK(t.add(buf, 0, std::span(data).first(800), true) == R::incomplete);
    auto other = pattern(800, 9);
    CHECK(t.add(buf, 0, other, true) == R::overlap);
  }
  {
    ip::fragment_tracker t; // partial overlap
    CHECK(t.add(buf, 0, std::span(data).first(808), true) == R::incomplete);
    CHECK(t.add(buf, 800, std::span(data).subspan(800, 200), false) == R::overlap);
  }
  {
    ip::fragment_tracker t; // two different ends
    CHECK(t.add(buf, 800, std::span(data).subspan(800, 200), false) == R::incomplete);
    CHECK(t.add(buf, 1600, std::span(data).subspan(1600, 200), false) == R::inconsistent);
  }
  {
    ip::fragment_tracker t; // data past a known end
    CHECK(t.add(buf, 0, std::span(data).first(400), false) == R::complete);
    ip::fragment_tracker u;
    CHECK(u.add(buf, 8, std::span(data).first(400), false) == R::incomplete);
    CHECK(u.add(buf, 800, std::span(data).subspan(0, 8), true) == R::inconsistent);
  }
  {
    ip::fragment_tracker t; // non-final fragment not a multiple of 8, or too big
    CHECK(t.add(buf, 0, std::span(data).first(801), true) == R::inconsistent);
    CHECK(t.add(buf, 2040, std::span(data).first(16), true) == R::too_big);
  }
  {
    ip::fragment_tracker t; // too many disjoint pieces
    R r = R::incomplete;
    for (std::uint32_t i = 0; i < 9 && r == R::incomplete; ++i)
      r = t.add(buf, i * 16, std::span(data).first(8), true);
    CHECK(r == R::too_many_holes);
  }
}

TEST_CASE("ip: ICMP error parsing needs the quoted header and 8 bytes") {
  std::byte msg[8 + 20 + 8]{};
  msg[0] = std::byte{3};
  msg[1] = std::byte{3};
  ip::header h;
  h.total_length = 28;
  h.protocol = ip::proto::udp;
  h.source = io::ipv4_address::from_octets(10, 0, 0, 1);
  h.destination = io::ipv4_address::from_octets(10, 0, 0, 2);
  ip::write(std::span(msg).subspan(8), h);
  store_be16(msg + 28, 5353);
  store_be16(msg + 30, 9);
  auto e = ip::icmp::parse_error(msg, io::ipv4_address::from_octets(10, 0, 0, 2));
  REQUIRE(e.has_value());
  CHECK_EQ(e->code, 3);
  CHECK(e->original_source == h.source);
  CHECK_EQ(load_be16(e->transport.data()), 5353);
  CHECK(!ip::icmp::parse_error(std::span(msg).first(30), {}).has_value());
  msg[0] = std::byte{8}; // echo request is not an error
  CHECK(!ip::icmp::parse_error(msg, {}).has_value());
}

TEST_CASE("ip: fragmentation needed carries the next-hop MTU; plateaus below a length") {
  std::byte msg[8 + 20 + 8]{};
  msg[0] = std::byte{ip::icmp::dest_unreachable};
  msg[1] = std::byte{ip::icmp::fragmentation_needed};
  store_be16(msg + 6, 1280);
  ip::header h;
  h.total_length = 1500;
  h.protocol = ip::proto::tcp;
  ip::write(std::span(msg).subspan(8), h);
  auto e = ip::icmp::parse_error(msg, {});
  REQUIRE(e.has_value());
  CHECK_EQ(e->next_hop_mtu, 1280);
  CHECK_EQ(e->quoted_length, 1500);
  msg[1] = std::byte{ip::icmp::port_unreachable}; // the field is unused in other codes
  auto other = ip::icmp::parse_error(msg, {});
  REQUIRE(other.has_value());
  CHECK_EQ(other->next_hop_mtu, 0);
  // RFC 1191 section 7.
  CHECK_EQ(ip::icmp::plateau_below(1500), 1492);
  CHECK_EQ(ip::icmp::plateau_below(1492), 1006);
  CHECK_EQ(ip::icmp::plateau_below(65535), 32000);
  CHECK_EQ(ip::icmp::plateau_below(576), 508);
  CHECK_EQ(ip::icmp::plateau_below(68), 68);
}
