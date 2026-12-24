// IPv6, ICMPv6, neighbor discovery and MLD codecs (ipv6.hpp, icmp6.hpp).
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/testing/testing.hpp>

#include <cstring>
#include <vector>

using namespace vtr;
using namespace vtr::ip;

namespace {
io::ipv6_address addr(const char* s) { return *io::parse_ipv6(s); }

// An IPv6 packet: the fixed header and `payload`, its length filled in.
std::vector<std::byte> packet(std::uint8_t nh, const std::vector<std::byte>& payload,
                              const char* src = "fe80::1", const char* dst = "fe80::2",
                              std::uint8_t hop = 64) {
  std::vector<std::byte> p(v6::header_size + payload.size());
  v6::header h;
  h.next_header = nh;
  h.hop_limit = hop;
  h.payload_length = static_cast<std::uint16_t>(payload.size());
  h.source = addr(src);
  h.destination = addr(dst);
  v6::write(p, h);
  std::copy(payload.begin(), payload.end(), p.begin() + v6::header_size);
  return p;
}
std::vector<std::byte> bytes(std::initializer_list<int> v) {
  std::vector<std::byte> r;
  for (int b : v)
    r.push_back(std::byte{static_cast<std::uint8_t>(b)});
  return r;
}
std::vector<std::byte> cat(std::vector<std::byte> a, const std::vector<std::byte>& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}
std::vector<std::byte> udp8() { return bytes({0x12, 0x34, 0x00, 0x35, 0x00, 0x08, 0, 0}); }

std::optional<v6::chain> walk(const std::vector<std::byte>& p, v6::chain_error* e = nullptr) {
  const auto pk = v6::parse(p);
  REQUIRE(pk.has_value());
  return v6::walk(*pk, e);
}
} // namespace

TEST_CASE("ipv6: the fixed header round-trips; version, length and jumbograms are checked") {
  std::vector<std::byte> p(v6::header_size + 10);
  v6::header h;
  h.traffic_class = 0xb8;
  h.flow_label = 0xabcde;
  h.payload_length = 8;
  h.next_header = v6::next::udp;
  h.hop_limit = 3;
  h.source = addr("2001:db8::1");
  h.destination = addr("ff02::fb");
  v6::write(p, h);
  const auto pk = v6::parse(p); // two bytes of link padding past the payload
  REQUIRE(pk.has_value());
  CHECK_EQ(pk->h.traffic_class, 0xb8);
  CHECK_EQ(pk->h.flow_label, 0xabcdeu);
  CHECK_EQ(pk->h.hop_limit, 3);
  CHECK(pk->h.source == h.source);
  CHECK(pk->h.destination == h.destination);
  CHECK_EQ(pk->payload.size(), 8u);
  v6::parse_error e{};
  CHECK(!v6::parse(std::span(p).first(39), &e));
  CHECK(e == v6::parse_error::truncated);
  auto bad = p;
  bad[0] = std::byte{0x45};
  CHECK(!v6::parse(bad, &e));
  CHECK(e == v6::parse_error::bad_version);
  store_be16(bad.data() + 4, 11); // longer than what arrived
  bad[0] = std::byte{0x60};
  CHECK(!v6::parse(bad, &e));
  CHECK(e == v6::parse_error::bad_length);
  store_be16(bad.data() + 4, 0); // a jumbogram's zero
  CHECK(!v6::parse(bad, &e));
  CHECK(e == v6::parse_error::bad_length);
  bad[6] = std::byte{v6::next::none}; // but an empty packet with no next header is fine
  CHECK(v6::parse(bad).has_value());
}

TEST_CASE("ipv6: the pseudo-header checksum is the sum RFC 8200 8.1 lays out") {
  const auto src = addr("2001:db8::1"), dst = addr("2001:db8:0:1::ff");
  const auto data = bytes({0x80, 0, 0, 0, 0x12, 0x34, 0, 1, 'h', 'i', '!'});
  // The pseudo-header written out byte by byte, then the message.
  std::vector<std::byte> ph(40);
  v6::write_address(ph.data(), src);
  v6::write_address(ph.data() + 16, dst);
  store_be32(ph.data() + 32, static_cast<std::uint32_t>(data.size()));
  ph[39] = std::byte{v6::next::icmp6};
  const auto expected = checksum(cat(ph, data));
  CHECK_EQ(
      checksum_fold(checksum_add(
          v6::pseudo_header_sum(src, dst, v6::next::icmp6, static_cast<std::uint32_t>(data.size())),
          data)),
      expected);
  auto msg = data;
  icmp6::seal(src, dst, msg);
  CHECK_EQ(icmp6::verify(src, dst, msg), 0);
  msg[9] ^= std::byte{1};
  CHECK(icmp6::verify(src, dst, msg) != 0);
  msg[9] ^= std::byte{1};
  CHECK(icmp6::verify(src, addr("2001:db8:0:1::fe"), msg) != 0); // another destination
}

TEST_CASE("ipv6: the extension chain a host walks (RFC 8200 4)") {
  // Plain UDP.
  auto c = walk(packet(v6::next::udp, udp8()));
  REQUIRE(c.has_value());
  CHECK_EQ(c->protocol, v6::next::udp);
  CHECK_EQ(c->upper.size(), 8u);
  // Hop-by-hop with Pad1, PadN and Router Alert, then destination options, then UDP.
  const auto hbh = bytes({v6::next::destination, 0, 0, 5, 2, 0, 0, 0});
  const auto dst = bytes({v6::next::udp, 0, 1, 2, 0, 0, 0, 0});
  c = walk(packet(v6::next::hop_by_hop, cat(cat(hbh, dst), udp8())));
  REQUIRE(c.has_value());
  CHECK(c->router_alert);
  CHECK_EQ(c->protocol, v6::next::udp);
  CHECK_EQ(c->upper.size(), 8u);
  // Hop-by-hop anywhere but first: unrecognized next header, at the field that named it.
  v6::chain_error e;
  CHECK(!walk(packet(v6::next::destination,
                     cat(bytes({v6::next::hop_by_hop, 0, 1, 4, 0, 0, 0, 0}), cat(hbh, udp8()))),
              &e));
  CHECK_EQ(e.code, v6::param::unrecognized_next_header);
  CHECK_EQ(e.pointer, 40u);
  // Unknown options by their action bits: 00 skipped, 01 dropped silently, 10 reported,
  // 11 reported unless to a multicast address. The pointer is the option's type byte.
  const auto opt = [&](int t) {
    return packet(v6::next::destination, cat(bytes({v6::next::udp, 0, t, 2, 0, 0, 1, 0}), udp8()));
  };
  CHECK(walk(opt(0x1e)).has_value());
  CHECK(!walk(opt(0x5e), &e));
  CHECK(!e.icmp);
  CHECK(!walk(opt(0x9e), &e));
  CHECK(e.icmp);
  CHECK_EQ(e.code, v6::param::unrecognized_option);
  CHECK_EQ(e.pointer, 42u);
  CHECK(!walk(opt(0xde), &e));
  CHECK(e.icmp);
  const auto to_group =
      packet(v6::next::destination, cat(bytes({v6::next::udp, 0, 0xde, 2, 0, 0, 1, 0}), udp8()),
             "fe80::1", "ff02::1");
  CHECK(!walk(to_group, &e));
  CHECK(!e.icmp);
  // An option running past its header.
  CHECK(!walk(
      packet(v6::next::destination, cat(bytes({v6::next::udp, 0, 0x1e, 9, 0, 0, 0, 0}), udp8())),
      &e));
  CHECK_EQ(e.code, v6::param::header_field);
  // A routing header with segments left: refused at its segments-left field; with none
  // left, passed.
  CHECK(!walk(packet(v6::next::routing, cat(bytes({v6::next::udp, 0, 4, 1, 0, 0, 0, 0}), udp8())),
              &e));
  CHECK_EQ(e.code, v6::param::header_field);
  CHECK_EQ(e.pointer, 42u);
  c = walk(packet(v6::next::routing, cat(bytes({v6::next::udp, 0, 4, 0, 0, 0, 0, 0}), udp8())));
  REQUIRE(c.has_value());
  CHECK_EQ(c->protocol, v6::next::udp);
  // A fragment stops the walk; an atomic one (offset 0, M clear) goes on (RFC 6946).
  std::vector<std::byte> fh(8);
  v6::write_fragment_header(fh, v6::next::udp, 0, true, 0xdeadbeef);
  c = walk(packet(v6::next::fragment, cat(fh, udp8())));
  REQUIRE(c.has_value());
  CHECK_EQ(c->protocol, v6::next::fragment);
  REQUIRE(c->fragment.has_value());
  CHECK(c->fragment->more);
  CHECK_EQ(c->fragment->id, 0xdeadbeefu);
  CHECK_EQ(c->fragment->next_header, v6::next::udp);
  v6::write_fragment_header(fh, v6::next::udp, 0, false, 7);
  c = walk(packet(v6::next::fragment, cat(fh, udp8())));
  REQUIRE(c.has_value());
  CHECK_EQ(c->protocol, v6::next::udp);
  CHECK(c->fragment.has_value());
  v6::write_fragment_header(fh, v6::next::udp, 185, false, 7);
  c = walk(packet(v6::next::fragment, cat(fh, udp8())));
  REQUIRE(c.has_value());
  CHECK_EQ(c->fragment->offset, 185);
  // An unknown next header, and a truncated extension header.
  CHECK(!walk(packet(253, udp8()), &e));
  CHECK_EQ(e.code, v6::param::unrecognized_next_header);
  CHECK_EQ(e.pointer, 6u);
  CHECK(!walk(packet(v6::next::destination, bytes({v6::next::udp, 1, 0, 0})), &e));
  CHECK_EQ(e.code, v6::param::header_field);
  CHECK_EQ(e.pointer, 40u);
  // A header named but wholly missing: the pointer is the field that named it, inside the
  // packet (found by ipv6_packet_fuzz).
  CHECK(
      !walk(packet(v6::next::hop_by_hop, bytes({v6::next::destination, 0, 1, 4, 0, 0, 0, 0})), &e));
  CHECK_EQ(e.code, v6::param::header_field);
  CHECK_EQ(e.pointer, 40u);
  // The Router Alert header builder.
  std::vector<std::byte> ra(8);
  v6::write_router_alert_header(ra, v6::next::icmp6);
  c = walk(packet(v6::next::hop_by_hop, cat(ra, udp8())));
  REQUIRE(c.has_value());
  CHECK(c->router_alert);
  CHECK_EQ(c->protocol, v6::next::icmp6);
}

TEST_CASE("ipv6: ICMPv6 errors quote the packet within the minimum MTU and parse back") {
  const auto orig = packet(v6::next::udp, cat(udp8(), std::vector<std::byte>(2000)), "2001:db8::1",
                           "2001:db8::2");
  std::vector<std::byte> msg(1500);
  const std::size_t n = icmp6::write_error(msg, icmp6::type::packet_too_big, 0, 1400, orig);
  CHECK_EQ(n + v6::header_size, std::size_t{v6::minimum_mtu});
  msg.resize(n);
  const auto e = icmp6::parse_error(msg, addr("2001:db8::fe"));
  REQUIRE(e.has_value());
  CHECK_EQ(e->mtu, 1400u);
  CHECK(e->original_source == addr("2001:db8::1"));
  CHECK(e->original_destination == addr("2001:db8::2"));
  CHECK_EQ(e->protocol, v6::next::udp);
  CHECK_EQ(load_be16(e->transport.data() + 2), 53);
  // A first fragment's quote reaches the upper header; a later fragment's does not.
  std::vector<std::byte> fh(8);
  v6::write_fragment_header(fh, v6::next::udp, 0, true, 1);
  auto frag = packet(v6::next::fragment, cat(fh, udp8()));
  std::vector<std::byte> m2(200);
  m2.resize(icmp6::write_error(m2, icmp6::type::parameter_problem, 0, 44, frag));
  auto e2 = icmp6::parse_error(m2, addr("fe80::9"));
  REQUIRE(e2.has_value());
  CHECK_EQ(e2->pointer, 44u);
  CHECK_EQ(e2->protocol, v6::next::udp);
  v6::write_fragment_header(fh, v6::next::udp, 3, true, 1);
  frag = packet(v6::next::fragment, cat(fh, udp8()));
  m2.assign(200, std::byte{});
  m2.resize(icmp6::write_error(m2, icmp6::type::dest_unreachable, 4, 0, frag));
  e2 = icmp6::parse_error(m2, addr("fe80::9"));
  REQUIRE(e2.has_value());
  CHECK_EQ(e2->protocol, 0);
  // Not an error, or too short to quote a header.
  auto echo = msg;
  echo[0] = std::byte{icmp6::type::echo_request};
  CHECK(!icmp6::parse_error(echo, {}));
  CHECK(!icmp6::parse_error(std::span(msg).first(47), {}));
}

namespace {
// An ND message in a packet from `src` to `dst` with hop limit `hop`, checksummed.
struct nd_packet {
  v6::header h;
  std::vector<std::byte> msg;
};
nd_packet nd(std::vector<std::byte> msg, const char* src, const char* dst, std::uint8_t hop = 255) {
  nd_packet p;
  p.h.source = addr(src);
  p.h.destination = addr(dst);
  p.h.hop_limit = hop;
  icmp6::seal(p.h.source, p.h.destination, msg);
  p.msg = std::move(msg);
  return p;
}
std::vector<std::byte> ra_body() {
  auto m = bytes({icmp6::type::router_advertisement, 0, 0, 0, 64, 0xc0, 0x07, 0x08, 0, 0, 0x75,
                  0x30, 0, 0, 0x03, 0xe8});
  const auto sll = bytes({1, 1, 0x02, 0, 0, 0, 0, 1});
  const auto mtu = bytes({5, 1, 0, 0, 0, 0, 0x05, 0xdc});
  auto pi = bytes({3, 4, 64, 0xc0, 0, 0, 0x0e, 0x10, 0, 0, 0x07, 0x08, 0, 0, 0, 0});
  std::vector<std::byte> prefix(16);
  v6::write_address(prefix.data(), addr("2001:db8:1:2::"));
  pi = cat(pi, prefix);
  auto rdnss = bytes({25, 5, 0, 0, 0, 0, 0x02, 0x58});
  std::vector<std::byte> two(32);
  v6::write_address(two.data(), addr("2001:db8::53"));
  v6::write_address(two.data() + 16, addr("2001:db8::54"));
  rdnss = cat(rdnss, two);
  const auto unknown = bytes({200, 1, 0, 0, 0, 0, 0, 0});
  return cat(cat(cat(cat(cat(m, sll), mtu), pi), rdnss), unknown);
}
} // namespace

TEST_CASE("ipv6: router advertisements and their options (RFC 4861 4.2, 4.6, 6.1.2; RFC 8106)") {
  const auto p = nd(ra_body(), "fe80::1", "ff02::1");
  const auto ra = icmp6::nd::parse_ra(p.h, p.msg);
  REQUIRE(ra.has_value());
  CHECK_EQ(ra->hop_limit, 64);
  CHECK(ra->managed);
  CHECK(ra->other);
  CHECK_EQ(ra->router_lifetime, 1800);
  CHECK_EQ(ra->reachable_time, 30000u);
  CHECK_EQ(ra->retrans_timer, 1000u);
  REQUIRE(ra->opts.source_link_layer.has_value());
  CHECK(*ra->opts.source_link_layer == io::mac_address{{2, 0, 0, 0, 0, 1}});
  CHECK(ra->opts.mtu == 1500u);
  REQUIRE(ra->opts.prefix_count == 1);
  const auto& pi = ra->opts.prefixes[0];
  CHECK_EQ(pi.length, 64);
  CHECK(pi.on_link);
  CHECK(pi.autonomous);
  CHECK_EQ(pi.valid_lifetime, 3600u);
  CHECK_EQ(pi.preferred_lifetime, 1800u);
  CHECK(pi.prefix == addr("2001:db8:1:2::"));
  CHECK_EQ(ra->opts.dns_count, 2);
  CHECK(ra->opts.dns[1] == addr("2001:db8::54"));
  CHECK_EQ(ra->opts.dns_lifetime, 600u);
  // Each validity check: hop limit, code, checksum, source, length, option length 0.
  CHECK(!icmp6::nd::parse_ra(nd(ra_body(), "fe80::1", "ff02::1", 254).h, p.msg));
  auto coded = ra_body();
  coded[1] = std::byte{1};
  auto pc = nd(coded, "fe80::1", "ff02::1");
  CHECK(!icmp6::nd::parse_ra(pc.h, pc.msg));
  auto corrupt = p.msg;
  corrupt[20] ^= std::byte{0x40};
  CHECK(!icmp6::nd::parse_ra(p.h, corrupt));
  auto global = nd(ra_body(), "2001:db8::1", "ff02::1");
  CHECK(!icmp6::nd::parse_ra(global.h, global.msg));
  auto shorty = nd(bytes({134, 0, 0, 0, 64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}), "fe80::1", "ff02::1");
  CHECK(!icmp6::nd::parse_ra(shorty.h, shorty.msg));
  auto zero = ra_body();
  zero[17] = std::byte{0}; // the first option's length
  auto pz = nd(zero, "fe80::1", "ff02::1");
  CHECK(!icmp6::nd::parse_ra(pz.h, pz.msg));
  auto past = ra_body();
  past[past.size() - 7] = std::byte{2}; // the last option claims 16 bytes, 8 remain
  auto pp = nd(past, "fe80::1", "ff02::1");
  CHECK(!icmp6::nd::parse_ra(pp.h, pp.msg));
  // An RDNSS option of even length (RFC 8106 5.1: odd, at least 3) is skipped whole.
  const auto full = ra_body();
  auto even = cat(std::vector<std::byte>(full.begin(), full.begin() + 16),
                  bytes({25, 4, 0, 0, 0, 0, 0x02, 0x58}));
  std::vector<std::byte> one(24);
  v6::write_address(one.data(), addr("2001:db8::53")); // an address and 8 more bytes
  even = cat(even, one);
  auto pe = nd(even, "fe80::1", "ff02::1");
  const auto ra_even = icmp6::nd::parse_ra(pe.h, pe.msg);
  REQUIRE(ra_even.has_value());
  CHECK_EQ(ra_even->opts.dns_count, 0);
}

TEST_CASE("ipv6: a DAD solicitation carries a Nonce option (RFC 7527 4.1); every prefix of "
          "an options area is visited") {
  const auto target = addr("2001:db8::5");
  std::vector<std::byte> m(32);
  m.resize(icmp6::nd::write_ns(m, target, nullptr, std::uint64_t{0xfedcba987654321}));
  REQUIRE(m.size() == 32u);
  CHECK_EQ(std::to_integer<int>(m[24]), int{icmp6::nd::option::nonce});
  CHECK_EQ(std::to_integer<int>(m[25]), 1);
  const auto sn = io::ipv6_address::solicited_node(target);
  char sn_text[46];
  sn_text[format(sn, sn_text)] = 0;
  auto p = nd(m, "::", sn_text);
  auto ns = icmp6::nd::parse_ns(p.h, p.msg);
  REQUIRE(ns.has_value());
  REQUIRE(ns->opts.nonce.has_value());
  CHECK_EQ(*ns->opts.nonce, std::uint64_t{0xcba987654321}); // its low 48 bits
  std::vector<std::byte> plain(24);
  plain.resize(icmp6::nd::write_ns(plain, target, nullptr));
  p = nd(plain, "::", sn_text);
  ns = icmp6::nd::parse_ns(p.h, p.msg);
  REQUIRE(ns.has_value());
  CHECK(!ns->opts.nonce.has_value());
  // Six prefix options (options keeps four; for_each_prefix sees all six), then a
  // malformed option that stops the walk.
  std::vector<std::byte> o;
  for (std::uint8_t i = 0; i < 6; ++i) {
    std::byte pi[32]{std::byte{icmp6::nd::option::prefix_information}, std::byte{4}, std::byte{64},
                     std::byte{0xc0}};
    pi[17] = std::byte{i};
    o.insert(o.end(), pi, pi + 32);
  }
  std::vector<std::uint8_t> seen;
  icmp6::nd::for_each_prefix(o, [&](const icmp6::nd::prefix_info& pi) {
    CHECK(pi.on_link && pi.autonomous && pi.length == 64);
    seen.push_back(static_cast<std::uint8_t>(pi.prefix.bytes[1]));
  });
  CHECK_EQ(seen.size(), 6u);
  CHECK(seen.back() == 5u);
  o.push_back(std::byte{3});
  o.push_back(std::byte{0}); // length 0
  std::size_t n = 0;
  icmp6::nd::for_each_prefix(o, [&](const icmp6::nd::prefix_info&) { ++n; });
  CHECK_EQ(n, 6u);
}

TEST_CASE("ipv6: neighbor solicitations and advertisements round-trip and are validated") {
  const auto target = addr("2001:db8::5");
  const io::mac_address mac{{2, 0, 0, 0, 0, 7}};
  std::vector<std::byte> m(32);
  m.resize(icmp6::nd::write_ns(m, target, &mac));
  const auto sn = io::ipv6_address::solicited_node(target);
  char sn_text[46];
  sn_text[format(sn, sn_text)] = 0;
  auto p = nd(m, "fe80::7", sn_text);
  auto ns = icmp6::nd::parse_ns(p.h, p.msg);
  REQUIRE(ns.has_value());
  CHECK(ns->target == target);
  CHECK(ns->opts.source_link_layer == mac);
  // DAD: from the unspecified address to the solicited-node group, without SLLA.
  std::vector<std::byte> dad(24);
  dad.resize(icmp6::nd::write_ns(dad, target, nullptr));
  p = nd(dad, "::", sn_text);
  CHECK(icmp6::nd::parse_ns(p.h, p.msg).has_value());
  p = nd(dad, "::", "ff02::1");
  CHECK(!icmp6::nd::parse_ns(p.h, p.msg));
  p = nd(m, "::", sn_text);
  CHECK(!icmp6::nd::parse_ns(p.h, p.msg));
  std::vector<std::byte> mc(32);
  mc.resize(icmp6::nd::write_ns(mc, addr("ff02::1"), &mac));
  p = nd(mc, "fe80::7", sn_text);
  CHECK(!icmp6::nd::parse_ns(p.h, p.msg));

  std::vector<std::byte> a(32);
  a.resize(icmp6::nd::write_na(a, target, true, true, mac));
  p = nd(a, "2001:db8::5", "fe80::7");
  const auto na = icmp6::nd::parse_na(p.h, p.msg);
  REQUIRE(na.has_value());
  CHECK(na->solicited);
  CHECK(na->override_flag);
  CHECK(!na->router);
  CHECK(na->opts.target_link_layer == mac);
  p = nd(a, "2001:db8::5", "ff02::1"); // solicited, to a group: invalid
  CHECK(!icmp6::nd::parse_na(p.h, p.msg));
  a.assign(32, std::byte{});
  a.resize(icmp6::nd::write_na(a, target, false, true, mac));
  p = nd(a, "2001:db8::5", "ff02::1");
  CHECK(icmp6::nd::parse_na(p.h, p.msg).has_value());

  std::vector<std::byte> rs(16);
  rs.resize(icmp6::nd::write_rs(rs, &mac));
  CHECK_EQ(rs.size(), 16u);
  rs.assign(16, std::byte{});
  rs.resize(icmp6::nd::write_rs(rs, nullptr));
  CHECK_EQ(rs.size(), 8u);
}

TEST_CASE("ipv6: redirects need a link-local source and a sensible target (RFC 4861 8.1)") {
  auto body = [](const char* target, const char* dest) {
    auto m = bytes({icmp6::type::redirect, 0, 0, 0, 0, 0, 0, 0});
    std::vector<std::byte> a(32);
    v6::write_address(a.data(), addr(target));
    v6::write_address(a.data() + 16, addr(dest));
    return cat(m, a);
  };
  auto p = nd(body("fe80::9", "2001:db8::99"), "fe80::1", "fe80::2");
  auto r = icmp6::nd::parse_redirect(p.h, p.msg);
  REQUIRE(r.has_value());
  CHECK(r->target == addr("fe80::9"));
  CHECK(r->destination == addr("2001:db8::99"));
  p = nd(body("2001:db8::99", "2001:db8::99"), "fe80::1", "fe80::2"); // the destination is on-link
  CHECK(icmp6::nd::parse_redirect(p.h, p.msg).has_value());
  p = nd(body("2001:db8::9", "2001:db8::99"), "fe80::1", "fe80::2");
  CHECK(!icmp6::nd::parse_redirect(p.h, p.msg));
  p = nd(body("fe80::9", "ff02::1"), "fe80::1", "fe80::2");
  CHECK(!icmp6::nd::parse_redirect(p.h, p.msg));
  p = nd(body("fe80::9", "2001:db8::99"), "2001:db8::1", "fe80::2");
  CHECK(!icmp6::nd::parse_redirect(p.h, p.msg));
}

TEST_CASE("ipv6: each neighbor discovery parser takes its own message type and no other") {
  // 40 bytes that every parser would accept, under each type. The parsers read options from
  // byte 16, 24 and 40 on: at both of the first two stands an option of a type that nobody
  // knows, which ends with the message.
  auto m = bytes({0, 0, 0, 0, 0, 0, 0, 0});
  std::vector<std::byte> a(32);
  v6::write_address(a.data(), addr("fe80::9"));
  m = cat(m, a);
  m[16] = m[24] = std::byte{200};
  m[17] = std::byte{3};
  m[25] = std::byte{2};
  int taken = 0;
  for (unsigned t = 0; t < 256; ++t) {
    m[0] = static_cast<std::byte>(t);
    m[2] = m[3] = std::byte{};
    const auto p = nd(m, "fe80::1", "fe80::2");
    const bool ra = icmp6::nd::parse_ra(p.h, p.msg).has_value();
    const bool ns = icmp6::nd::parse_ns(p.h, p.msg).has_value();
    const bool na = icmp6::nd::parse_na(p.h, p.msg).has_value();
    const bool rd = icmp6::nd::parse_redirect(p.h, p.msg).has_value();
    CHECK_EQ(ra, t == icmp6::type::router_advertisement);
    CHECK_EQ(ns, t == icmp6::type::neighbor_solicitation);
    CHECK_EQ(na, t == icmp6::type::neighbor_advertisement);
    CHECK_EQ(rd, t == icmp6::type::redirect);
    taken += (ra ? 1 : 0) + (ns ? 1 : 0) + (na ? 1 : 0) + (rd ? 1 : 0);
  }
  CHECK_EQ(taken, 4);
}

TEST_CASE("ipv6: MLD queries of both versions parse; reports are built (RFC 3810)") {
  auto v1 = bytes({130, 0, 0, 0, 0x27, 0x10, 0, 0});
  v1.resize(24);
  auto p = nd(v1, "fe80::1", "ff02::1", 1);
  auto q = icmp6::mld::parse_query(p.h, p.msg);
  REQUIRE(q.has_value());
  CHECK(q->v1);
  CHECK_EQ(q->max_response_ms, 10000u);
  CHECK(q->group.is_any());
  auto v2 = bytes({130, 0, 0, 0, 0x80, 0x01, 0, 0});
  std::vector<std::byte> g(16);
  v6::write_address(g.data(), addr("ff02::fb"));
  v2 = cat(cat(v2, g), bytes({2, 125, 0, 0}));
  p = nd(v2, "fe80::1", "ff02::fb", 1);
  q = icmp6::mld::parse_query(p.h, p.msg);
  REQUIRE(q.has_value());
  CHECK(!q->v1);
  CHECK_EQ(q->max_response_ms, (0x001u | 0x1000u) << 3);
  CHECK(q->group == addr("ff02::fb"));
  CHECK_EQ(icmp6::mld::max_response_ms(0x8000), 0x1000u << 3);
  CHECK_EQ(icmp6::mld::max_response_ms(0xffff), 0x1fffu << 10);
  // Refused: hop limit above 1, a global source, 25 bytes, a unicast group.
  p = nd(v2, "fe80::1", "ff02::fb", 2);
  CHECK(!icmp6::mld::parse_query(p.h, p.msg));
  p = nd(v2, "2001:db8::1", "ff02::fb", 1);
  CHECK(!icmp6::mld::parse_query(p.h, p.msg));
  auto odd = v1;
  odd.resize(25);
  p = nd(odd, "fe80::1", "ff02::1", 1);
  CHECK(!icmp6::mld::parse_query(p.h, p.msg));
  auto uni = bytes({130, 0, 0, 0, 0, 0, 0, 0});
  std::vector<std::byte> u(16);
  v6::write_address(u.data(), addr("2001:db8::1"));
  uni = cat(uni, u);
  p = nd(uni, "fe80::1", "ff02::1", 1);
  CHECK(!icmp6::mld::parse_query(p.h, p.msg));

  std::vector<std::byte> r(8 + 2 * icmp6::mld::record_size);
  std::size_t n = icmp6::mld::write_report_header(r, 2);
  n +=
      icmp6::mld::write_record(r.data() + n, icmp6::mld::change_to_exclude, addr("ff02::1:ff00:5"));
  n += icmp6::mld::write_record(r.data() + n, icmp6::mld::change_to_include, addr("ff02::fb"));
  CHECK_EQ(n, r.size());
  CHECK_EQ(std::to_integer<int>(r[0]), 143);
  CHECK_EQ(load_be16(r.data() + 6), 2);
  CHECK_EQ(std::to_integer<int>(r[8]), 4);
  CHECK(v6::read_address(r.data() + 12) == addr("ff02::1:ff00:5"));
  CHECK_EQ(std::to_integer<int>(r[28]), 3);
}

TEST_CASE("ipv6: MLDv2 queries give QRV, QQI and their sources; records carry sources "
          "(RFC 3810 5.1.8-5.1.11, 5.2.4)") {
  std::vector<std::byte> g(16), s1(16), s2(16);
  v6::write_address(g.data(), addr("ff02::fb"));
  v6::write_address(s1.data(), addr("2001:db8::a"));
  v6::write_address(s2.data(), addr("2001:db8::b"));
  // QRV 3 (S flag set too), QQIC 0x8a (exponent 0, mantissa 10: (10 | 16) << 3 = 208 s),
  // two sources.
  auto q2 =
      cat(cat(cat(cat(bytes({130, 0, 0, 0, 0, 100, 0, 0}), g), bytes({0x0b, 0x8a, 0, 2})), s1), s2);
  auto p = nd(q2, "fe80::1", "ff02::fb", 1);
  auto q = icmp6::mld::parse_query(p.h, p.msg);
  REQUIRE(q.has_value());
  CHECK_EQ(q->qrv, 3);
  CHECK_EQ(q->qqi_s, 208u);
  REQUIRE(q->source_count() == 2u);
  CHECK(q->source(0) == addr("2001:db8::a"));
  CHECK(q->source(1) == addr("2001:db8::b"));
  CHECK_EQ(icmp6::mld::qqi_seconds(125), 125u);
  CHECK_EQ(icmp6::mld::qqi_seconds(0xff), 31u << 10);
  // More sources claimed than present: refused.
  auto short_q = q2;
  short_q[27] = std::byte{3};
  p = nd(short_q, "fe80::1", "ff02::fb", 1);
  CHECK(!icmp6::mld::parse_query(p.h, p.msg));
  // A general query's sources are ignored.
  std::vector<std::byte> zero(16);
  auto gq = cat(cat(cat(bytes({130, 0, 0, 0, 0, 100, 0, 0}), zero), bytes({2, 125, 0, 1})), s1);
  p = nd(gq, "fe80::1", "ff02::1", 1);
  q = icmp6::mld::parse_query(p.h, p.msg);
  REQUIRE(q.has_value());
  CHECK(q->group.is_any());
  CHECK_EQ(q->source_count(), 0u);
  // A record with two sources: 20 + 32 bytes, the count in its third and fourth bytes.
  std::vector<std::byte> r(52);
  const io::ipv6_address srcs[] = {addr("2001:db8::a"), addr("2001:db8::b")};
  CHECK_EQ(icmp6::mld::write_record(r.data(), icmp6::mld::mode_is_include, addr("ff02::fb"), srcs),
           52u);
  CHECK_EQ(std::to_integer<int>(r[0]), 1);
  CHECK_EQ(load_be16(r.data() + 2), 2);
  CHECK(v6::read_address(r.data() + 4) == addr("ff02::fb"));
  CHECK(v6::read_address(r.data() + 36) == addr("2001:db8::b"));
}
