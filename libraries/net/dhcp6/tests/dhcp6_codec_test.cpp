// dhcp6_test: what `dhcp6::parse` takes and refuses, message by message (RFC 8415 8, 21).
#include <cstdint>
#include <initializer_list>
#include <vector>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
std::vector<std::byte> server_message(std::uint8_t type, std::initializer_list<std::uint8_t> opts) {
  std::vector<std::byte> v{std::byte{type}, std::byte{1}, std::byte{2}, std::byte{3}};
  for (auto b : opts)
    v.push_back(std::byte{b});
  return v;
}
} // namespace

TEST_CASE("dhcp6: parse refuses short, cut-short, relay and client messages") {
  const auto empty = server_message(7, {});
  CHECK(!dhcp6::parse(std::span(empty).first(3), 1));
  CHECK(dhcp6::parse(empty, 1).has_value());
  CHECK(!dhcp6::parse(server_message(7, {0, 23, 0, 16, 1, 2}), 1)); // option past the end
  CHECK(!dhcp6::parse(server_message(7, {0, 23, 0}), 1));           // header cut short
  CHECK(!dhcp6::parse(server_message(13, {}), 1));                  // Relay-reply
  CHECK(!dhcp6::parse(server_message(1, {}), 1));                   // Solicit
  CHECK(!dhcp6::parse(server_message(3, {}), 1));                   // Request
  auto m = dhcp6::parse(server_message(2, {}), 1);
  REQUIRE(m.has_value());
  CHECK_EQ(m->xid, 0x010203u);
}

TEST_CASE("dhcp6: an IA_NA with T1 above T2 is discarded; an address with preferred above valid "
          "is discarded; one with valid 0 is a withdrawal") {
  // IA_NA 1, T1 20, T2 10, one address.
  auto bad_times =
      dhcp6::parse(server_message(7, {0,  3, 0, 40, 0,  0,    0, 1, 0, 0,  0, 20, 0, 0, 0,
                                      10, 0, 5, 0,  24, 0x20, 1, 0, 0, 0,  0, 0,  0, 0, 0,
                                      0,  0, 0, 0,  0,  1,    0, 0, 0, 10, 0, 0,  0, 20}),
                   1);
  REQUIRE(bad_times.has_value());
  CHECK(!bad_times->has_ia);
  CHECK(!bad_times->has_address);
  // T2 0 with T1 nonzero is allowed (the client chooses T2).
  auto t2_zero = dhcp6::parse(
      server_message(7, {0, 3, 0, 40, 0, 0, 0, 1, 0, 0, 0, 20, 0, 0, 0, 0, 0, 5,  0, 24, 0x20, 1,
                         0, 0, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0,  0, 1, 0, 0, 0, 10, 0, 0,  0,    20}),
      1);
  REQUIRE(t2_zero.has_value());
  CHECK(t2_zero->has_address);
  // Preferred 30 above valid 20.
  auto bad_life = dhcp6::parse(
      server_message(7, {0, 3, 0, 40, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5,  0, 24, 0x20, 1,
                         0, 0, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 30, 0, 0,  0,    20}),
      1);
  REQUIRE(bad_life.has_value());
  CHECK(bad_life->has_ia);
  CHECK(!bad_life->has_address);
  CHECK(!bad_life->address_withdrawn);
  // Valid 0.
  auto gone = dhcp6::parse(
      server_message(7, {0, 3, 0, 40, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 0, 24, 0x20, 1,
                         0, 0, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0,  0,    0}),
      1);
  REQUIRE(gone.has_value());
  CHECK(!gone->has_address);
  CHECK(gone->address_withdrawn);
  // Another IAID: not ours.
  auto other = dhcp6::parse(
      server_message(7, {0, 3, 0, 40, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5,  0, 24, 0x20, 1,
                         0, 0, 0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 10, 0, 0,  0,    20}),
      1);
  REQUIRE(other.has_value());
  CHECK(!other->has_ia);
}

TEST_CASE("dhcp6: an address with a failure status is not taken; an IA's status is kept") {
  // IA_NA 1 holding an address with status NoAddrsAvail inside it, then the IA's own
  // status NotOnLink.
  auto m = dhcp6::parse(
      server_message(7, {0, 3,  0, 52, 0,    0, 0, 1,  0, 0,  0, 0, 0, 0, 0, 0,             //
                         0, 5,  0, 30, 0x20, 1, 0, 0,  0, 0,  0, 0, 0, 0, 0, 0, 0, 0, 0, 1, //
                         0, 0,  0, 10, 0,    0, 0, 20, 0, 13, 0, 2, 0, 2,                   //
                         0, 13, 0, 2,  0,    4}),
      1);
  REQUIRE(m.has_value());
  CHECK(m->has_ia);
  CHECK(!m->has_address);
  REQUIRE(m->ia_status.has_value());
  CHECK(*m->ia_status == dhcp6::status::not_on_link);
}

TEST_CASE("dhcp6: SOL_MAX_RT and INF_MAX_RT outside 60 to 86400 are ignored; DNS servers are "
          "read up to the limit") {
  auto m = dhcp6::parse(server_message(7, {0, 82, 0, 4, 0, 0, 0, 59,        // SOL_MAX_RT 59
                                           0, 83, 0, 4, 0, 1, 0x51, 0x81}), // INF_MAX_RT 86401
                        1);
  REQUIRE(m.has_value());
  CHECK(!m->sol_max_rt);
  CHECK(!m->inf_max_rt);
  auto n =
      dhcp6::parse(server_message(7, {0, 82, 0, 4, 0, 0, 0, 60, 0, 83, 0, 4, 0, 1, 0x51, 0x80}), 1);
  REQUIRE(n.has_value());
  CHECK_EQ(n->sol_max_rt.value_or(0), 60u);
  CHECK_EQ(n->inf_max_rt.value_or(0), 86400u);
  std::vector<std::uint8_t> dns{0, 23, 0, 64};
  for (int i = 0; i < 64; ++i)
    dns.push_back(static_cast<std::uint8_t>(i / 16 + 1));
  std::vector<std::byte> msg = server_message(7, {});
  for (auto b : dns)
    msg.push_back(std::byte{b});
  auto d = dhcp6::parse(msg, 1);
  REQUIRE(d.has_value());
  CHECK_EQ(d->dns_count, dhcp6::max_dns_servers);
  CHECK_EQ(int{d->dns[2].bytes[0]}, 3);
  // A length not a multiple of 16 is ignored.
  auto e = dhcp6::parse(server_message(7, {0, 23, 0, 3, 1, 2, 3}), 1);
  REQUIRE(e.has_value());
  CHECK_EQ(e->dns_count, 0u);
}
