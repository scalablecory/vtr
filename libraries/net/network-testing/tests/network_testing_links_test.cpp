// The links of a made_up_network: its neighborhood, and the machines that a test puts there.
#include <vtr/net/testing/made_up_network.hpp>

#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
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

constexpr io::ipv6_endpoint group6{mdns::group6, mdns::port};
constexpr io::ipv4_address elsewhere = io::ipv4_address::from_octets(192, 0, 2, 77);

// How often `text` comes within a second.
task<int> times_heard(made_up_network& net, net::testing::made_up_group_socket& at,
                      std::string_view text) {
  int count = 0;
  std::array<std::byte, 2048> room;
  io::cancel_source late;
  const exec::executor::deadline limit(net.loop(), late, net.loop().now() + 1_s);
  while (true) {
    const auto got = co_await at.receive_from(vtr::lease::borrow(room), late.token());
    if (!got.status)
      co_return count;
    const auto bytes = got.buffer.bytes();
    const std::string_view said(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    count += said.find(text) != std::string_view::npos ? 1 : 0;
  }
}

// How often a printer's model is said when somebody asks its group for printers.
task<int> models_heard(made_up_network& net, const io::ipv6_endpoint& ask_there) {
  auto around = net.neighborhood();
  auto cable = around.join(1);
  std::array<std::byte, 256> room;
  vtr::lease question = vtr::lease::borrow(room);
  dns::writer message(question.spare());
  dns::name printers;
  (void)printers.assign("_ipp._tcp.local");
  message.write_header({.qdcount = 1});
  message.write_question(printers, dns::type_ptr, dns::class_in);
  question.commit(static_cast<std::uint32_t>(message.size()));
  (void)co_await cable.send_to(std::move(question), ask_there);
  co_return co_await times_heard(net, cable, "ty=Model 5");
}
int models(made_up_network& net, const io::ipv6_endpoint& ask_there = group) {
  int count = 0;
  static constexpr auto into = [](made_up_network& on, io::ipv6_endpoint there,
                                  int& out) -> task<void> {
    out = co_await models_heard(on, there);
  };
  net::run(net, [&](auto& on) { return into(on, ask_there, count); });
  return count;
}

void pass(made_up_network& net, time::duration time) {
  net::run(net, [&](auto& on) -> task<void> {
    static constexpr auto wait = [](made_up_network& here, time::duration so_long) -> task<void> {
      (void)co_await io::pause_until(here.loop(), here.loop().now() + so_long, {});
    };
    return wait(on, time);
  });
}

net::testing::made_up_neighbor_config printer(net::testing::made_up_addresses addresses = {}) {
  return {.offers = {{"Kitchen printer", "_ipp._tcp", 631, {"ty=Model 5"}}},
          .addresses = addresses};
}

} // namespace

TEST_CASE("made-up links: a neighbor offers what the test says, and is silent without its plug") {
  made_up_network net;
  made_up_neighbor there(net, made_up_link::cable, "hall", printer());
  net.settle();
  CHECK_EQ(std::string_view(there.offer_name(0)), "Kitchen printer");
  pass(net, 3_s); // it has announced
  CHECK_EQ(models(net), 1);
  there.unplug();
  pass(net, 2_s);
  CHECK_EQ(models(net), 0);
  there.plug_in();
  CHECK(models(net) >= 1);
}

TEST_CASE("made-up links: a second machine that offers the same name takes another for it") {
  made_up_network net;
  made_up_neighbor one(net, made_up_link::cable, "hall", printer());
  made_up_neighbor two(net, made_up_link::cable, "attic", printer());
  CHECK_EQ(std::string_view(two.offer_name(0)), "Kitchen printer (2)");
}

TEST_CASE("made-up links: a neighbor has the addresses that the test says, and hears there") {
  using net::testing::made_up_addresses;
  for (const auto addresses : {made_up_addresses::ipv4, made_up_addresses::ipv6,
                               made_up_addresses::link_local, made_up_addresses::both}) {
    made_up_network net;
    const made_up_neighbor there(net, made_up_link::cable, "hall", printer(addresses));
    const bool four = addresses == made_up_addresses::ipv4 || addresses == made_up_addresses::both;
    const bool six = addresses != made_up_addresses::ipv4;
    CHECK_EQ(!there.address().is_any(), four);
    CHECK_EQ(there.link_local().is_link_local(), six);
    CHECK_EQ(there.address6().is_any(),
             addresses == made_up_addresses::ipv4 || addresses == made_up_addresses::link_local);
    pass(net, 3_s);
    CHECK_EQ(models(net, group), four ? 1 : 0);
    pass(net, 3_s);
    CHECK_EQ(models(net, group6), six ? 1 : 0);
  }
}

TEST_CASE("made-up links: a neighbor with another address tells everybody") {
  made_up_network net;
  made_up_neighbor phone(net, made_up_link::cable, "phone");
  made_up_neighbor there(net, made_up_link::cable, "hall", printer());
  there.give_address(elsewhere);
  pass(net, 3_s);
  CHECK(phone.knows("hall.local") == elsewhere);
}

TEST_CASE("made-up links: a neighbor says something else of what it offers, and is switched off, "
          "while a program runs") {
  static constexpr auto evening = [](made_up_network& on, made_up_neighbor& there,
                                     made_up_neighbor& phone) -> task<void> {
    auto around = on.neighborhood();
    auto here = around.join(1);
    there.describe_as(0, {"ty=Model 6", "status=no paper"});
    const int heard = co_await times_heard(on, here, "status=no paper");
    CHECK(heard >= 1); // nobody asked
    co_await on.loop().sleep_for(3_s);
    CHECK(phone.knows("hall.local") == there.address());
    there.switch_off();
    co_await on.loop().sleep_for(3_s);
    CHECK(phone.knows("hall.local") == nowhere); // without a goodbye for two minutes
  };
  made_up_network net;
  made_up_neighbor phone(net, made_up_link::cable, "phone");
  made_up_neighbor there(net, made_up_link::cable, "hall", printer());
  net::run(net, [&](auto& on) { return evening(on, there, phone); });
  CHECK_EQ(models(net), 0);
  using text = std::vector<std::string>;
  int refused = 0;
  const auto say = [&](std::size_t which, const text& said) {
    try {
      there.describe_as(which, said);
    } catch (const vtr::invalid_argument&) {
      ++refused;
    }
  };
  say(0, {std::string(256, 'x')});
  CHECK_EQ(refused, 1);
  say(0, text(8, std::string(255, 'x'))); // more than one message
  CHECK_EQ(refused, 2);
  say(1, {"ty=Model 7"}); // it offers one thing
  CHECK_EQ(refused, 3);
  say(0, {std::string(255, 'x')});
  CHECK_EQ(refused, 3);
}

TEST_CASE("made-up links: what a neighbor may offer") {
  using net::testing::made_up_neighbor_config;
  CHECK(printer().valid());
  CHECK(made_up_neighbor_config{}.valid());
  made_up_neighbor_config many = printer();
  many.offers.resize(made_up_neighbor_config::most_offers, many.offers.front());
  CHECK(many.valid());
  many.offers.push_back(many.offers.front());
  CHECK(!many.valid());
  made_up_neighbor_config wordy = printer();
  wordy.offers.front().text = {std::string(255, 'x')};
  CHECK(wordy.valid());
  wordy.offers.front().text = {std::string(256, 'x')};
  CHECK(!wordy.valid());
}

TEST_CASE("made-up links: a radio loses and doubles as much as the test says") {
  static constexpr auto say = [](made_up_network& on, made_up_neighbor& from,
                                 int& out) -> task<void> {
    auto around = on.neighborhood();
    auto here = around.join(1);
    for (int i = 0; i < 100; ++i)
      co_await from.says("phone.local", elsewhere, 60);
    out = co_await times_heard(on, here, "phone");
  };
  for (const unsigned lost : {0u, 30u, 100u})
    for (const unsigned twice : {0u, 100u}) {
      made_up_network net({.seed = 7});
      made_up_neighbor phone(net, made_up_link::cable, "phone");
      net.radio(made_up_link::cable, {.lost = lost, .twice = twice});
      int heard = 0;
      net::run(net, [&](auto& on) { return say(on, phone, heard); });
      const int copies = twice == 0 ? 1 : 2;
      if (lost == 30)
        CHECK(heard >= 55 * copies && heard <= 85 * copies);
      else
        CHECK(heard >= (lost == 0 ? 100 * copies : 0) && heard <= (lost == 0 ? 110 * copies : 0));
    }
}

TEST_CASE("made-up links: a service that none can offer is refused") {
  made_up_network net;
  for (const char* const type : {"ipp", "_ipp._tcp.local"}) {
    bool refused = false;
    try {
      const made_up_neighbor there(net, made_up_link::cable, "hall",
                                   {.offers = {{"Kitchen printer", type, 631}}});
    } catch (const vtr::invalid_argument&) {
      refused = true;
    }
    CHECK(refused);
  }
  const made_up_neighbor after(net, made_up_link::cable, "hall"); // nothing is left of them
  CHECK_EQ(std::string_view(after.name()), "hall");
}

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
