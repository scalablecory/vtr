// net_config_test: net::resolver, which asks the name servers that came with an address.
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/dns/connect.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/resolver.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using dns::family;
using dns::status;
using net::testing::office;
using reply = dns::testing::server_script::reply;
using time::milliseconds;
using time::seconds;

namespace {

const std::string www4 = "192.0.2.10", www6 = "2001:db8:0:2::10";
const std::string nobody = dns::describe(status::no_servers);

task<void> look(auto& names, std::string_view name, family kind, time::duration limit,
                std::optional<dns::result>* out) {
  *out = co_await names.resolve(name, kind, limit);
}

// The first address, or why there is none.
std::string say(office& place, auto& names, std::string_view name, family kind = family::ipv4) {
  std::optional<dns::result> found;
  place.loop.spawn(look(names, name, kind, seconds(100), &found));
  REQUIRE(place.network.run_until([&] { return found.has_value(); }, seconds(120)));
  if (found->code != status::ok)
    return dns::describe(found->code);
  return kind == family::ipv4 ? io::text(found->v4(0)).c_str() : io::text(found->v6(0)).c_str();
}

// A machine with an IPv4 address of a server, and a resolver.
struct four_lab {
  office place;
  net::leased_address address{place.machine, place.loop, {.seed = {1, 2}}};
  net::resolver<net::leased_address> names{place.machine, place.loop, {.seed = {3, 4}}, address};
  io::cancel_source stop;
  void start() {
    place.loop.spawn(address.run(stop.token()));
    place.run_for(seconds(20));
    REQUIRE(!address.now().address.is_any());
  }
  bool end() {
    stop.request_cancel();
    return place.run_to_the_end();
  }
};

} // namespace

TEST_CASE("net-config resolver: it asks the server that came with the address, and nobody before "
          "and after") {
  four_lab t;
  CHECK_EQ(say(t.place, t.names, "www.example.com"), nobody);
  t.start();
  CHECK_EQ(say(t.place, t.names, "www.example.com"), www4);
  CHECK_EQ(say(t.place, t.names, "www.example.com", family::ipv6), www6);
  REQUIRE(t.names.servers().size() == 1);
  CHECK(t.names.servers()[0] == io::ipv4_endpoint(net::testing::addr(1), dns::server_port));
  CHECK_EQ(t.place.name_server.queries, 2u);
  CHECK(t.end());
  CHECK_EQ(say(t.place, t.names, "www.example.com"), nobody); // not from its memory either
}

TEST_CASE("net-config resolver: the same servers leave its memory, and flush empties it") {
  four_lab t;
  t.start();
  CHECK_EQ(say(t.place, t.names, "www.example.com"), www4);
  CHECK_EQ(say(t.place, t.names, "www.example.com"), www4);
  CHECK_EQ(t.place.name_server.queries, 1u);
  t.names.flush();
  CHECK_EQ(say(t.place, t.names, "www.example.com"), www4);
  CHECK_EQ(t.place.name_server.queries, 2u);
  CHECK(t.end());
}

TEST_CASE("net-config resolver: another server with a new lease is asked, and what the first "
          "said is forgotten") {
  four_lab t;
  t.place.dhcp.lease_seconds = 60;
  t.start();
  CHECK_EQ(say(t.place, t.names, "www.example.com"), www4);
  t.place.dhcp.name_server = net::testing::addr(99); // no machine
  t.place.run_for(seconds(40));                      // the lease is renewed
  CHECK_EQ(say(t.place, t.names, "www.example.com"), dns::describe(status::timed_out));
  CHECK_EQ(t.place.name_server.queries, 1u);
  CHECK(t.end());
}

TEST_CASE("net-config resolver: special names are answered here, address or not") {
  four_lab t;
  CHECK_EQ(say(t.place, t.names, "localhost"), "127.0.0.1");
  CHECK_EQ(say(t.place, t.names, "localhost", family::ipv6), "::1");
  CHECK_EQ(say(t.place, t.names, "192.0.2.1"), "192.0.2.1");
  t.start();
  CHECK_EQ(say(t.place, t.names, "grinder.local"), dns::describe(status::local_name));
  CHECK_EQ(say(t.place, t.names, "a.onion"), dns::describe(status::no_such_name));
  CHECK_EQ(say(t.place, t.names, ""), dns::describe(status::bad_name));
  CHECK_EQ(t.place.name_server.queries, 0u);
  CHECK(t.end());
}

TEST_CASE("net-config resolver: a machine with IPv6 alone asks the DHCPv6 server's name server, or "
          "the router's") {
  for (const auto says : {office::router::managed, office::router::prefix}) {
    office place;
    place.router6 = says;
    place.router_name_servers = says == office::router::prefix ? 1 : 0;
    net::any_address6 address(place.machine, place.loop, {.seed = {1, 2}});
    net::resolver names(place.machine, place.loop, {.seed = {3, 4}}, address);
    io::cancel_source stop;
    place.loop.spawn(address.run(stop.token()));
    place.run_for(seconds(20));
    CHECK_EQ(say(place, names, "www.example.com", family::ipv6), www6);
    CHECK_EQ(names.servers().size(), 1u);
    stop.request_cancel();
    CHECK(place.run_to_the_end());
  }
}

TEST_CASE("net-config resolver: of two addresses the servers of the first are asked first, and a "
          "silent one last") {
  office place;
  place.router6 = office::router::managed;
  place.name_server.hosts[1] = {.name = "a.test", .address = net::testing::addr(1)};
  place.name_server.hosts[2] = {.name = "b.test", .address = net::testing::addr(2)};
  place.dhcp.name_server = net::testing::addr(99); // no machine: silent
  net::leased_address four(place.machine, place.loop, {.seed = {1, 2}});
  net::any_address6 six(place.machine, place.loop, {.seed = {3, 4}});
  net::resolver names(place.machine, place.loop, {.seed = {5, 6}}, four, six);
  io::cancel_source stop;
  place.loop.spawn(four.run(stop.token()));
  place.loop.spawn(six.run(stop.token()));
  place.run_for(seconds(20));
  const auto lasts = [&](const char* name) {
    const time::instant start = place.loop.now();
    CHECK(say(place, names, name) != dns::describe(status::timed_out));
    return (place.loop.now() - start).ns / 1'000'000'000;
  };
  CHECK_EQ(lasts("www.example.com"), 2);
  CHECK_EQ(lasts("a.test"), 2);
  CHECK_EQ(lasts("b.test"), 0);
  REQUIRE(names.servers().size() == 2);
  CHECK(names.servers()[0].address() == io::ipv6_address::mapped(net::testing::addr(99)));
  stop.request_cancel();
  CHECK(place.run_to_the_end());
}

TEST_CASE(
    "net-config resolver: an IPv6 server is asked only when there is an address to ask from") {
  office place;
  place.router6 = office::router::none;
  place.router_name_servers = 1; // the router tells of its server, and gives no address
  net::any_address6 address(place.machine, place.loop, {.seed = {1, 2}});
  net::resolver names(place.machine, place.loop, {.seed = {3, 4}}, address);
  io::cancel_source stop;
  place.loop.spawn(address.run(stop.token()));
  place.run_for(seconds(20));
  REQUIRE(address.now().name_servers.size() == 1u);
  CHECK_EQ(say(place, names, "www.example.com"), nobody);
  place.router6 = office::router::prefix;
  place.advertise_now();
  place.run_for(seconds(5));
  CHECK_EQ(say(place, names, "www.example.com"), www4);
  stop.request_cancel();
  CHECK(place.run_to_the_end());
}

TEST_CASE("net-config resolver: servers that come while the first are silent are asked too") {
  for (const bool others_come : {true, false}) {
    office place;
    place.router6 = office::router::managed;
    place.dhcp.name_server = net::testing::addr(99); // no machine: silent
    net::leased_address four(place.machine, place.loop, {.seed = {1, 2}});
    net::any_address6 six(place.machine, place.loop, {.seed = {3, 4}});
    net::resolver names(place.machine, place.loop, {.seed = {5, 6}}, four, six);
    io::cancel_source stop;
    place.loop.spawn(four.run(stop.token()));
    place.run_for(seconds(20));
    REQUIRE(!four.now().address.is_any());
    REQUIRE(six.now().name_servers.empty());
    if (others_come)
      place.loop.spawn(six.run(stop.token()));
    CHECK_EQ(say(place, names, "www.example.com"),
             others_come ? www4 : std::string(dns::describe(status::timed_out)));
    stop.request_cancel();
    CHECK(place.run_to_the_end());
  }
}

TEST_CASE("net-config resolver: a lookup that begins without an address says so at once, and the "
          "one under way goes on with its server") {
  four_lab t;
  t.start();
  t.place.name_server.mode = reply::silent;
  std::optional<dns::result> first;
  t.place.loop.spawn(look(t.names, "www.example.com", family::ipv4, seconds(100), &first));
  t.place.run_for(seconds(1));
  t.address.cable_in(); // as in another network: the address is gone at once
  t.place.run_for(milliseconds(10));
  REQUIRE(t.address.now().address.is_any());
  CHECK_EQ(say(t.place, t.names, "www.example.com"), nobody);
  CHECK(t.names.servers().empty());
  CHECK(!first);
  t.place.name_server.mode = reply::answer; // and the address comes back
  t.place.run_for(seconds(20));
  REQUIRE(first);
  CHECK(first->code != status::no_servers);
  CHECK_EQ(say(t.place, t.names, "www.example.com"), www4);
  CHECK(t.end());
}

TEST_CASE("net-config resolver: a name server that was silent before the address went is asked "
          "in its place again once there is one") {
  office place;
  place.router6 = office::router::managed;
  net::leased_address four(place.machine, place.loop, {.seed = {1, 2}});
  net::resolver names(place.machine, place.loop, {.seed = {5, 6}}, four);
  io::cancel_source stop, again;
  place.loop.spawn(four.run(stop.token()));
  place.run_for(seconds(20));
  place.name_server.mode = reply::silent;
  CHECK_EQ(say(place, names, "www.example.com"), dns::describe(status::timed_out));
  stop.request_cancel();
  place.run_for(seconds(5));
  CHECK_EQ(say(place, names, "www.example.com"), nobody);
  place.name_server.mode = reply::answer;
  place.loop.spawn(four.run(again.token()));
  place.run_for(seconds(20));
  CHECK_EQ(say(place, names, "www.example.com"), www4); // the failure is forgotten too
  again.request_cancel();
  CHECK(place.run_to_the_end());
}

TEST_CASE("net-config resolver: more servers than three are left out") {
  office place;
  place.router6 = office::router::managed;
  place.dhcp6.name_servers = 3;
  net::leased_address four(place.machine, place.loop, {.seed = {1, 2}});
  net::any_address6 six(place.machine, place.loop, {.seed = {3, 4}});
  net::resolver names(place.machine, place.loop, {.seed = {5, 6}}, four, six);
  io::cancel_source stop;
  place.loop.spawn(four.run(stop.token()));
  place.loop.spawn(six.run(stop.token()));
  place.run_for(seconds(20));
  REQUIRE(four.now().name_servers.size() + six.now().name_servers.size() == 4);
  CHECK_EQ(say(place, names, "www.example.com"), www4);
  CHECK_EQ(names.servers().size(), 3u);
  stop.request_cancel();
  CHECK(place.run_to_the_end());
}

TEST_CASE("net-config resolver: a limit is timed_out") {
  four_lab t;
  t.start();
  t.place.name_server.mode = reply::silent;
  std::optional<dns::result> found;
  t.place.loop.spawn(look(t.names, "www.example.com", family::ipv4, milliseconds(300), &found));
  t.place.run_for(milliseconds(301));
  REQUIRE(found);
  CHECK(found->code == status::timed_out);
  CHECK(t.end());
}

namespace {
task<void> connect_to(auto& connector, const char* name, std::uint16_t port,
                      std::optional<dns::connect_status>* out) {
  const auto made = co_await connector.connect(name, port, {});
  *out = made.status;
}
} // namespace

TEST_CASE("net-config resolver: dns::connector connects by name with it") {
  four_lab t;
  t.start();
  t.place.name_server.hosts[1] = {.name = "shop.test", .address = net::testing::addr(1)};
  auto listener = t.place.network.hosts[1]->net.tcp_listen(80); // on 10.0.0.1
  net::legacy::tcp_stream_source streams{net::tcp_stream_source{&t.place.machine}};
  dns::connector connector(t.names, streams, t.place.loop);
  std::optional<dns::connect_status> ended;
  t.place.loop.spawn(connect_to(connector, "shop.test", 80, &ended));
  t.place.run_for(seconds(2));
  CHECK(ended == dns::connect_status::connected);
  CHECK(t.end());
}

TEST_CASE("net-config resolver: one that goes before its lookup panics") {
  const auto too_soon = [](void*) {
    office place;
    net::leased_address address(place.machine, place.loop, {.seed = {1, 2}});
    io::cancel_source stop;
    place.loop.spawn(address.run(stop.token()));
    place.run_for(seconds(20));
    place.name_server.mode = reply::silent;
    std::optional<dns::result> found;
    net::resolver names(place.machine, place.loop, {.seed = {3, 4}}, address);
    place.loop.spawn(look(names, "www.example.com", family::ipv4, seconds(9), &found));
    place.run_for(seconds(1));
  };
  const auto end = testing::run_in_child(too_soon, nullptr, true);
  CHECK(end.how == testing::child_end::kind::aborted);
  CHECK(end.text.contains("lookups_ == 0")); // and not what the executor says after it
}
