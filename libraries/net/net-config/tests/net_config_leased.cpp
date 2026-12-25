// net_config_test: leased_address in good networks and bad ones, and the DHCP part that
// any_address shares with it.
#include "address_history.hpp"

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::address_state;
using net::address_trouble;
using net::leased_address;
using net::testing::addr;
using net::testing::manner;
using net::testing::office;
using time::seconds;
using history = address_history<leased_address, address_state>;

namespace {
constexpr random::key secret{1, 2};

// A machine with a leased_address and what it told.
struct lab {
  net::testing::office office;
  leased_address address{office.machine, office.loop, {.seed = secret}};
  history heard;
  io::cancel_source stop;
  void start() { office.loop.spawn(heard.follow(address, office.loop, stop.token())); }
  bool end() {
    stop.request_cancel();
    return office.run_to_the_end();
  }
};
} // namespace

TEST_CASE("net-config: a leased address comes with its name server, and nothing is wrong") {
  lab t;
  CHECK(t.address.now() == address_state{});
  CHECK(t.address.now().trouble == address_trouble::not_running);
  t.start();
  t.office.run_for(seconds(20));
  const address_state now = t.address.now();
  CHECK(now.address == addr(50));
  CHECK(now.from_server);
  CHECK(now.trouble == address_trouble::none);
  REQUIRE(now.name_servers.size() == 1u);
  CHECK(now.name_servers[0] == addr(1));
  CHECK(t.office.machine.interface().address == addr(50));
  // Told once as waiting and once as there: nothing in between is wrong.
  REQUIRE(t.heard.told.size() == 2u);
  CHECK(t.heard.told[0].state.trouble == address_trouble::pending);
  CHECK(t.heard.last() == now);
  // A renewal of the same is no news.
  t.office.run_for(seconds(3600 * 3));
  CHECK_EQ(t.heard.told.size(), 2u);
  CHECK(t.office.dhcp.requests >= 5u);
  CHECK(t.end());
  CHECK_EQ(t.office.dhcp.releases, 1u);
  CHECK(t.address.now() == address_state{});
  CHECK(t.office.machine.interface().address.is_any());
}

TEST_CASE("net-config: without an address the trouble is what became of the last question") {
  struct way {
    manner server;
    address_trouble why;
  };
  for (const way& each : {way{manner::silent, address_trouble::silence},
                          way{manner::refuses, address_trouble::refused},
                          way{manner::offers_wrong, address_trouble::strange_messages},
                          way{manner::stops_short, address_trouble::unconfirmed}}) {
    lab t;
    t.office.dhcp.now = each.server;
    t.start();
    t.office.run_for(seconds(25));
    CHECK(t.address.now().address.is_any());
    CHECK(!t.address.now().from_server);
    CHECK_EQ(std::string(describe(t.address.now().trouble)), describe(each.why));
    // The server gets better manners, and an address makes the trouble go.
    t.office.dhcp.now = manner::honest;
    t.office.run_for(seconds(100));
    CHECK(t.address.now().address == addr(50));
    CHECK(t.address.now().trouble == address_trouble::none);
    CHECK(t.end());
  }
}

TEST_CASE("net-config: an old refusal gives way to a new silence at the next question") {
  lab t;
  t.office.dhcp.now = manner::refuses;
  t.start();
  t.office.run_for(seconds(50));
  CHECK(t.address.now().trouble == address_trouble::refused);
  t.office.dhcp.now = manner::silent;
  t.office.run_for(seconds(140));
  CHECK(t.address.now().trouble == address_trouble::silence);
  CHECK(t.end());
}

TEST_CASE("net-config: an address that another machine has is said to be taken until another "
          "comes") {
  lab t;
  t.office.network.add_host(50);
  t.start();
  t.office.run_for(seconds(60));
  CHECK(t.heard.had(address_trouble::taken));
  // The pause after it is no silence of the server's.
  CHECK(!t.heard.had(address_trouble::silence));
  CHECK(t.address.now().address == addr(51));
  CHECK_EQ(t.office.dhcp.declines, 1u);
  CHECK(t.end());
}

TEST_CASE("net-config: a server that falls silent after a DECLINE is said to be silent") {
  lab t;
  t.office.network.add_host(50);
  t.start();
  REQUIRE(t.office.network.run_until([&t] { return t.office.dhcp.declines == 1; }, seconds(30)));
  t.office.dhcp.now = manner::silent;
  t.office.run_for(seconds(9));
  CHECK(t.address.now().trouble == address_trouble::taken);
  t.office.run_for(seconds(60));
  CHECK(t.address.now().trouble == address_trouble::silence);
  CHECK(t.end());
}

TEST_CASE("net-config: a lease without a name server names none") {
  lab t;
  t.office.dhcp.tells_name_server = false;
  t.start();
  t.office.run_for(seconds(20));
  CHECK(t.address.now().address == addr(50));
  CHECK(t.address.now().name_servers.empty());
  CHECK(!t.office.dhcp.wants_broadcast); // it hears answers that are for it alone
  CHECK(t.end());
}

TEST_CASE("net-config: a lease that ends unrenewed is said to be over, and then the silence") {
  lab t;
  t.start();
  t.office.run_for(seconds(60));
  t.office.dhcp.now = manner::silent;
  t.office.run_for(seconds(3600 - 60 + 1));
  CHECK(t.address.now().address.is_any());
  CHECK(t.address.now().trouble == address_trouble::lease_over);
  CHECK(t.address.now().name_servers.empty());
  t.office.run_for(seconds(20));
  CHECK(t.address.now().trouble == address_trouble::silence);
  // While it had the address, the questions without an answer were nobody's trouble.
  REQUIRE(t.heard.told.size() == 4u);
  CHECK(t.end());
}

TEST_CASE("net-config: an address that another machine takes away is replaced") {
  lab t;
  t.start();
  t.office.run_for(seconds(20));
  t.office.network.add_host(77, false).net.configure({addr(50), 24, {}}); // and announces it
  t.office.run_for(seconds(2));
  // It is gone at once, for who asks and who waits.
  CHECK(t.address.now().address.is_any());
  CHECK(t.address.now().trouble == address_trouble::taken);
  t.office.dhcp.next = addr(60);
  t.office.run_for(seconds(60));
  CHECK(t.address.now().address == addr(60));
  CHECK(t.end());
}

TEST_CASE("net-config: in another network the address goes at once and is asked for anew") {
  lab t;
  t.address.cable_in(); // nothing runs: nothing happens
  t.start();
  t.office.run_for(seconds(20));
  t.office.dhcp.next = addr(80);
  const unsigned before = t.office.dhcp.discovers;
  t.address.cable_in();
  t.office.run_for(time::milliseconds(100));
  CHECK(t.address.now().address.is_any());
  CHECK(t.address.now().trouble == address_trouble::pending);
  t.office.run_for(seconds(20));
  CHECK(t.address.now().address == addr(80));
  CHECK_EQ(t.office.dhcp.discovers, before + 1);
  CHECK(!t.heard.had(address_trouble::silence));
  CHECK(t.end());
}

TEST_CASE("net-config: the trouble of the old network is no matter in another") {
  lab t;
  t.office.dhcp.now = manner::silent;
  t.start();
  t.office.run_for(seconds(20));
  REQUIRE(t.address.now().trouble == address_trouble::silence);
  t.address.cable_in();
  CHECK(t.address.now().trouble == address_trouble::pending);
  t.office.run_for(time::milliseconds(100));
  CHECK(t.address.now().trouble == address_trouble::pending);
  CHECK(t.end());
}

TEST_CASE("net-config: an address that the program takes from the stack is not told") {
  lab t;
  t.start();
  t.office.run_for(seconds(20));
  REQUIRE(t.address.now().address == addr(50));
  t.office.machine.configure({}); // the DHCP client does not know
  CHECK(t.address.now().address.is_any());
  CHECK(!t.address.now().from_server);
  CHECK(t.end());
}

TEST_CASE("net-config: a second address object on a stack is refused, and the first goes on") {
  lab t;
  t.start();
  bool refused = false;
  try {
    leased_address again(t.office.machine, t.office.loop, {.seed = secret});
  } catch (const state_conflict& e) {
    refused = e.is(errc::address_in_use);
  }
  CHECK(refused);
  t.office.run_for(seconds(20));
  CHECK(t.address.now().address == addr(50));
  t.office.network.add_host(77, false).net.configure({addr(50), 24, {}});
  t.office.dhcp.next = addr(60);
  t.office.run_for(seconds(60));
  CHECK(t.address.now().address == addr(60)); // its hook is still there
  CHECK(t.end());
}

TEST_CASE("net-config: an address object that has gone leaves its port and its hook free") {
  office office;
  auto address = std::make_unique<leased_address>(office.machine, office.loop,
                                                  net::leased_address_config{.seed = secret});
  io::cancel_source stop;
  office.loop.spawn(address->run(stop.token()));
  office.run_for(seconds(20));
  stop.request_cancel();
  REQUIRE(office.run_to_the_end());
  address.reset();
  // The stack loses an address given by hand: it has nobody to tell.
  office.machine.configure({addr(50), 24, {}});
  office.run_for(seconds(1));
  office.network.add_host(77, false).net.configure({addr(50), 24, {}});
  office.run_for(seconds(5));
  CHECK(office.machine.address_lost());
  leased_address again(office.machine, office.loop, {.seed = secret});
  CHECK(again.now().address.is_any());
}

TEST_CASE("net-config: run() may run again, and asks from the start") {
  lab t;
  t.start();
  t.office.run_for(seconds(20));
  REQUIRE(t.end());
  t.office.dhcp.now = manner::silent;
  io::cancel_source stop;
  history again;
  t.office.loop.spawn(again.follow(t.address, t.office.loop, stop.token()));
  t.office.run_for(seconds(2));
  CHECK(t.address.now().trouble == address_trouble::pending); // not what the first run met
  t.office.run_for(seconds(10));
  CHECK(t.address.now().trouble == address_trouble::silence);
  t.office.dhcp.now = manner::honest;
  t.office.run_for(seconds(60));
  CHECK(t.address.now().address == addr(50));
  stop.request_cancel();
  CHECK(t.office.run_to_the_end());
}

TEST_CASE("net-config: a machine without memory for a message says so, and recovers") {
  using pages = alloc::allocator_ref<sim::faulty_allocator<>>;
  using address_type = net::basic_leased_address<pages>;
  office office;
  sim::faulty_allocator<> memory(7);
  memory.fail_after = 0;
  address_type address(office.machine, office.loop, {.seed = secret}, pages(memory));
  address_history<address_type, address_state> heard;
  io::cancel_source stop;
  office.loop.spawn(heard.follow(address, office.loop, stop.token()));
  office.run_for(seconds(10));
  CHECK(address.now().trouble == address_trouble::no_buffer);
  CHECK_EQ(office.dhcp.discovers, 0u);
  CHECK(memory.refusals() < 20u); // it does not spin on the failure
  memory.recover();
  office.run_for(seconds(60));
  CHECK(address.now().address == addr(50));
  CHECK(address.now().trouble == address_trouble::none);
  stop.request_cancel();
  CHECK(office.run_to_the_end());
}

TEST_CASE("net-config: the host name is copied, and one that is not allowed is refused") {
  office office;
  char name[] = "coffee-machine";
  net::detail::host_name_copy copy(name);
  std::memset(name, 'x', sizeof name - 1);
  CHECK_EQ(std::string(copy.get()), "coffee-machine");
  CHECK(net::detail::host_name_copy(nullptr).get() == nullptr);
  const std::string longest(63, 'a');
  CHECK(net::leased_address_config{.seed = secret, .hostname = longest.c_str()}.valid());
  CHECK_EQ(std::string(net::detail::host_name_copy(longest.c_str()).get()), longest);
  leased_address holder(office.machine, office.loop, {.seed = secret, .hostname = name});
  for (const std::string& bad :
       {std::string(), std::string(64, 'a'), std::string("two words"), std::string("k\xc3\xbc")}) {
    // Said before anything else, such as that the port is taken.
    bool refused = false;
    try {
      leased_address address(office.machine, office.loop,
                             {.seed = secret, .hostname = bad.c_str()});
    } catch (const invalid_argument&) {
      refused = true;
    }
    CHECK(refused);
  }
}
