// net::machine_name on a network with links: two programs of one computer with one name, a computer
// in two networks, a port that cannot be had, and a computer that finds itself. On the made-up
// network, where a minute takes a moment.
#include <vtr/neighbors/machine_name.hpp>

#include <string>
#include <string_view>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using mdns::trouble;
using net::testing::made_up_link;
using net::testing::made_up_network;
using neighbor = net::testing::made_up_neighbor;

namespace {

constexpr io::ipv4_address nowhere{};
constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

// Two programs of this computer are both called coffee. The second ends and says goodbye; the
// first has a second to say that the name stays (RFC 6762 6.6, 10.1).
task<void> one_of_two_ends(made_up_network& net, neighbor& phone) {
  net::machine_name first(net, {.hostname = "coffee"});
  net::machine_name second(net, {.hostname = "coffee"});
  io::cancel_source first_ends, second_ends;
  net.loop().spawn(first.run(first_ends.token()));
  net.loop().spawn(second.run(second_ends.token()));
  const auto name = co_await first.wait_for_name();
  const auto other = co_await second.wait_for_name();
  REQUIRE(name && other);
  CHECK(std::string_view(*name) == "coffee"); // one computer: no conflict (RFC 6762 9)
  CHECK(std::string_view(*other) == "coffee");
  co_await net.loop().sleep_for(3_s);
  const io::ipv4_address here = net.address_on(made_up_link::cable);
  CHECK(phone.knows("coffee.local") == here);

  const time::instant ended = net.loop().now();
  second_ends.request_cancel();
  co_await net.loop().sleep_for(500_ms);
  CHECK(phone.times_told("coffee.local", here, ended) >= 1u); // before the second is over
  co_await net.loop().sleep_for(2_s);
  CHECK(phone.knows("coffee.local") == here); // without a question
  co_await net.loop().sleep_for(1_min);
  const io::ipv4_address found = co_await phone.finds("coffee.local");
  CHECK(found == here);
  CHECK(std::string_view(first.now().name) == "coffee");
  CHECK(second.now().trouble == trouble::not_running);

  first_ends.request_cancel(); // the last one: now the name goes
  co_await net.loop().sleep_for(2_s);
  CHECK(phone.knows("coffee.local") == nowhere);
}

// This computer is in two networks, and the first one goes away and comes back.
task<void> first_network_goes(made_up_network& net, neighbor& desk, neighbor& sofa) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  const auto named = co_await name.wait_for_name();
  CHECK(named.has_value());
  co_await net.loop().sleep_for(3_s);
  CHECK(name.now().trouble == trouble::none);
  CHECK_EQ(name.now().links, 2u);
  CHECK_EQ(name.now().links_without, 0u);
  const io::ipv4_address by_cable = net.address_on(made_up_link::cable);
  const io::ipv4_address by_air = net.address_on(made_up_link::wireless);
  io::ipv4_address found = co_await desk.finds("coffee.local");
  CHECK(found == by_cable);
  found = co_await sofa.finds("coffee.local");
  CHECK(found == by_air);

  net.leave(made_up_link::cable);
  co_await net.loop().sleep_for(5_s);
  CHECK_EQ(name.now().links, 1u);
  found = co_await sofa.finds("coffee.local");
  CHECK(found == by_air);
  found = co_await desk.finds("coffee.local");
  CHECK(found == nowhere);

  // Back with the same address: asked for again before it is told (RFC 6762 10.2).
  time::instant from = net.loop().now();
  net.join(made_up_link::cable);
  co_await net.loop().sleep_for(5_s);
  CHECK_EQ(desk.probes_heard("coffee.local", from), 3u);
  CHECK_EQ(sofa.probes_heard("coffee.local", from), 0u);
  found = co_await desk.finds("coffee.local");
  CHECK(found == by_cable);

  // Twice within a second: one new start, in the network where it happened.
  from = net.loop().now();
  for (int i = 0; i < 2; ++i) {
    net.leave(made_up_link::cable);
    co_await net.loop().sleep_for(200_ms);
    net.join(made_up_link::cable);
    co_await net.loop().sleep_for(200_ms);
  }
  co_await net.loop().sleep_for(5_s);
  CHECK(desk.probes_heard("coffee.local", from) >= 3u);
  CHECK(desk.probes_heard("coffee.local", from) <= 5u); // the first start may have begun
  CHECK_EQ(sofa.probes_heard("coffee.local", from), 0u);
  // Nobody was given an address of the other network, at any time (RFC 6762 6.2, 14).
  CHECK_EQ(desk.times_told("coffee.local", by_air, time::instant::min()), 0u);
  CHECK_EQ(sofa.times_told("coffee.local", by_cable, time::instant::min()), 0u);
  end.request_cancel();
}

// It comes back so soon that the program sees one change and no link that is gone.
task<void> comes_back_at_once(made_up_network& net, neighbor& desk) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  const auto named = co_await name.wait_for_name();
  CHECK(named.has_value());
  co_await net.loop().sleep_for(3_s);
  const time::instant from = net.loop().now();
  net.leave(made_up_link::cable);
  net.join(made_up_link::cable);
  co_await net.loop().sleep_for(5_s);
  CHECK_EQ(desk.probes_heard("coffee.local", from), 3u);
  CHECK(name.now().trouble == trouble::none);
  end.request_cancel();
}

// The computer sleeps for an hour, and its links are as they were. Nobody says anything to it.
task<void> sleeps_an_hour(made_up_network& net, neighbor& desk, neighbor& sofa) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  co_await net.loop().sleep_for(10_s);
  CHECK_EQ(name.now().links_without, 0u);
  const io::ipv4_address here = net.address_on(made_up_link::cable);
  for (int time = 0; time < 2; ++time) {
    const time::instant woke = net.loop().now();
    net.has_slept(time::minutes(60));
    co_await net.loop().sleep_for(10_s);
    // Asked for again on each link, once, and told again (RFC 6762 8).
    CHECK_EQ(desk.probes_heard("coffee.local", woke), 3u);
    CHECK_EQ(sofa.probes_heard("coffee.local", woke), 3u);
    CHECK_EQ(desk.times_told("coffee.local", here, woke), 2u);
    CHECK_EQ(name.now().links_without, 0u);
  }
  const time::instant quiet = net.loop().now();
  co_await net.loop().sleep_for(1_min);
  CHECK_EQ(desk.probes_heard("coffee.local", quiet), 0u);
  end.request_cancel();
}

// Somebody asks for the name as soon as the computer wakes. It may be another's by now, so nothing
// is said before it was asked for again.
task<void> asked_on_waking(made_up_network& net, neighbor& desk, neighbor& sofa) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  // Who waits for changes looks each five seconds: not in the three that the question takes.
  co_await net.loop().sleep_for(11_s);
  const time::instant woke = net.loop().now();
  net.has_slept(time::minutes(60));
  io::ipv4_address found = co_await sofa.finds("coffee.local");
  CHECK(found == nowhere);
  CHECK(net.loop().now() - woke == 3_s);
  CHECK_EQ(sofa.probes_heard("coffee.local", woke), 3u); // before anything else would have seen it
  CHECK_EQ(desk.probes_heard("coffee.local", woke), 3u); // the question was for one, all ask
  found = co_await sofa.finds("coffee.local");
  CHECK(found == net.address_on(made_up_link::wireless));
  co_await net.loop().sleep_for(10_s);
  CHECK_EQ(sofa.probes_heard("coffee.local", woke), 3u); // and not once more
  end.request_cancel();
}

// It comes back while the work on it is ending: whenever that is, the name is there again.
task<void> comes_back_meanwhile(made_up_network& net, neighbor& desk) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  const auto named = co_await name.wait_for_name();
  CHECK(named.has_value());
  for (int turns = 0; turns < 10; ++turns) {
    net.leave(made_up_link::cable);
    for (int turn = 0; turn < turns; ++turn)
      co_await net.loop().yield();
    net.join(made_up_link::cable);
    co_await net.loop().sleep_for(3_s);
    CHECK(name.now().trouble == trouble::none);
    const io::ipv4_address found = co_await desk.finds("coffee.local");
    CHECK(found == net.address_on(made_up_link::cable));
  }
  end.request_cancel();
}

// A link comes while a name is looked for on another.
task<void> link_comes_meanwhile(made_up_network& net, io::ipv4_address printer) {
  net::machine_name name(net, {.hostname = "coffee"});
  net.after(1_s, [&net] { net.join(made_up_link::cable); });
  const auto found = co_await name.find("printer.local");
  CHECK(found && *found == printer);
}

// The router gives this computer another address.
task<void> address_changes(made_up_network& net, neighbor& desk) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  const auto named = co_await name.wait_for_name();
  CHECK(named.has_value());
  co_await net.loop().sleep_for(3_s);
  constexpr auto next = io::ipv4_address::from_octets(192, 0, 2, 77);
  net.give_address(made_up_link::cable, next);
  co_await net.loop().sleep_for(5_s);
  CHECK(desk.knows("coffee.local") == next);
  const io::ipv4_address found = co_await desk.finds("coffee.local");
  CHECK(found == next);
  end.request_cancel();
}

// Another machine on the cable is coffee, and nobody on the wireless is.
task<void> taken_on_one_link(made_up_network& net, neighbor& other, neighbor& sofa) {
  net::machine_name name(net, {.hostname = "coffee"}, page);
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  co_await net.loop().sleep_for(8_s);
  CHECK(std::string_view(name.now().name) == "coffee-2");
  CHECK(name.now().trouble == trouble::none);
  CHECK_EQ(name.now().links_without, 0u);
  io::ipv4_address found = co_await other.finds("coffee-2.local");
  CHECK(found == net.address_on(made_up_link::cable));
  found = co_await sofa.finds("coffee-2.local"); // one name on both
  CHECK(found == net.address_on(made_up_link::wireless));
  found = co_await sofa.finds("coffee.local");
  CHECK(found == nowhere);
  CHECK(std::string_view(other.name()) == "coffee");
  CHECK(std::string_view(name.service_name(0)) == "Coffee machine"); // that one is free
  end.request_cancel();
}

// The network goes, and with it the work that had the name. What the program was given is still
// there to read: its text is the name's own.
task<void> name_outlives_its_link(made_up_network& net) {
  net::machine_name name(net, {.hostname = "coffee"}, page);
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  const auto named = co_await name.wait_for_name();
  REQUIRE(named.has_value());
  const char* const offered = name.service_name(0);
  REQUIRE(offered != nullptr);
  net.leave(made_up_link::cable);
  co_await net.loop().sleep_for(5_s);
  CHECK(name.name() == nullptr);
  CHECK(name.service_name(0) == nullptr);
  CHECK(std::string_view(*named) == "coffee");
  CHECK(std::string_view(offered) == "Coffee machine");
  end.request_cancel();
}

// Cable and wireless are bridged by the router: this computer hears itself on both.
task<void> two_links_are_one(made_up_network& net, neighbor& phone) {
  net::machine_name name(net, {.hostname = "coffee"}, page);
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  co_await net.loop().sleep_for(1_min);
  CHECK(std::string_view(name.now().name) == "coffee"); // no conflict with itself (RFC 6762 14)
  CHECK(name.now().trouble == trouble::none);
  CHECK(std::string_view(name.service_name(0)) == "Coffee machine");
  for (const made_up_link each : {made_up_link::cable, made_up_link::wireless}) // twice (8.3)
    CHECK(phone.times_told("coffee.local", net.address_on(each), time::instant::min()) >= 2u);
  const io::ipv4_address found = co_await phone.finds("coffee.local");
  CHECK(found == net.address_on(made_up_link::cable) ||
        found == net.address_on(made_up_link::wireless));
  end.request_cancel();
}

// Another program keeps port 5353 to itself, and gives it back later.
task<void> port_is_kept(made_up_network& net, io::ipv4_address printer) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source end;
  bool ended = false;
  const auto run = [](auto& it, io::cancel_token stop, bool& over) -> task<void> {
    co_await it.run(stop);
    over = true;
  };
  net.loop().spawn(run(name, end.token(), ended));
  const auto got = co_await name.wait_for_name(5_s);
  CHECK(!got && got.error() == io::error::timed_out);
  CHECK(name.now().trouble == trouble::port_taken);
  CHECK_EQ(name.now().links_without, 1u);
  const auto found = co_await name.find("printer.local");
  CHECK(found && *found == printer);
  net.keep_mdns_port(false);
  const auto later = co_await name.wait_for_name(12_s);
  CHECK(later && std::string_view(*later) == "coffee");
  CHECK(!ended);
  end.request_cancel();
  co_await net.loop().sleep_for(1_s);
  CHECK(ended);
}

task<void> finds_itself(made_up_network& net) {
  net::machine_name name(net, {.hostname = "coffee"}, page);
  net::machine_name other(net, {.hostname = "laptop"});
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  const auto named = co_await name.wait_for_name();
  CHECK(named.has_value());
  const io::ipv4_address here = net.address_on(made_up_link::cable);
  auto found = co_await other.find("coffee.local");
  CHECK(found && *found == here);
  found = co_await name.find("COFFEE.local"); // by its own name, in other letters
  CHECK(found && *found == here);
  end.request_cancel();
}

task<void> nobody_has_it(made_up_network& net) {
  net::machine_name name(net, {.hostname = "coffee"});
  const time::instant from = net.loop().now();
  const auto found = co_await name.find("grinder.local");
  CHECK(!found && found.error() == io::error::timed_out);
  CHECK(net.loop().now() - from == 3_s);
}

// There is no network at first.
task<void> network_comes_later(made_up_network& net, io::ipv4_address printer) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  co_await net.loop().sleep_for(1_s);
  CHECK(name.now().trouble == trouble::no_address);
  CHECK_EQ(name.now().links, 0u);
  net.after(1_s, [&net] { net.join(made_up_link::cable); });
  const auto found = co_await name.find("printer.local"); // it asks once there is a link
  CHECK(found && *found == printer);
  const auto named = co_await name.wait_for_name();
  CHECK(named && std::string_view(*named) == "coffee");
  end.request_cancel();
}

// Takes each name for itself that the program asks for, coffee-2 and on, until `enough`.
task<void> takes_all(made_up_network& net, neighbor& greedy, bool& enough) {
  std::string next = "coffee.local";
  int number = 2;
  while (!enough) {
    if (greedy.probes_heard(next.c_str(), time::instant::min()) != 0) {
      co_await greedy.says(next.c_str(), greedy.address(), 120);
      next = "coffee-" + std::to_string(number++) + ".local";
    }
    co_await net.loop().sleep_for(50_ms);
  }
}
task<void> every_name_is_taken(made_up_network& net, neighbor& greedy) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source end;
  bool enough = false;
  net.loop().spawn(takes_all(net, greedy, enough));
  net.loop().spawn(name.run(end.token()));
  const time::instant began = net.loop().now();
  const auto none = co_await name.wait_for_name();
  CHECK(!none && none.error() == io::error::timed_out);
  CHECK(net.loop().now() - began == 10_s);
  CHECK(name.now().trouble == trouble::taken);
  co_await net.loop().sleep_for(55_s);
  CHECK(name.now().trouble == trouble::all_taken);
  // It goes on at one try a second (RFC 6762 8.1), and has the first name that is left.
  enough = true;
  const auto named = co_await name.wait_for_name();
  REQUIRE(named.has_value());
  CHECK(name.now().trouble == trouble::none);
  co_await net.loop().sleep_for(2_s);

  // Lost to another machine later: that is one name, not all of them.
  const std::string mine = std::string(name.now().name) + ".local";
  const time::instant lost = net.loop().now();
  while (greedy.probes_heard(mine.c_str(), lost) == 0) {
    co_await greedy.says(mine.c_str(), greedy.address(), 120);
    co_await net.loop().sleep_for(100_ms);
  }
  co_await greedy.says(mine.c_str(), greedy.address(), 120);
  co_await net.loop().sleep_for(10_ms);
  CHECK(name.now().trouble == trouble::taken);
  end.request_cancel();
}

// The computer's address is of another network than the printer's: what comes from there is not
// from the link (RFC 6762 11).
task<void> answer_from_elsewhere(made_up_network& net, io::ipv4_address printer) {
  net::machine_name name(net, {.hostname = "coffee"});
  auto found = co_await name.find("printer.local");
  CHECK(found && *found == printer);
  net.give_address(made_up_link::cable, io::ipv4_address::from_octets(203, 0, 113, 2));
  found = co_await name.find("printer.local");
  CHECK(!found && found.error() == io::error::timed_out);
}

// The computer itself is called coffee, and nobody answers for that.
task<void> has_the_computers_name(made_up_network& net, neighbor& phone) {
  net::machine_name first(net, {.hostname = "coffee"}, page);
  io::cancel_source first_ends, second_ends;
  const time::instant began = net.loop().now();
  net.loop().spawn(first.run(first_ends.token()));
  co_await net.loop().sleep_for(6900_ms);
  CHECK(first.now().trouble == trouble::own_name);
  CHECK(std::string_view(describe(first.now().trouble)) ==
        "this computer has that name; waiting whether it answers for it itself");
  CHECK(first.name() == nullptr);
  CHECK_EQ(first.now().links_without, 1u);
  CHECK(phone.knows("coffee.local") == nowhere);
  CHECK_EQ(phone.probes_heard("coffee.local", began), 0u);
  const auto name = co_await first.wait_for_name(2_s);
  REQUIRE(name.has_value());
  CHECK(std::string_view(*name) == "coffee");
  CHECK(first.now().trouble == trouble::none);
  io::ipv4_address found = co_await phone.finds("coffee.local");
  CHECK(found == net.address_on(made_up_link::cable));
  co_await net.loop().sleep_for(2_s);

  // Somebody answers now: the next program is told of the name as soon as it has asked.
  net::machine_name second(net, {.hostname = "Coffee"});
  net.loop().spawn(second.run(second_ends.token()));
  const auto other = co_await second.wait_for_name(1_s);
  CHECK(other.has_value());
  CHECK(second.now().trouble == trouble::none);
  first_ends.request_cancel();
  co_await net.loop().sleep_for(1_s);
  CHECK(second.now().trouble == trouble::own_name);
  co_await net.loop().sleep_for(8_s);
  CHECK(second.now().trouble == trouble::none);
  found = co_await phone.finds("coffee.local");
  CHECK(found == net.address_on(made_up_link::cable));
  second_ends.request_cancel();
}

task<void> runs_again(made_up_network& net) {
  net::machine_name name(net, {.hostname = "coffee"});
  for (int i = 0; i < 2; ++i) {
    io::cancel_source end;
    net.loop().spawn(name.run(end.token()));
    const auto named = co_await name.wait_for_name(2_s);
    CHECK(named.has_value());
    end.request_cancel();
    co_await net.loop().sleep_for(100_ms);
    CHECK(name.now().trouble == trouble::not_running);
  }
}

// The computer is given the program's name while the program runs, and after it.
task<void> computer_is_renamed(made_up_network& net) {
  net::machine_name name(net, {.hostname = "coffee"});
  io::cancel_source end, end_again;
  net.loop().spawn(name.run(end.token()));
  const auto before = co_await name.wait_for_name(1_s);
  CHECK(before.has_value());
  net.call_machine("coffee");
  net.has_slept(time::minutes(60)); // so that it asks again
  co_await net.loop().sleep_for(6_s);
  CHECK(name.now().trouble == trouble::none); // run() has looked once
  end.request_cancel();
  co_await net.loop().sleep_for(1_s);
  net.loop().spawn(name.run(end_again.token()));
  co_await net.loop().sleep_for(6_s);
  CHECK(name.now().trouble == trouble::own_name);
  end_again.request_cancel();
}

} // namespace

TEST_CASE("names: the computer's own name is had after seven seconds in which nobody answers for "
          "it, and at once when somebody does") {
  made_up_network net;
  net.call_machine("COFFEE.example.net");
  neighbor phone(net, made_up_link::cable, "phone");
  net::run(net, [&](auto& on) { return has_the_computers_name(on, phone); });
}

TEST_CASE("names: a name that runs again at once is had again as soon as the first time") {
  made_up_network net;
  net::run(net, [](auto& on) { return runs_again(on); });
}

TEST_CASE("names: whether a name is the computer's own is looked at as run begins") {
  made_up_network net;
  net.call_machine("kitchen");
  net::run(net, [](auto& on) { return computer_is_renamed(on); });
}

TEST_CASE("names: when all are taken it is said after a minute, and tried on") {
  made_up_network net;
  neighbor greedy(net, made_up_link::cable, "greedy");
  net::run(net, [&](auto& on) { return every_name_is_taken(on, greedy); });
}

TEST_CASE("names: an answer from elsewhere is not believed") {
  made_up_network net;
  neighbor printer(net, made_up_link::cable, "printer");
  net::run(net, [&](auto& on) { return answer_from_elsewhere(on, printer.address()); });
}

TEST_CASE("names: of two programs with one name on one computer one ends, and it is still known") {
  made_up_network net;
  neighbor phone(net, made_up_link::cable, "phone");
  net::run(net, [&](auto& on) { return one_of_two_ends(on, phone); });
}

TEST_CASE("names: a computer in two networks is found in each by its address there") {
  made_up_network net;
  net.join(made_up_link::wireless);
  neighbor desk(net, made_up_link::cable, "desk"), sofa(net, made_up_link::wireless, "sofa");
  net::run(net, [&](auto& on) { return first_network_goes(on, desk, sofa); });
}

TEST_CASE("names: a link that was away for a moment is asked again") {
  made_up_network net;
  neighbor desk(net, made_up_link::cable, "desk");
  net::run(net, [&](auto& on) { return comes_back_at_once(on, desk); });
}

TEST_CASE("names: a computer that slept asks for its name again, on every link") {
  made_up_network net;
  net.join(made_up_link::wireless);
  neighbor desk(net, made_up_link::cable, "desk"), sofa(net, made_up_link::wireless, "sofa");
  net::run(net, [&](auto& on) { return sleeps_an_hour(on, desk, sofa); });
}

TEST_CASE("names: a computer that wakes says nothing of its name before it asked again") {
  made_up_network net;
  net.join(made_up_link::wireless);
  neighbor desk(net, made_up_link::cable, "desk"), sofa(net, made_up_link::wireless, "sofa");
  net::run(net, [&](auto& on) { return asked_on_waking(on, desk, sofa); });
}

TEST_CASE("names: a link that comes back while its work is ending has the name again") {
  made_up_network net;
  neighbor desk(net, made_up_link::cable, "desk");
  net::run(net, [&](auto& on) { return comes_back_meanwhile(on, desk); });
}

TEST_CASE("names: a link that comes while a name is looked for is asked too") {
  made_up_network net;
  net.leave(made_up_link::cable);
  net.join(made_up_link::wireless);
  neighbor printer(net, made_up_link::cable, "printer");
  net::run(net, [&](auto& on) { return link_comes_meanwhile(on, printer.address()); });
}

TEST_CASE("names: another address of the computer is told") {
  made_up_network net;
  neighbor desk(net, made_up_link::cable, "desk");
  net::run(net, [&](auto& on) { return address_changes(on, desk); });
}

TEST_CASE("names: a name that is taken on one link is another on all") {
  made_up_network net;
  net.join(made_up_link::wireless);
  neighbor other(net, made_up_link::cable, "coffee"), sofa(net, made_up_link::wireless, "sofa");
  net::run(net, [&](auto& on) { return taken_on_one_link(on, other, sofa); });
}

TEST_CASE("names: a name that was given can be read when its network has gone") {
  made_up_network net;
  net::run(net, [](auto& on) { return name_outlives_its_link(on); });
}

TEST_CASE("names: a computer that is on one network twice has no conflict with itself") {
  made_up_network net;
  net.bridge();
  net.join(made_up_link::wireless);
  neighbor phone(net, made_up_link::cable, "phone");
  net::run(net, [&](auto& on) { return two_links_are_one(on, phone); });
}

TEST_CASE("names: without port 5353 a name says why there is none, and find still answers") {
  made_up_network net;
  net.keep_mdns_port();
  neighbor printer(net, made_up_link::cable, "printer");
  net::run(net, [&](auto& on) { return port_is_kept(on, printer.address()); });
}

TEST_CASE("names: a computer finds its own name") {
  made_up_network net;
  net::run(net, [](auto& on) { return finds_itself(on); });
}

TEST_CASE("names: a name that nobody has is not waited for longer than three seconds") {
  made_up_network net;
  net::run(net, [](auto& on) { return nobody_has_it(on); });
}

TEST_CASE("names: a computer without a network has its name once there is one") {
  made_up_network net;
  net.leave(made_up_link::cable);
  neighbor printer(net, made_up_link::cable, "printer");
  net::run(net, [&](auto& on) { return network_comes_later(on, printer.address()); });
}
