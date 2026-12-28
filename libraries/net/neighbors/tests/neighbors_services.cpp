// net::service_browser and net::find_services: printers that come, go, move, and are on two links,
// on the made-up network, where a minute takes a moment.
#include <vtr/neighbors/find_services.hpp>
#include <vtr/neighbors/machine_name.hpp>
#include <vtr/neighbors/service_browser.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_neighbor.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::made_up_addresses;
using net::testing::made_up_link;
using net::testing::made_up_neighbor_config;
using net::testing::made_up_network;
using neighbor = net::testing::made_up_neighbor;
using lines = std::vector<std::string>;

namespace {

std::string line_of(const net::service& one) {
  return std::string(one.name) + " at " + io::text(one.address).c_str();
}

// One who offers "Kitchen printer" by IPP.
made_up_neighbor_config ipp(made_up_addresses addresses = made_up_addresses::ipv4,
                            const char* label = "Kitchen printer") {
  return {.offers = {{label, "_ipp._tcp", 631, {"ty=Model 5"}}}, .addresses = addresses};
}

// A browser at work, and what it told, a line for each.
struct diary {
  diary(made_up_network& on, const net::service_kind& kind, net::browser_options options = {})
      : net(&on), browser(on, kind, options) {
    on.loop().spawn(work(*this));
    on.loop().spawn(keep(*this));
  }
  static task<void> work(diary& self) { co_await self.browser.run(self.stop.token()); }
  static task<void> keep(diary& self) {
    while (true) {
      const auto news = co_await self.browser.next();
      if (!news)
        break;
      self.told.push_back(std::string(describe(news->what)) + " " + line_of(*news));
      self.at.push_back(self.net->loop().now());
    }
    self.over = true;
  }
  task<void> end() {
    stop.request_cancel();
    while (!over)
      (void)co_await net->loop().sleep_for(100_ms);
  }
  lines there() {
    lines out;
    browser.each([&](const net::service& one) { out.push_back(line_of(one)); });
    return out;
  }
  // What was told since the last call.
  lines news() { return std::exchange(told, {}); }

  made_up_network* net;
  net::service_browser browser;
  io::cancel_source stop;
  lines told;
  std::vector<time::instant> at;
  bool over = false;
};

task<void> follow_one(made_up_network& net, neighbor& printer) {
  diary printers(net, "_ipp._tcp");
  co_await net.loop().sleep_for(2_s);
  CHECK(printers.news() == lines{"found Kitchen printer at 192.0.2.11:631"});
  CHECK(printers.browser.trouble() == mdns::trouble::none);
  // Its router gives it another address.
  printer.give_address(io::ipv4_address::from_octets(192, 0, 2, 99));
  co_await net.loop().sleep_for(5_s);
  CHECK(printers.news() == lines{"changed Kitchen printer at 192.0.2.99:631"});
  CHECK(printers.there() == lines{"Kitchen printer at 192.0.2.99:631"});
  // Hours later it is still there, and was told of no more.
  co_await net.loop().sleep_for(5_h);
  CHECK(printers.news().empty());
  CHECK_EQ(printers.there().size(), 1u);
  // Its plug is pulled: it is gone when its time is over, which is asked for before.
  const time::instant pulled = net.loop().now();
  printer.unplug();
  co_await net.loop().sleep_for(3_min);
  CHECK(printers.news() == lines{"gone Kitchen printer at 192.0.2.99:631"});
  CHECK(printers.at.back() - pulled <= 120_s);
  CHECK(printers.there().empty());
  printer.plug_in();
  co_await net.loop().sleep_for(5_s);
  CHECK(printers.news() == lines{"found Kitchen printer at 192.0.2.99:631"});
  co_await printers.end();
  CHECK(printers.browser.trouble() == mdns::trouble::not_running);
}

task<void> says_goodbye(made_up_network& net, std::optional<neighbor>& printer) {
  diary printers(net, "_ipp._tcp");
  co_await net.loop().sleep_for(2_s);
  CHECK_EQ(printers.news().size(), 1u);
  const time::instant ended = net.loop().now();
  net.after(1_ms, [&] { printer.reset(); });
  co_await net.loop().sleep_for(3_s);
  CHECK(printers.news() == lines{"gone Kitchen printer at 192.0.2.11:631"});
  CHECK(printers.at.back() - ended < 1500_ms); // (RFC 6762 10.1)
  co_await printers.end();
}

task<void> what_it_says(made_up_network& net) {
  const auto printers = co_await net::find_services(net, "_ipp._tcp");
  REQUIRE(printers.size() == 1u);
  const net::service& printer = printers.front();
  CHECK(std::string_view(printer.name) == "Kitchen printer");
  CHECK(std::string_view(printer.type) == "_ipp._tcp");
  CHECK(std::string_view(printer.host) == "hall.local");
  CHECK(printer.text["ty"] == "Model 5");
  CHECK(printer.text["TY"] == "Model 5");
  CHECK(!printer.text["note"]);
  CHECK(std::string_view(printer.url("/ipp/print")) == "http://192.0.2.11:631/ipp/print");
}

task<void> lists(made_up_network& net, net::service_kind kind, lines& out,
                 net::look_options how = {}) {
  const time::instant began = net.loop().now();
  const auto found = co_await net::find_services(net, kind, how);
  CHECK(net.loop().now() - began >= how.within);
  for (const net::service& one : found)
    out.push_back(line_of(one) + " " + one.type);
}

// The printer is on the cable and on the wireless, and leaves one after the other.
task<void> on_two_links(made_up_network& net, neighbor& by_cable, neighbor& by_air) {
  diary printers(net, "_ipp._tcp");
  const auto line = [](const char* what, const neighbor& at) {
    return std::string(what) + " Kitchen printer at " + io::text(at.address()).c_str() + ":631";
  };
  co_await net.loop().sleep_for(3_s);
  // The address of the link that answered first.
  const lines first = printers.news();
  REQUIRE(first.size() == 1u);
  const bool cable = first[0] == line("found", by_cable);
  CHECK(cable || first[0] == line("found", by_air));
  neighbor& used = cable ? by_cable : by_air;
  neighbor& other = cable ? by_air : by_cable;
  other.unplug();
  co_await net.loop().sleep_for(5_min);
  CHECK(printers.news().empty());
  other.plug_in();
  co_await net.loop().sleep_for(5_s);
  CHECK(printers.news().empty()); // it stays at the address that the program knows
  used.unplug();
  co_await net.loop().sleep_for(5_min);
  CHECK(printers.news() == lines{line("changed", other)});
  CHECK_EQ(printers.there().size(), 1u);
  other.unplug();
  co_await net.loop().sleep_for(5_min);
  CHECK(printers.news() == lines{line("gone", other)});
  co_await printers.end();
}

// This computer leaves the link on which the printer is, for a moment and for good.
task<void> link_goes(made_up_network& net) {
  diary printers(net, "_ipp._tcp");
  co_await net.loop().sleep_for(3_s);
  CHECK_EQ(printers.news().size(), 1u);
  net.leave(made_up_link::cable);
  co_await net.loop().sleep_for(5_s);
  CHECK(printers.news().empty());
  CHECK(printers.browser.trouble() == mdns::trouble::no_address);
  net.join(made_up_link::cable);
  co_await net.loop().sleep_for(1_min);
  CHECK(printers.news().empty()); // it answered in time
  CHECK(printers.browser.trouble() == mdns::trouble::none);
  const time::instant left = net.loop().now();
  net.leave(made_up_link::cable);
  co_await net.loop().sleep_for(1_min);
  CHECK(printers.news() == lines{"gone Kitchen printer at 192.0.2.11:631"});
  CHECK(printers.at.back() - left == 10_s);
  co_await printers.end();
}

// While this computer slept the printer was carried away.
task<void> sleeps(made_up_network& net, neighbor& gone) {
  diary printers(net, "_ipp._tcp");
  co_await net.loop().sleep_for(3_s);
  CHECK_EQ(printers.news().size(), 2u);
  gone.unplug();
  net.has_slept(1_min);
  const time::instant woke = net.loop().now();
  co_await net.loop().sleep_for(30_s);
  CHECK(printers.news() ==
        lines{"gone Hall printer at " + std::string(io::text(gone.address())) + ":631"});
  CHECK(printers.at.back() - woke < 15_s); // and not after two minutes
  CHECK_EQ(printers.there().size(), 1u);
  co_await printers.end();
}

task<void> port_is_kept(made_up_network& net) {
  bool told = false;
  try {
    (void)co_await net::find_services(net, "_ipp._tcp");
  } catch (const vtr::state_conflict& e) {
    told = e.is(net::look_error::port_taken) && e.is(vtr::errc::address_in_use);
  }
  CHECK(told);
  diary printers(net, "_ipp._tcp");
  co_await net.loop().sleep_for(3_s);
  CHECK(printers.browser.trouble() == mdns::trouble::port_taken);
  net.keep_mdns_port(false);
  co_await net.loop().sleep_for(8_s);
  CHECK(printers.browser.trouble() == mdns::trouble::none);
  CHECK_EQ(printers.there().size(), 1u);
  co_await printers.end();
}

task<void> no_network(made_up_network& net) {
  bool told = false;
  try {
    (void)co_await net::find_services(net, "_ipp._tcp");
  } catch (const vtr::connection_failure& e) {
    told = e.is(net::look_error::no_network);
  }
  CHECK(told);
}

task<void> wrong_options(made_up_network& net) {
  int refused = 0;
  for (const net::look_options& how :
       {net::look_options{.within = 0_s}, net::look_options{.most = 0}}) {
    try {
      (void)co_await net::find_services(net, "_ipp._tcp", how);
    } catch (const vtr::invalid_argument& e) {
      refused += e.is(net::look_error::bad_options) ? 1 : 0;
    }
  }
  for (const char* type : {"printers", "_ipp", ""}) {
    try {
      (void)co_await net::find_services(net, type);
    } catch (const vtr::invalid_argument& e) {
      refused += e.is(mdns::text_error::service_type) ? 1 : 0;
    }
  }
  CHECK_EQ(refused, 5);
}

task<void> is_stopped(made_up_network& net) {
  io::cancel_source stop;
  net.after(300_ms, [&] { stop.request_cancel(); });
  const time::instant began = net.loop().now();
  const auto found = co_await net::find_services(net, "_ipp._tcp", {}, stop.token());
  CHECK(!found.has_value());
  CHECK(net.loop().now() - began < 1_s);
  const auto whole = co_await net::find_services(net, "_ipp._tcp", {}, {});
  CHECK(whole.has_value());
}

task<void> room_for_one(made_up_network& net) {
  diary printers(net, "_ipp._tcp", {.most = 1});
  co_await net.loop().sleep_for(3_s);
  CHECK_EQ(printers.there().size(), 1u);
  CHECK(printers.browser.left_out() > 0u);
  co_await printers.end();
  diary all(net, "_ipp._tcp");
  co_await net.loop().sleep_for(3_s);
  CHECK_EQ(all.there().size(), 2u);
  CHECK_EQ(all.browser.left_out(), 0u);
  co_await all.end();
}

// A program with a name looks through it, and ends its look when next() has a limit.
task<void> through_a_name(made_up_network& net) {
  net::machine_name name(net, {.hostname = "coffee"});
  net::service_browser printers(name, "_ipp._tcp");
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  net.loop().spawn(printers.run(end.token()));
  const auto first = co_await printers.next(3_s);
  REQUIRE(first.has_value());
  CHECK(line_of(*first) == "Kitchen printer at 192.0.2.11:631");
  const auto second = co_await printers.next(3_s);
  CHECK(!second && second.error() == io::error::timed_out);
  end.request_cancel();
  const auto third = co_await printers.next();
  CHECK(!third && third.error() == io::error::canceled);
  const auto listed = co_await net::find_services(name, "_ipp._tcp");
  CHECK_EQ(listed.size(), 1u);
}

// What the program itself offers is found as everything else.
task<void> finds_its_own(made_up_network& net) {
  constexpr mdns::service page{.instance = "Coffee", .type = "_http._tcp", .port = 80};
  net::machine_name name(net, {.hostname = "coffee"}, page);
  io::cancel_source end;
  net.loop().spawn(name.run(end.token()));
  const auto named = co_await name.wait_for_name();
  CHECK(named.has_value());
  const auto pages = co_await net::find_services(net, "_http._tcp");
  REQUIRE(pages.size() == 1u);
  CHECK(line_of(pages.front()) == "Coffee at 192.0.2.2:80");
  end.request_cancel();
}

task<void> finds_by_name(made_up_network& net, neighbor& wide, neighbor& narrow) {
  net::machine_name name(net, {.hostname = "coffee"});
  const auto first = co_await name.find("wide.local");
  REQUIRE(first.has_value());
  CHECK(first->address() == wide.address6());
  CHECK_EQ(first->link(), 0u);
  const auto second = co_await name.find("narrow.local");
  REQUIRE(second.has_value());
  CHECK(second->address() == narrow.link_local());
  CHECK_EQ(second->link(), 1u);
  CHECK(std::string_view(io::text(*second)).ends_with("%1"));
  const net::service_address there = second->at(80);
  CHECK_EQ(there.port(), 80u);
  CHECK_EQ(there.link(), 1u);
}

// A radio that loses one in ten and doubles one in five: an hour, and it neither forgets the
// printer nor tells it twice. (A record is asked for four times in its two minutes; a question
// and its answer both arrive in 81 of 100.)
task<void> over_a_bad_radio(made_up_network& net) {
  diary printers(net, "_ipp._tcp");
  co_await net.loop().sleep_for(20_s);
  CHECK(printers.news() == lines{"found Kitchen printer at 192.0.2.11:631"});
  co_await net.loop().sleep_for(1_h);
  CHECK(printers.news().empty());
  CHECK_EQ(printers.there().size(), 1u);
  co_await printers.end();
}

} // namespace

TEST_CASE("services: one printer on two links is one, and gone when it has gone from both") {
  made_up_network net;
  net.join(made_up_link::wireless);
  neighbor by_cable(net, made_up_link::cable, "hall", ipp());
  neighbor by_air(net, made_up_link::wireless, "hall", ipp());
  net::run(net, [&](auto& on) { return on_two_links(on, by_cable, by_air); });
}

TEST_CASE("services: two printers of one name in two networks are two") {
  made_up_network net;
  net.join(made_up_link::wireless);
  neighbor hall(net, made_up_link::cable, "hall", ipp());
  neighbor attic(net, made_up_link::wireless, "attic", ipp());
  lines out;
  net::run(net, [&](auto& on) { return lists(on, "_ipp._tcp", out); });
  CHECK_EQ(out.size(), 2u);
}

TEST_CASE("services: two printers of one name in one network have two names") {
  made_up_network net;
  neighbor hall(net, made_up_link::cable, "hall", ipp());
  neighbor attic(net, made_up_link::cable, "attic", ipp());
  lines out;
  net::run(net, [&](auto& on) { return lists(on, "_ipp._tcp", out); });
  CHECK(out == lines{"Kitchen printer at 192.0.2.11:631 _ipp._tcp",
                     "Kitchen printer (2) at 192.0.2.12:631 _ipp._tcp"});
}

TEST_CASE("services: a neighbor with IPv6 alone is found, by an address that a router gave") {
  made_up_network net;
  net.give_address(made_up_link::cable, *io::parse_ipv6("2001:db8:0:1::2"));
  neighbor printer(net, made_up_link::cable, "hall", ipp(made_up_addresses::ipv6));
  lines out;
  net::run(net, [&](auto& on) { return lists(on, "_ipp._tcp", out); });
  CHECK(out == lines{"Kitchen printer at [2001:db8:0:1::b]:631 _ipp._tcp"});
}

TEST_CASE("services: a link-local address is given with its link") {
  made_up_network net;
  neighbor printer(net, made_up_link::cable, "hall", ipp(made_up_addresses::link_local));
  lines out;
  net::run(net, [&](auto& on) { return lists(on, "_ipp._tcp", out); });
  CHECK(out == lines{"Kitchen printer at [fe80::1:b%1]:631 _ipp._tcp"});
}

TEST_CASE("services: of a neighbor with both families the IPv4 address is given, once") {
  made_up_network net;
  net.give_address(made_up_link::cable, *io::parse_ipv6("2001:db8:0:1::2"));
  neighbor printer(net, made_up_link::cable, "hall", ipp(made_up_addresses::both));
  net::run(net, [&](auto& on) -> task<void> {
    return [](made_up_network& all) -> task<void> {
      diary printers(all, "_ipp._tcp");
      co_await all.loop().sleep_for(1_min);
      CHECK(printers.news() == lines{"found Kitchen printer at 192.0.2.11:631"});
      co_await printers.end();
    }(on);
  });
}

TEST_CASE("services: the kind of all printers gives each once, by the best that it understands") {
  made_up_network net;
  const std::vector<std::string> text;
  neighbor modern(net, made_up_link::cable, "modern",
                  {.offers = {{"Modern", "_printer._tcp", 515, text},
                              {"Modern", "_pdl-datastream._tcp", 9100, text},
                              {"Modern", "_ipp._tcp", 631, text}}});
  neighbor old(net, made_up_link::cable, "old",
               {.offers = {{"Old", "_pdl-datastream._tcp", 9100, text}}});
  neighbor scanner(net, made_up_link::cable, "scanner",
                   {.offers = {{"Scanner", "_uscan._tcp", 80, text}}});
  lines out;
  net::run(net, [&](auto& on) { return lists(on, net::kind::printers, out); });
  CHECK(out ==
        lines{"Modern at 192.0.2.11:631 _ipp._tcp", "Old at 192.0.2.12:9100 _pdl-datastream._tcp"});
}

TEST_CASE("services: this computer leaves a link: what was there goes ten seconds later") {
  made_up_network net;
  neighbor printer(net, made_up_link::cable, "hall", ipp());
  net::run(net, [&](auto& on) { return link_goes(on); });
}

TEST_CASE("services: after a sleep what does not answer has gone") {
  made_up_network net;
  neighbor stays(net, made_up_link::cable, "kitchen", ipp());
  neighbor goes(net, made_up_link::cable, "hall", ipp(made_up_addresses::ipv4, "Hall printer"));
  net::run(net, [&](auto& on) { return sleeps(on, goes); });
}

TEST_CASE("services: who keeps the port is named, and it is tried again") {
  made_up_network net;
  neighbor printer(net, made_up_link::cable, "hall", ipp());
  net.keep_mdns_port();
  net::run(net, [&](auto& on) { return port_is_kept(on); });
}

TEST_CASE("services: a computer in no network says so") {
  made_up_network net;
  net.leave(made_up_link::cable);
  net::run(net, [&](auto& on) { return no_network(on); });
}

TEST_CASE("services: options and types that cannot be are refused") {
  made_up_network net;
  net::run(net, [&](auto& on) { return wrong_options(on); });
}

TEST_CASE("services: a look that is stopped gives nothing, at once") {
  made_up_network net;
  net::run(net, [&](auto& on) { return is_stopped(on); });
}

TEST_CASE("services: a browser keeps as many as there are, or as the program says") {
  made_up_network net;
  neighbor one(net, made_up_link::cable, "one", ipp(made_up_addresses::ipv4, "One"));
  neighbor two(net, made_up_link::cable, "two", ipp(made_up_addresses::ipv4, "Two"));
  net::run(net, [&](auto& on) { return room_for_one(on); });
}

TEST_CASE("services: a browser is made of a name, and its wait has a limit") {
  made_up_network net;
  neighbor printer(net, made_up_link::cable, "hall", ipp());
  net::run(net, [&](auto& on) { return through_a_name(on); });
}

TEST_CASE("services: a program finds what it offers itself") {
  made_up_network net;
  net::run(net, [&](auto& on) { return finds_its_own(on); });
}

TEST_CASE("services: a neighbor with IPv6 alone is found by its name, with its link") {
  made_up_network net;
  net.give_address(made_up_link::cable, *io::parse_ipv6("2001:db8:0:1::2"));
  neighbor wide(net, made_up_link::cable, "wide", ipp(made_up_addresses::ipv6));
  neighbor narrow(net, made_up_link::cable, "narrow", ipp(made_up_addresses::link_local, "N"));
  net::run(net, [&](auto& on) { return finds_by_name(on, wide, narrow); });
}

TEST_CASE("services: a radio that loses and doubles what is sent does not lose the printer") {
  for (const std::uint64_t seed : {1u, 2u, 3u}) {
    made_up_network net({.seed = seed});
    neighbor printer(net, made_up_link::cable, "hall", ipp());
    net.radio(made_up_link::cable, {.lost = 10, .twice = 20});
    net::run(net, [&](auto& on) { return over_a_bad_radio(on); });
  }
}

TEST_CASE("services: a name that would steer a terminal is shown with question marks") {
  made_up_network net;
  neighbor printer(net, made_up_link::cable, "hall",
                   {.offers = {{"La\xc2\x9b"
                                "2Jser",
                                "_ipp._tcp",
                                631,
                                {"note=a\x1b[2Jb"}}}});
  net::run(net, [&](auto& on) -> task<void> {
    return [](made_up_network& all) -> task<void> {
      const auto found = co_await net::find_services(all, "_ipp._tcp");
      REQUIRE(found.size() == 1u);
      CHECK(std::string_view(found.front().name) == "La?2Jser");
      CHECK(found.front().label() == "La\xc2\x9b"
                                     "2Jser");
      CHECK(found.front().text["note"] == "a?[2Jb");
      CHECK(found.front().text.raw("note") == "a\x1b[2Jb");
    }(on);
  });
}

TEST_CASE("services: a printer is found, moves, loses its power and comes again") {
  made_up_network net;
  neighbor printer(net, made_up_link::cable, "hall", ipp());
  net::run(net, [&](auto& on) { return follow_one(on, printer); });
}

TEST_CASE("services: one that says goodbye has gone within a second and a half") {
  made_up_network net;
  std::optional<neighbor> printer;
  printer.emplace(net, made_up_link::cable, "hall", ipp());
  net::run(net, [&](auto& on) { return says_goodbye(on, printer); });
}

TEST_CASE("services: a list says name, type, host, address and what the service says of itself") {
  made_up_network net;
  neighbor printer(net, made_up_link::cable, "hall", ipp());
  net::run(net, [&](auto& on) { return what_it_says(on); });
}

TEST_CASE("services: a printer of another network than this computer's is not believed") {
  made_up_network net;
  neighbor printer(net, made_up_link::cable, "hall", ipp());
  lines out;
  net::run(net, [&](auto& on) { return lists(on, "_ipp._tcp", out); });
  CHECK_EQ(out.size(), 1u);
  out.clear();
  // It still hears the question, and answers everybody on the cable (RFC 6762 11).
  net.give_address(made_up_link::cable, io::ipv4_address::from_octets(203, 0, 113, 2));
  net::run(net, [&](auto& on) { return lists(on, "_ipp._tcp", out); });
  CHECK(out.empty());
}

namespace {
task<void> list_with_room(made_up_network& net, std::uint32_t most, std::size_t expected,
                          bool left_some_out) {
  net::service_list list; // assigned, as a program does that looks more than once
  list = co_await net::find_services(net, net::kind::printers, {.most = most});
  CHECK_EQ(list.size(), expected);
  CHECK(list.left_some_out() == left_some_out);
}
task<std::size_t> how_many(made_up_network& net, net::look_options how) {
  const auto found = co_await net::find_services(net, "_ipp._tcp", how);
  co_return found.size();
}
} // namespace

TEST_CASE("services: a list with a bound says whether it left somebody out") {
  const std::vector<std::string> text;
  made_up_network net;
  // One printer in two ways takes one place.
  neighbor one(
      net, made_up_link::cable, "one",
      {.offers = {{"One", "_ipp._tcp", 631, text}, {"One", "_pdl-datastream._tcp", 9100, text}}});
  net::run(net, [&](auto& on) { return list_with_room(on, 1, 1, false); });
  neighbor two(net, made_up_link::cable, "two", ipp(made_up_addresses::ipv4, "Two"));
  net::run(net, [&](auto& on) { return list_with_room(on, 1, 1, true); });
  net::run(net, [&](auto& on) { return list_with_room(on, 2, 2, false); });
}

TEST_CASE(
    "services: where one packet in ten is lost, a look misses a printer in one case of sixty, "
    "and not in one of sixteen") {
  const auto misses = [](net::look_options how) {
    int missed = 0;
    for (std::uint64_t seed = 1; seed <= 1000; ++seed) {
      made_up_network net({.seed = seed});
      neighbor printer(net, made_up_link::cable, "hall", ipp());
      net.radio(made_up_link::cable, {.lost = 10});
      missed += net::run(net, [&](auto& on) { return how_many(on, how); }) == 0 ? 1 : 0;
    }
    return missed;
  };
  CHECK(misses({}) <= 25);             // three questions: 16 when this was written
  CHECK(misses({.within = 2_s}) > 40); // two, so that the loss is there: 64
}

TEST_CASE("services: nobody there is an empty list, after the time that was given") {
  made_up_network net;
  lines out;
  net::run(net, [&](auto& on) { return lists(on, "_ipp._tcp", out, {.within = 700_ms}); });
  CHECK(out.empty());
}
