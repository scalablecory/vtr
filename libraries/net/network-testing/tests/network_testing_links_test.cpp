// The links of a made_up_network: its neighborhood, and the machines that a test puts there.
#include <vtr/net/testing/made_up_network.hpp>

#include <array>
#include <cstdio>
#include <string_view>
#include <utility>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/neighborhood_contract.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::made_up_link;
using net::testing::made_up_neighbor;
using net::testing::made_up_network;

namespace {

constexpr io::ipv4_address nowhere{};
constexpr io::ipv6_endpoint group{io::ipv6_address::mapped(mdns::group), mdns::port};

struct contract_fixture {
  made_up_network on;
  made_up_network& network() { return on; }
  static net::link_choice choice() { return {}; }
  bool run(task<void> work) {
    net::run(on, [&](auto&) { return std::move(work); });
    return true;
  }
};

task<void> sees_links(made_up_network& net) {
  auto around = net.neighborhood();
  std::array<net::link_info, 2> links{};
  CHECK_EQ(around.links(links), 1u);
  CHECK(links[0].ipv4 == net.address_on(made_up_link::cable));
  net.after(1_s, [&] { net.join(made_up_link::wireless); });
  bool changed = co_await around.changed({});
  CHECK(changed);
  CHECK_EQ(around.links(links), 2u);
  CHECK(links[1].ipv4 == net.address_on(made_up_link::wireless));
  const std::uint32_t before = links[1].returns;
  net.leave(made_up_link::wireless); // before anybody waits
  changed = co_await around.changed({});
  CHECK(changed);
  CHECK_EQ(around.links(links), 1u);
  net.join(made_up_link::wireless);
  CHECK_EQ(around.links(links), 2u);
  CHECK_EQ(links[1].returns, before + 1);
  auto one = net.neighborhood({.only = "wireless"});
  CHECK_EQ(one.links(links), 1u);
  CHECK(links[0].ipv4 == net.address_on(made_up_link::wireless));
}

// What is sent on one link is heard there alone, and a cable that is out carries nothing.
task<void> one_link_alone(made_up_network& net) {
  auto around = net.neighborhood();
  auto cable = around.join(1), wireless = around.join(2);
  std::array<std::byte, 16> sent;
  using namespace net::testing;
  (void)co_await cable.send_to(network_cases::holding(sent, "hello"), group);
  auto got = co_await neighborhood_cases::hears(net.loop(), cable, "hello");
  CHECK(got.has_value());
  got = co_await neighborhood_cases::hears(net.loop(), wireless, "hello");
  CHECK(!got.has_value());
}

task<void> names_there(made_up_network& net, made_up_neighbor& phone, made_up_neighbor& lamp) {
  io::ipv4_address found = co_await phone.finds("lamp.local");
  CHECK(found == lamp.address());
  found = co_await phone.finds("grinder.local");
  CHECK(found == nowhere);
  net.unplug();
  found = co_await phone.finds("lamp.local"); // the cable is this machine's, and not theirs
  CHECK(found == lamp.address());
}

} // namespace

TEST_CASE("made-up links: the neighborhood passes its contract suite") {
  for (const char* const name : net::testing::neighborhood_case_names) {
    contract_fixture fixture;
    const auto got = net::testing::run_neighborhood_case(fixture, name);
    if (!got.ok())
      std::printf("%s: line %d: %s\n", got.suite_case, got.line, got.expr);
    CHECK(got.ok());
  }
}

TEST_CASE("made-up links: the machine goes to a link and leaves it, and the program is told") {
  made_up_network net;
  net::run(net, [](auto& on) { return sees_links(on); });
}

TEST_CASE("made-up links: a machine that slept is told of, on the same links") {
  made_up_network net;
  static made_up_network* asleep = nullptr;
  asleep = &net;
  const char* const wrong = net::run(net, [](auto& on) {
    return net::testing::neighborhood_cases::tells_of_a_sleep(
        on, {}, [] { asleep->has_slept(time::nanoseconds(1)); });
  });
  CHECK_EQ(std::string_view(wrong != nullptr ? wrong : ""), "");
}

TEST_CASE("made-up links: what is sent on one is heard on it alone") {
  made_up_network net;
  net.join(made_up_link::wireless);
  net::run(net, [](auto& on) { return one_link_alone(on); });
}

TEST_CASE("made-up links: two neighbors find each other, whatever this machine's cable does") {
  made_up_network net;
  made_up_neighbor phone(net, made_up_link::cable, "phone");
  made_up_neighbor lamp(net, made_up_link::cable, "lamp");
  net::run(net, [&](auto& on) { return names_there(on, phone, lamp); });
  CHECK(phone.knows("lamp.local") == lamp.address());
}

TEST_CASE("made-up links: a second neighbor with the same name takes another") {
  made_up_network net;
  made_up_neighbor one(net, made_up_link::cable, "lamp");
  made_up_neighbor two(net, made_up_link::cable, "lamp");
  CHECK(std::string_view(one.name()) == "lamp");
  CHECK(std::string_view(two.name()) == "lamp-2");
}
