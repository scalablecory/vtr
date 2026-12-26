// net_config_test: any_address6: a DHCPv6 server's address, or one from a router's prefix, and
// the name servers of both.
#include "address_history.hpp"

#include <cstddef>
#include <vtr/core/failure.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::address_state6;
using net::address_trouble;
using net::any_address6;
using net::testing::manner;
using net::testing::office;
using time::seconds;
using history = address_history<any_address6, address_state6>;

namespace {
constexpr random::key secret{1, 2};
const auto given = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x50);
const auto own_prefix = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 1, 0, 0, 0, 0);
io::ipv6_address server(std::uint16_t network, std::uint16_t last) {
  return io::ipv6_address::from_groups(0x2001, 0xdb8, 0, network, 0, 0, 0, last);
}

struct lab {
  net::testing::office office;
  any_address6 address{office.machine, office.loop, {.seed = secret}};
  history heard;
  io::cancel_source stop;
  explicit lab(office::router says) {
    office.router6 = says;
    office.loop.spawn(heard.follow(address, office.loop, stop.token()));
  }
  bool end() {
    stop.request_cancel();
    return office.run_to_the_end();
  }
};
} // namespace

TEST_CASE("net-config: a DHCPv6 server's address is told once it has been checked") {
  lab t(office::router::managed);
  t.office.run_for(seconds(20));
  const address_state6 now = t.address.now();
  CHECK(now.address == given);
  CHECK(now.from_server);
  CHECK(now.trouble == address_trouble::none);
  REQUIRE(now.name_servers.size() == 1u);
  CHECK(now.name_servers[0] == server(0, 0x53));
  for (const auto& each : t.heard.told) // never before the check has ended
    CHECK(each.state.address.is_any() || each.state.trouble == address_trouble::none);
  CHECK(t.end());
  CHECK_EQ(t.office.dhcp6.releases, 1u);
  CHECK(t.address.now() == address_state6{});
}

TEST_CASE("net-config: an address that is still being checked is not told") {
  lab t(office::router::managed);
  bool tentative = false;
  REQUIRE(t.office.network.run_until(
      [&] {
        const auto* slot = t.office.machine.find_ipv6_address(given);
        tentative |= slot != nullptr && slot->state == net::v6::address_state::tentative;
        return tentative;
      },
      seconds(20)));
  CHECK(t.address.now().address.is_any());
  CHECK(t.address.now().trouble == address_trouble::pending);
  CHECK(t.end());
}

TEST_CASE("net-config: an address from a router's prefix is the machine's own, and nothing is "
          "wrong") {
  lab t(office::router::prefix);
  CHECK(t.address.now().address.is_any());
  t.office.run_for(seconds(20));
  const address_state6 now = t.address.now();
  CHECK(now.address.matches(own_prefix, 64));
  CHECK(!now.from_server);
  CHECK(now.trouble == address_trouble::none);
  CHECK_EQ(t.office.dhcp6.solicits, 0u);
  // The stack goes on having it when run() has ended.
  CHECK(t.end());
  CHECK(t.address.now().address == now.address);
}

TEST_CASE("net-config: with both, the server's address is told, and one's own without it") {
  lab t(office::router::both);
  t.office.run_for(seconds(20));
  CHECK(t.address.now().address == given);
  // The server takes it back: what is left is the machine's own, and the reason stays.
  t.office.dhcp6.now = manner::withdraws;
  t.office.run_for(seconds(3600 + 60)); // it renews after an hour
  CHECK(t.heard.had(address_trouble::taken_back));
  // Told with the loss, not only when the client asks again, up to a second later.
  std::size_t loss = 0;
  while (loss + 1 < t.heard.told.size() && t.heard.told[loss].at < 3000)
    ++loss;
  CHECK(t.heard.told[loss].state.trouble == address_trouble::taken_back);
  bool own_with_reason = false;
  for (const auto& each : t.heard.told)
    own_with_reason |= each.state.trouble == address_trouble::taken_back &&
                       each.state.address.matches(own_prefix, 64) && !each.state.from_server;
  CHECK(own_with_reason);
  CHECK(t.end());
}

TEST_CASE("net-config: without IPv6 around, no router tells of an address") {
  lab t(office::router::none);
  t.office.run_for(seconds(20));
  CHECK(t.address.now().address.is_any());
  CHECK(t.address.now().trouble == address_trouble::no_router);
  CHECK(t.end());
}

TEST_CASE("net-config: a DHCPv6 server's bad manners are told apart") {
  struct way {
    manner server;
    address_trouble why;
  };
  for (const way& each : {way{manner::silent, address_trouble::silence},
                          way{manner::has_none, address_trouble::none_left},
                          way{manner::stops_short, address_trouble::unconfirmed}}) {
    lab t(office::router::managed);
    t.office.dhcp6.now = each.server;
    t.office.run_for(seconds(20));
    CHECK(t.address.now().address.is_any());
    CHECK_EQ(std::string_view(describe(t.address.now().trouble)), describe(each.why));
    CHECK(t.end());
  }
}

TEST_CASE("net-config: an IPv6 address that a neighbor has is said to be taken until another "
          "comes") {
  lab t(office::router::managed);
  auto& neighbor = t.office.network.add_host(77);
  neighbor.net.add_ipv6_address(given);
  t.office.run_for(seconds(10));
  CHECK(t.address.now().address.is_any());
  CHECK(t.address.now().trouble == address_trouble::taken);
  t.office.run_for(seconds(30));
  CHECK(t.address.now().address == server(0, 0x51));
  CHECK(!t.heard.had(address_trouble::silence)); // the pause after a Decline is none
  CHECK_EQ(t.office.dhcp6.declines, 1u);
  CHECK(t.end());
}

TEST_CASE("net-config: a router's name servers come after the DHCPv6 server's, and go when "
          "their time is over") {
  lab t(office::router::managed);
  t.office.router_name_servers = 3;
  t.office.name_server_seconds = 90;
  t.office.run_for(seconds(20));
  const auto& servers = t.address.now().name_servers;
  REQUIRE(servers.size() == 3u);
  CHECK(servers[0] == server(0, 0x53));
  CHECK(servers[1] == server(1, 0x53));
  CHECK(servers[2] == server(1, 0x54));
  t.office.router_name_servers = 0; // told of no more, but good until 92 s
  t.office.run_for(seconds(70));
  CHECK_EQ(t.address.now().name_servers.size(), 3u);
  t.office.run_for(seconds(4));
  CHECK_EQ(t.address.now().name_servers.size(), 1u);
  CHECK(t.heard.last() == t.address.now()); // and who waits is told
  CHECK(t.end());
}

TEST_CASE("net-config: a name server that a router told of before run() counts, until its time is "
          "over") {
  net::testing::office office;
  office.router6 = office::router::prefix;
  office.router_name_servers = 1;
  office.name_server_seconds = 90;
  any_address6 address(office.machine, office.loop, {.seed = secret});
  office.run_for(seconds(5));
  office.router_name_servers = 0; // told of at 2 s, and no more
  io::cancel_source stop;
  office.loop.spawn(address.run(stop.token()));
  history heard;
  office.loop.spawn(heard.follow(address, office.loop, stop.token()));
  office.run_for(seconds(80));
  CHECK_EQ(address.now().name_servers.size(), 1u);
  office.run_for(seconds(10));
  CHECK_EQ(address.now().name_servers.size(), 0u);
  CHECK(heard.last() == address.now()); // who waits is told of its end
  stop.request_cancel();
  CHECK(office.run_to_the_end());
}

TEST_CASE("net-config: in another network the IPv6 address and the name servers go at once") {
  lab t(office::router::managed);
  t.office.router_name_servers = 1;
  t.office.run_for(seconds(20));
  REQUIRE(t.address.now().name_servers.size() == 2u);
  t.office.dhcp6.next = 0x80;
  t.address.cable_in();
  t.office.run_for(time::milliseconds(10));
  CHECK(t.address.now().address.is_any());
  CHECK(t.address.now().name_servers.empty());
  CHECK(t.address.now().trouble == address_trouble::pending);
  t.office.run_for(seconds(10));
  CHECK(t.address.now().address == server(0, 0x80));
  CHECK(t.end());
}

TEST_CASE("net-config: any_address6 refuses a stack without IPv6, a second one, and a taken "
          "hook") {
  net::testing::sim_network without;
  auto& machine = without.add_host(2, false).net;
  bool unsupported = false;
  try {
    any_address6 address(machine, without.ex, {.seed = secret});
  } catch (const invalid_argument& e) {
    unsupported = e.is(errc::unsupported);
  }
  CHECK(unsupported);

  office office;
  const auto refused = [&office] {
    try {
      any_address6 address(office.machine, office.loop, {.seed = secret});
    } catch (const state_conflict& e) {
      return e.is(errc::address_in_use);
    }
    return false;
  };
  {
    const any_address6 one(office.machine, office.loop, {.seed = secret});
    CHECK(refused());
  }
  constexpr net::ipv6_events nobody{.addresses_changed = [](void*) noexcept {},
                                    .name_servers = [](void*, const io::ipv6_address&,
                                                       std::span<const io::ipv6_address>,
                                                       std::uint32_t) noexcept {}};
  REQUIRE(office.machine.set_ipv6_events(&nobody, nullptr));
  CHECK(refused());
  REQUIRE(office.machine.set_ipv6_events(nullptr, nullptr));
  CHECK(!refused()); // nothing of the refused ones was left behind
}

TEST_CASE("net-config: a stopped any_address6 tries to give its address back no longer than "
          "it may") {
  office office;
  office.router6 = office::router::managed;
  any_address6 address(office.machine, office.loop, {.seed = secret, .release_limit = seconds(3)});
  io::cancel_source stop;
  office.loop.spawn(address.run(stop.token()));
  office.run_for(seconds(20));
  REQUIRE(address.now().from_server);
  office.dhcp6.now = manner::silent;
  stop.request_cancel();
  const time::instant stopped = office.loop.now();
  REQUIRE(office.run_to_the_end());
  CHECK(office.loop.now() - stopped <= seconds(4));
}

TEST_CASE("net-config: any_address6 refuses a negative limit") {
  office office;
  bool refused = false;
  try {
    any_address6 bad(office.machine, office.loop, {.seed = secret, .release_limit = seconds(-1)});
  } catch (const invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
}
